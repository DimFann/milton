// Portions from upstream src/persist.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

write_data(const void* address, size_t size, size_t count, FILE* fd)
{
    bool ok = true;
    size_t written = fwrite(address, size, count, fd);
    if ( written != count ) {
        ok = false;
    }
    else {
        g_bytes_written += written * size;
    }
    return ok;
}

static bool write_effect_origin(FILE* fd,LayerEffect* e,bool framed)
{
    if (!framed) return true;
    const i32 source[] = {e->source_level,e->source_scale};
    return write_data(source,sizeof(i32),2,fd);
}

static bool
write_layer_groups(LayerGroup* groups, FILE* fd,bool framed = false)
{
    std::vector<int> starts;
    int index = 0;
    for ( LayerGroup* group = groups; group; group = group->next ) {
        if (!validate_merge_record(*group,index++,starts)) return false;
        i64 count = 0;
        for ( LayerEffect* effect = group->effects; effect; effect = effect->next ) { ++count; }
        if ( !write_data(&group->id, sizeof(group->id), 1, fd)
             || !write_data(&group->span, sizeof(group->span), 1, fd)
             || !write_data(&group->alpha, sizeof(group->alpha), 1, fd)
             || !write_data(&count, sizeof(count), 1, fd) ) { return false; }
        for ( LayerEffect* effect = group->effects; effect; effect = effect->next ) {
            if ( !write_data(&effect->type, sizeof(effect->type), 1, fd)
                 || !write_data(&effect->enabled, sizeof(effect->enabled), 1, fd)
                 || effect->type != LayerEffectType_BLUR
                 || effect->blur.original_scale <= 0 || effect->blur.kernel_size < 0
                 || !write_data(&effect->blur.original_scale, sizeof(i32), 1, fd)
                 || !write_data(&effect->blur.kernel_size, sizeof(i32), 1, fd)
                 || !write_effect_origin(fd,effect,framed) ) { return false; }
        }
    }
    return true;
}

static bool
stroke_masks_add_unique(DArray<StrokeMask*>* unique, StrokeMask* mask)
{
    // Validate the actual links before writing. A stale depth field or
    // cycle must never produce an MLT the reader cannot reopen.
    StrokeMask* chain[STROKE_MASK_MAX_DEPTH];
    int levels=0;
    for (;mask;mask=mask->parent) {
        if (levels==STROKE_MASK_MAX_DEPTH || mask->count<3 ||
            mask->count>MAX_STROKE_MASK_POINTS || !mask->points) return false;
        chain[levels++]=mask;
    }
    for (int i=0;i<levels;++i) {
        for (i64 u=0;u<unique->count;++u) {
            if ((*unique)[u]==chain[i]) { levels=i; break; }
        }
    }
    if (unique->count+levels>(1<<20)) return false;
    while (levels) push(unique,chain[--levels]);
    return true;
}

static i32
stroke_masks_index(DArray<StrokeMask*>* unique, StrokeMask* mask)
{
    i32 index = 0;
    while ( (*unique)[index] != mask ) { ++index; }
    return index;
}

// MSK2: unique masks (point count, parent index or -1, flags (1 = inverted), points),
// then (layer id, stroke index, mask index) per masked stroke.
static bool
write_stroke_masks_footer(CanvasState* canvas, FILE* fd, const SavedFrames& frames = {}, GeometryCodec* geometry = nullptr)
{
    DArray<StrokeMask*> unique = {};
    i64 entry_count = 0;
    for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) {
        StrokeMask* last = NULL;
        for ( i64 i = 0; i < layer->strokes.count; ++i ) {
            StrokeMask* mask = get(&layer->strokes, i)->mask;
            if ( !mask ) { continue; }
            ++entry_count;
            if ( mask == last ) { continue; }
            last = mask;
            if (!stroke_masks_add_unique(&unique, mask)) {
                release(&unique);
                return false;
            }
        }
    }
    bool ok = true;
    if ( entry_count > 0 ) {
        u32 magic = STROKE_MASK_CHAINS_FOOTER_MAGIC;
        i32 mask_count = (i32)unique.count;
        ok = write_data(&magic, sizeof(magic), 1, fd) && write_data(&mask_count, sizeof(mask_count), 1, fd);
        for ( i64 u = 0; ok && u < unique.count; ++u ) {
            StrokeMask* mask = unique[u];
            i32 parent = mask->parent ? stroke_masks_index(&unique, mask->parent) : -1;
            u32 flags = mask->inverted ? 1u : 0u;
            auto* source = canvas->infinite ? canvas->infinite->lookup(mask->points,mask->count,0) : nullptr;
            ok = frames.write_id(fd,source ? source->frame : canvas_frame(canvas))
                && write_data(&mask->count, sizeof(i32), 1, fd)
                && write_data(&parent, sizeof(parent), 1, fd)
                && write_data(&flags, sizeof(flags), 1, fd)
                && (geometry ? geometry->write(fd,source ? source->original.data() : mask->points,mask->count)
                             : write_data(mask->points,sizeof(v2l),mask->count,fd));
        }
        ok = ok && write_data(&entry_count, sizeof(entry_count), 1, fd);
        for ( Layer* layer = canvas->root_layer; ok && layer; layer = layer->next ) {
            StrokeMask* last = NULL;
            i32 index = 0;
            for ( i64 i = 0; ok && i < layer->strokes.count; ++i ) {
                StrokeMask* mask = get(&layer->strokes, i)->mask;
                if ( !mask ) { continue; }
                if ( mask != last ) { index = stroke_masks_index(&unique, mask); last = mask; }
                ok = write_data(&layer->id, sizeof(layer->id), 1, fd)
                    && write_data(&i, sizeof(i), 1, fd)
                    && write_data(&index, sizeof(index), 1, fd);
            }
        }
    }
    release(&unique);
    return ok;
}

void
begin_data_tracking()
{
    g_bytes_written = 0;
}

u64
end_data_tracking()
{
    return g_bytes_written;
}

static void
milton_flush_save(Milton* milton)
{
#if MILTON_SAVE_ASYNC
    if ( !milton->save_mutex ) { return; }
    SDL_LockMutex(milton->save_mutex);
    if ( milton->save_flag == SaveEnum_SAVE_REQUESTED ) {
        milton->save_flag = SaveEnum_WAITING;
        if ( !(milton->flags & MiltonStateFlags_AUTOSAVE_BLOCKED) ) { milton_write_canvas(milton); }
    }
    SDL_UnlockMutex(milton->save_mutex);
#endif
}

u64
milton_save(Milton* milton)
{
#if MILTON_SAVE_ASYNC
    if ( milton->save_mutex ) { SDL_LockMutex(milton->save_mutex); }
    if ( milton->save_flag == SaveEnum_SAVE_REQUESTED ) { milton->save_flag = SaveEnum_WAITING; }
#endif
    milton_prepare_save(milton);
    u64 bytes = milton_write_canvas(milton);
#if MILTON_SAVE_ASYNC
    if ( milton->save_mutex ) { SDL_UnlockMutex(milton->save_mutex); }
#endif
    return bytes;
}

static u64
milton_write_canvas(Milton* milton)
{
    begin_data_tracking();
    // Declaring variables here to silence compiler warnings about GOTO jumping declarations.
    i32 history_count = 0;
    u32 milton_binary_version = 0;
    SavedFrames frames;
    const auto& snapshot = *milton->save_animation;
    u32 blocks_left = max_animation_blocks;
    milton->flags &= ~MiltonStateFlags_MOVE_FILE_FAILED;
    milton->flags |= MiltonStateFlags_LAST_SAVE_FAILED;  // Assume failure. Remove flag on success.

    if ( milton->persist->mlt_binary_version > MLT_VERSION_FRAMES
         || (milton->persist->coordinate_resolution != MLT_RESOLUTION_LEGACY
             && !(milton->persist->coordinate_resolution == MLT_RESOLUTION_DEEP
                  && milton->persist->mlt_binary_version >= MLT_VERSION_WIDE_BRUSH)) ) {
        milton_log("Cannot save an unsupported canvas version or coordinate resolution.\n");
        platform_dialog(loc(TXT_dialog_this_canvas_has_an_unsupported_coordinate_resolution_or), loc(TXT_dialog_save_error));
        return end_data_tracking();
    }

    GeometryCodec geometry;
    auto* path=milton->persist->mlt_file_path;
    ExistingDrawing original(path);
    geometry.compact=milton->persist->mlt_binary_version>=MLT_VERSION_WIDE_BRUSH && (original.compact || compact_geometry(milton->canvas));
    bool frames_upgrade=original.version && milton->canvas->infinite && original.version<MLT_VERSION_FRAMES;
    bool compact_upgrade=original.version && geometry.compact && !original.compact;
    bool animation_upgrade=original.version && !original.animated;
    const PATH_CHAR* upgrade = frames_upgrade ? TO_PATH_STR("frames") :
                               compact_upgrade ? TO_PATH_STR("compact") : TO_PATH_STR("animation");
    PATH_CHAR backup[MAX_PATH]{};
    if (original.inaccessible || ((frames_upgrade || compact_upgrade || animation_upgrade) &&
        !backup_legacy_resolution_file(path,backup,upgrade))) {
        milton_log("Could not preserve the original drawing before saving.\n");
        milton->flags |= MiltonStateFlags_MOVE_FILE_FAILED;
        return end_data_tracking();
    }
    int pid = (int)getpid();
    PATH_CHAR tmp_fname[MAX_PATH] = {};
    PATH_SNPRINTF(tmp_fname, MAX_PATH, TO_PATH_STR("%s.mlt_tmp_%d"), milton->persist->mlt_file_path, pid);

    FILE* fd = platform_fopen(tmp_fname, TO_PATH_STR("wb"));

    b32 could_write_milton_state = false;

    if ( fd ) {
        u32 milton_magic = MILTON_MAGIC_NUMBER;

        if ( write_data(&milton_magic, sizeof(u32), 1, fd) ) {
            milton_binary_version = min(max(milton->persist->mlt_binary_version, MLT_MIN_BASE_VERSION),
                                        MLT_VERSION_WIDE_BRUSH);
            for ( int i = 0; i < BrushEnum_COUNT; ++i ) {
                if ( milton->brushes[i].corner_radius > 0 ) { milton_binary_version = MLT_VERSION_ROUNDED_RECT; }
            }
            for ( Layer* layer = milton->canvas->root_layer;
                  layer && milton_binary_version < MLT_VERSION_ROUNDED_RECT; layer = layer->next ) {
                StrokeIterator it = {};
                for ( Stroke* s = stroke_iter_init(&layer->strokes, &it); s; s = stroke_iter_next(&it) ) {
                    if ( s->brush.corner_radius > 0 ) {
                        milton_binary_version = MLT_VERSION_ROUNDED_RECT;
                        break;
                    }
                }
            }
            for ( Layer* layer = milton->canvas->root_layer; layer; layer = layer->next ) {
                for ( i64 i = 0; i < layer->strokes.count; ++i ) {
                    if ( get(&layer->strokes, i)->bristles ) { milton_binary_version = MLT_VERSION_SPECKLE_MAPS; }
                }
            }
            for (Layer* layer = milton->canvas->root_layer; layer; layer = layer->next)
                if (layer->groups) milton_binary_version = MLT_VERSION_MERGE_PROGRAM;
            if (milton->canvas->infinite) milton_binary_version = MLT_VERSION_FRAMES;
            i32 num_layers = layer::number_of_layers(milton->canvas->root_layer);

            mlt_assert(sizeof(CanvasView) == milton->save_frame.view.size);

            if ( write_data(&MLT_VERSION_ANIMATION,4,1,fd) &&
                 (!geometry.compact || write_data(&MLT_VERSION_COMPACT,sizeof(u32),1,fd)) &&
                 write_data(&milton_binary_version, sizeof(u32), 1, fd) &&
                 (milton_binary_version < MLT_VERSION_WIDE_BRUSH
                  || write_data(&milton->persist->coordinate_resolution, sizeof(u32), 1, fd)) &&
                 write_data(&milton->save_frame.view, sizeof(CanvasView), 1, fd) &&
                 write_data(&num_layers, sizeof(i32), 1, fd) &&
                 write_data(&milton->canvas->layer_guid, sizeof(i32), 1, fd) &&
                 write_animation_settings(fd,snapshot) &&
                 write_frames(fd,milton->canvas,frames) ) {

                //
                // Layer contents
                //

                bool could_write_layer_contents = true;

                for ( Layer* layer = milton->canvas->root_layer;
                      could_write_layer_contents && layer;
                      layer=layer->next  ) {
                    if ( layer->strokes.count > INT_MAX ) {
                        milton_die_gracefully(loc(TXT_fatal_stroke_count));
                    }
                    i32 num_strokes = (i32)layer->strokes.count;
                    char* name = layer->name;
                    i32 len = (i32)(strlen(name) + 1);
                    i32 flags = layer->flags & ~LayerFlags_ANIMATION;
                    if (snapshot.keys.count(layer->id)) {
                        flags |= LayerFlags_ANIMATION;
                    }

                    const int static_cel = snapshot.static_cels.at(layer->id);
                    bool cels = static_cel || (flags & LayerFlags_ANIMATION);
                    for (int i=0; !cels && i<num_strokes; ++i) { cels = layer->strokes[i]->cel != 0; }
                    if (cels) { flags |= mlt_layer_cels; }
                    bool could_write_strokes = true;
                    bool could_write_effects = true;

                    if ( write_data(&len, sizeof(i32), 1, fd) &&
                         write_data(name, sizeof(char), (size_t)len, fd) &&
                         write_data(&layer->id, sizeof(i32), 1, fd) &&
                         write_data(&flags, sizeof(flags), 1, fd) &&
                         write_animation_row(fd,snapshot,layer->id,blocks_left) &&
                         (!cels || write_data(&static_cel,sizeof(i32),1,fd)) &&
                         write_data(&num_strokes, sizeof(i32), 1, fd) ) {
                        for ( i32 stroke_i = 0;
                              could_write_strokes && stroke_i < num_strokes;
                              ++stroke_i ) {
                            Stroke* stroke = get(&layer->strokes, stroke_i);
                            mlt_assert(stroke->num_points > 0);
                            if ( stroke->num_points > 0 && stroke->num_points <= STROKE_EDIT_POINTS ) {
                                auto* world = milton->canvas->infinite;
                                auto* source = world ? world->lookup(stroke->points,stroke->num_points,stroke->brush.radius) : nullptr;
                                Brush saved_brush = stroke->brush;
                                if (source) saved_brush.radius = source->radius;
                                if ( (cels && !write_data(&stroke->cel,sizeof(i32),1,fd)) ||
                                     !frames.write_id(fd,source ? source->frame : canvas_frame(milton->canvas)) ||
                                     !write_brushes(&saved_brush, 1, fd, milton_binary_version) ||
                                     !write_data(&stroke->flags, sizeof(stroke->flags), 1, fd) ||
                                     !write_data(&stroke->num_points, sizeof(i32), 1, fd) ||
                                     !geometry.write(fd,source ? source->original.data() : stroke->points,stroke->num_points) ||
                                     !geometry.write(fd,stroke->pressures,stroke->num_points) ||
                                     !write_data(&stroke->layer_id, sizeof(i32), 1, fd) ) {
                                    could_write_strokes = false;
                                    break;
                                }
                                if ( milton_binary_version >= MLT_VERSION_TILT ) {
                                    i32 angle_count = stroke->angles ? stroke->num_points : 0;
                                    if ( !write_data(&angle_count, sizeof(angle_count), 1, fd)
                                         || (angle_count && !geometry.write(fd,stroke->angles,angle_count)) ) {
                                        could_write_strokes = false;
                                        break;
                                    }
                                }
                            } else {
                                could_write_strokes = false;
                                milton_log("WARNING: Trying to write a stroke of size %d\n", stroke->num_points);
                            }
                        }
                    } else {
                        could_write_strokes = false;
                    }

                    if ( !could_write_strokes ) {
                        could_write_effects = false;
                    }
                    else {
                        i64 num_effects = 0;
                        for ( LayerEffect* e = layer->effects; e != NULL; e = e->next ) {
                            ++num_effects;
                        }
                        if ( write_data(&num_effects, sizeof(num_effects), 1, fd) ) {
                            for ( LayerEffect* e = layer->effects; e != NULL; e = e->next ) {
                                if ( write_data(&e->type, sizeof(e->type), 1, fd) &&
                                     write_data(&e->enabled, sizeof(e->enabled), 1, fd) ) {
                                    switch (e->type) {
                                        case LayerEffectType_BLUR: {
                                            if ( !write_data(&e->blur.original_scale, sizeof(e->blur.original_scale), 1, fd) ||
                                                 !write_data(&e->blur.kernel_size, sizeof(e->blur.kernel_size), 1, fd) ||
                                                 !write_effect_origin(fd,e,milton_binary_version>=MLT_VERSION_FRAMES) ) {
                                                could_write_effects = false;
                                            }
                                        } break;
                                    }
                                }
                                else {
                                    could_write_effects = false;
                                }
                            }
                        }
                    }
                    if ( could_write_strokes && could_write_effects && milton_binary_version >= 11 ) {
                        i32 count = layer::group_count(layer->groups);
                        could_write_effects = write_data(&count, sizeof(count), 1, fd)
                                              && write_layer_groups(layer->groups, fd,milton_binary_version>=MLT_VERSION_FRAMES);
                        for ( i64 i = 0; could_write_effects && i < layer->strokes.count; ++i ) {
                            Stroke* stroke = get(&layer->strokes, i);
                            could_write_effects = stroke->group_id >= 0 && stroke->group_id <= count
                                && write_data(&stroke->group_id, sizeof(stroke->group_id), 1, fd);
                        }
                    }
                    if (!could_write_strokes || !could_write_effects) {
                        could_write_layer_contents = false;
                    }
                }

                if ( could_write_layer_contents ) {
                    b32 could_write_picker = true;
                    if ( milton_binary_version >= 5 ) {
                        v3f rgb = gui_get_picker_rgb(milton->gui);
                        could_write_picker = write_data(&rgb, sizeof(rgb), 1, fd);
                    }
                    else {
                        could_write_picker = write_data(&milton->gui->picker.data, sizeof(PickerData), 1, fd);
                    }

                    //
                    // Buttons
                    //
                    b32 could_write_buttons = true;

                    if ( could_write_picker ) {
                        i32 button_count = LEGACY_PICKER_HISTORY_COUNT;
                        MiltonGui* gui = milton->gui;
                        // Write
                        could_write_buttons = write_data(&button_count, sizeof(i32), 1, fd);
                        ColorButton* b = gui->picker.color_buttons;
                        for ( i32 i = 0; could_write_buttons && i < button_count; ++i, b = b->next ) {
                            could_write_buttons = write_data(&b->rgba, sizeof(v4f), 1, fd);
                        }
                    }
                    else {
                        could_write_buttons = false;
                    }

                    if ( could_write_buttons ) {

                        //
                        // Brush
                        //
                        b32 could_write_brushes = true;

                        u16 num_brushes = milton_binary_version >= MLT_VERSION_WIDE_BRUSH ? BrushEnum_COUNT : 3;
                        if ( !write_data(&num_brushes, sizeof(num_brushes), 1, fd) ||
                             !write_brushes(milton->brushes, num_brushes, fd, milton_binary_version) ) {
                            could_write_brushes = false;
                        }
                        if ( could_write_brushes && !write_data(&milton->brush_sizes, sizeof(i32), num_brushes, fd) ) {
                            could_write_brushes = false;
                        }

                        if ( could_write_brushes ) {
                            history_count = (i32)snapshot.history.size();

                            //
                            // Undo history
                            //

                            if ( snapshot.history.size() <= INT_MAX &&
                                 write_data(&history_count, sizeof(history_count), 1, fd) &&
                                 write_data(snapshot.history.data(), sizeof(HistoryElement), (size_t)history_count, fd) &&
                                 write_animation_history(fd,snapshot) ) {

                                //
                                // Layer alpha
                                //
                                b32 could_write_layer_alpha = true;

                                if ( milton_binary_version >= 3 ) {
                                    Layer* l = milton->canvas->root_layer;
                                    for ( i64 i = 0;
                                          could_write_layer_alpha && i < num_layers;
                                          ++i ) {
                                        mlt_assert(l);
                                        if ( !write_data(&l->alpha, sizeof(l->alpha), 1, fd) ) {
                                            could_write_layer_alpha = false;
                                        }
                                        l = l->next;
                                    }
                                }

                                if ( could_write_layer_alpha ) {

                                  //
                                  // Grid Sizes
                                  //

                                  b32 could_write_grid_sizes = true;

                                  if ( milton_binary_version >= 10 ) {
                                    if ( !write_data(&milton->grid_rows, sizeof(milton->grid_rows), 1, fd) ||
                                         !write_data(&milton->grid_columns, sizeof(milton->grid_columns), 1, fd) ) {
                                      could_write_grid_sizes = false;
                                    }
                                  }

                                  //
                                  // Done.
                                  //
                                  if ( could_write_grid_sizes ) {
                                    u32 magic = PICKER_HISTORY_FOOTER_MAGIC;
                                    bool wrote_history = write_data(&magic, sizeof(magic), 1, fd);
                                    ColorButton* extra = milton->gui->picker.color_buttons;
                                    for ( i32 i = 0; i < LEGACY_PICKER_HISTORY_COUNT; ++i ) { extra = extra->next; }
                                    for ( ; wrote_history && extra; extra = extra->next ) {
                                        wrote_history = write_data(&extra->rgba, sizeof(v4f), 1, fd);
                                    }
                                    if ( wrote_history && milton_binary_version >= 12 ) {
                                        u32 background_magic = BACKGROUND_HISTORY_FOOTER_MAGIC;
                                        if ( milton->canvas->background_changes.count > MAX_BACKGROUND_HISTORY ) {
                                            milton_log("Too many background color history entries to save.\n");
                                            wrote_history = false;
                                        } else {
                                            i32 count = (i32)milton->canvas->background_changes.count;
                                            wrote_history = write_data(&background_magic, sizeof(background_magic), 1, fd)
                                                && write_data(&count, sizeof(count), 1, fd)
                                                && write_data(milton->canvas->background_changes.data,
                                                              sizeof(BackgroundColorChange), (size_t)count, fd);
                                        }
                                        i64 bookmark_count = milton->canvas->bookmarks.count;
                                        if ( wrote_history && bookmark_count > 0 ) {
                                            u32 bookmark_magic = VIEW_BOOKMARKS_FOOTER_MAGIC;
                                            i32 n = (i32)min(bookmark_count, (i64)MAX_VIEW_BOOKMARKS);
                                            wrote_history = write_data(&bookmark_magic, sizeof(bookmark_magic), 1, fd)
                                                && write_data(&n, sizeof(n), 1, fd)
                                                && frames.bookmarks(fd,milton->canvas->bookmarks.data,n);
                                        }
                                        if ( wrote_history ) {
                                            wrote_history = write_stroke_masks_footer(milton->canvas, fd, frames, &geometry);
                                        }
                                        if ( wrote_history && milton_binary_version >= MLT_VERSION_BITMAP_TIPS ) {
                                            wrote_history = write_empty_tip_footer(fd);
                                        }
                                        if ( wrote_history && milton_binary_version >= MLT_VERSION_SPECKLE_MAPS ) {
                                            wrote_history = write_speckle_maps_footer(milton->canvas, fd);
                                        }
                                        if ( wrote_history && milton->canvas->flight_path.count > 0 ) {
                                            if ( milton->canvas->flight_path.count > MAX_FLIGHT_PATH_KEYFRAMES
                                                 || !isfinite(milton->flight_path->duration)
                                                 || milton->flight_path->duration < 0.0
                                                 || milton->flight_path->duration > 3600.0 ) {
                                                milton_log("Invalid flight path state while saving.\n");
                                                wrote_history = false;
                                            } else {
                                                u32 flight_path_magic = FLIGHT_PATH_V3_FOOTER_MAGIC;
                                                i32 count = (i32)milton->canvas->flight_path.count;
                                                wrote_history = write_data(&flight_path_magic, sizeof(flight_path_magic), 1, fd)
                                                    && write_data(&count, sizeof(count), 1, fd)
                                                    && write_data(&milton->flight_path->duration,
                                                                  sizeof(milton->flight_path->duration), 1, fd)
                                                    && write_data(&milton->flight_path->loop,
                                                                  sizeof(milton->flight_path->loop), 1, fd);
                                                for ( i32 i = 0; wrote_history && i < count; ++i ) {
                                                    PersistFlightPathKeyframeV3 saved =
                                                        persist_flight_path_keyframe(
                                                            milton->canvas->flight_path[i]);
                                                    wrote_history = frames.write_id(fd,milton->canvas->flight_path[i].frame_id)
                                                                 && write_data(&saved, sizeof(saved), 1, fd);
                                                }
                                            }
                                        }
                                        if ( wrote_history ) {
                                            const u32 perspective_magic =
                                                PERSPECTIVE_CURRENT_FOOTER_MAGIC;
                                            const u32 perspective_version =
                                                frames.guide_frames ? 2 : PERSPECTIVE_CURRENT_FORMAT_VERSION;
                                            const PersistPerspectiveCurrent state =
                                                persist_perspective(milton->canvas->perspective);
                                            PerspectiveState mode_states[PerspectiveMode_COUNT];
                                            memcpy(mode_states, milton->canvas->perspective_mode_states,
                                                   sizeof(mode_states));
                                            mode_states[milton->canvas->perspective.mode] =
                                                milton->canvas->perspective;
                                            PersistPerspectiveCurrent saved_mode_states[PerspectiveMode_COUNT];
                                            for ( i32 i = 0; i < PerspectiveMode_COUNT; ++i ) {
                                                saved_mode_states[i] = persist_perspective(mode_states[i]);
                                            }
                                            i32 guide_count =
                                                (i32)min(milton->canvas->perspective_guides.count,
                                                         (i64)MAX_PERSPECTIVE_GUIDES);
                                            const u32 payload_size =
                                                (u32)(sizeof(state)
                                                      + sizeof(saved_mode_states)
                                                      + sizeof(guide_count)
                                                      + (frames.guide_frames ? sizeof(u32)*(1+PerspectiveMode_COUNT+guide_count) : 0)
                                                      + (size_t)guide_count
                                                        * sizeof(PersistPerspectiveGuideCurrent));
                                            wrote_history = write_data(&perspective_magic,
                                                                       sizeof(perspective_magic), 1, fd)
                                                && write_data(&perspective_version,
                                                              sizeof(perspective_version), 1, fd)
                                                && write_data(&payload_size,
                                                              sizeof(payload_size), 1, fd)
                                                && write_data(&state, sizeof(state), 1, fd)
                                                && write_data(saved_mode_states,
                                                              sizeof(saved_mode_states), 1, fd)
                                                && write_data(&guide_count, sizeof(guide_count), 1, fd)
                                                ;
                                            for ( i32 i = 0; wrote_history && i < guide_count; ++i ) {
                                                const PerspectiveGuide& guide =
                                                    milton->canvas->perspective_guides[i];
                                                PersistPerspectiveGuideCurrent saved = {};
                                                memcpy(saved.name, guide.name, sizeof(saved.name));
                                                saved.state = persist_perspective(guide.state);
                                                wrote_history = write_data(&saved, sizeof(saved), 1, fd);
                                            }
                                            if (frames.guide_frames) {
                                                auto id=[&](const PerspectiveState& mode) {
                                                    u32 frame=InfiniteCanvas::guide_unchanged(mode)
                                                        ? mode.source_frame : canvas_frame(milton->canvas);
                                                    wrote_history=wrote_history && frames.write_id(fd,frame);
                                                };
                                                id(milton->canvas->perspective);
                                                for (auto& mode : mode_states) id(mode);
                                                for (int i=0;i<guide_count;++i) id(milton->canvas->perspective_guides[i].state);
                                            }
                                        }
                                    }
                                    could_write_milton_state = wrote_history;
                                  }
                                }
                            }
                        }
                    }
                }
            }
        }

        if ( could_write_milton_state ) {
            could_write_milton_state = write_preview_footer(milton->save_frame, fd);
        }
        int file_error = ferror(fd);
        if ( file_error == 0 ) {
            int close_ret = fclose(fd);
            if ( close_ret == 0 ) {
                if ( !could_write_milton_state ) {
                    platform_dialog(loc(TXT_dialog_milton_failed_to_write_to_the_file), loc(TXT_dialog_save_error));
                }
                else {
                    if ( platform_move_file(tmp_fname, milton->persist->mlt_file_path) ) {
                        //  \o/
                        milton_save_postlude(milton);
                    }
                    else {
                        milton_log("Could not move file. Moving on. Avoiding this save.\n");
                        milton->flags |= MiltonStateFlags_MOVE_FILE_FAILED;
                    }
                }
            }
            else {
                milton_log("File error when closing handle. Error code %d. \n", close_ret);
            }
        }
        else {
            milton_log("File IO error. Error code %d. \n", file_error);
        }


    }
    else {
        milton_die_gracefully(loc(TXT_fatal_create_output));
    }
    u64 bytes_written = end_data_tracking();
    return bytes_written;
}

PATH_CHAR*
milton_get_last_canvas_fname()
{
    PATH_CHAR* last_fname = (PATH_CHAR*)mlt_calloc(MAX_PATH, sizeof(PATH_CHAR), "Strings");

    PATH_CHAR full[MAX_PATH] = {};

    PATH_STRCPY(full, TO_PATH_STR("saved_path"));
    platform_fname_at_config(full, MAX_PATH);
    FILE* fd = platform_fopen(full, TO_PATH_STR("rb"));

    b32 valid = false;
    if ( fd ) {
        u64 len = 0;
        if ( fread(&len, sizeof(len), 1, fd) == 1 && len > 1 && len <= MAX_PATH ) {
            valid = fread(last_fname, sizeof(PATH_CHAR), (size_t)len, fd) == len
                 && last_fname[len - 1] == 0;
        }
        fclose(fd);
        if ( !valid ) { milton_log("Invalid saved canvas path; opening the default canvas.\n"); }
    }
    if ( !valid ) {
        mlt_free(last_fname, "Strings");
        last_fname = NULL;
    }

    return last_fname;

}

void
milton_set_last_canvas_fname(PATH_CHAR* last_fname)
{
    //PATH_CHAR* full = (PATH_CHAR*)mlt_calloc(MAX_PATH, sizeof(char));
    //wcscpy(full, "last_canvas_fname");
    PATH_CHAR full[MAX_PATH] = { TO_PATH_STR("saved_path") };
    platform_fname_at_config(full, MAX_PATH);
    FILE* fd = platform_fopen(full, TO_PATH_STR("wb"));
    if ( fd ) {
        u64 len = PATH_STRLEN(last_fname)+1;
        fwrite(&len, sizeof(len), 1, fd);
        fwrite(last_fname, sizeof(*last_fname), len, fd);
        fclose(fd);
    }
}

// Called by stb_image
static void
write_func(void* context, void* data, int size)
{
    FILE* fd = *(FILE**)context;

    if ( fd ) {
        size_t written = fwrite(data, (size_t)size, 1, fd);
        if ( written != 1 ) {
            fclose(fd);
            *(FILE**)context = NULL;
        }
    }
}

#include "image_writer.cc"

b32
