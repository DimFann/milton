// Portions from upstream src/persist.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

// Check unusually large payloads before reserving contiguous arena space.
// Ordinary strokes stay on the sequential read path.
static bool
persist_has_payload(FILE* file, i64 bytes)
{
#if defined(_WIN32)
    const auto tell_file = _ftelli64;
    const auto seek_file = _fseeki64;
#else
    const auto tell_file = ftello;
    const auto seek_file = fseeko;
#endif
    const auto start = tell_file(file);
    if (start < 0 || seek_file(file,0,SEEK_END)) return false;
    const auto end = tell_file(file);
    return !seek_file(file,start,SEEK_SET) && end >= start && end-start >= bytes;
}

static bool
read_stroke_masks_footer(CanvasState* canvas, FILE* fd, b32 chained, GeometryCodec* geometry = nullptr)
{
    i32 mask_count = 0;
    if ( !fread_checked(&mask_count, sizeof(mask_count), 1, fd) || mask_count <= 0 || mask_count > (1 << 20) ) {
        return false;
    }
    i64 first = canvas->masks.count;
    for ( i32 m = 0; m < mask_count; ++m ) {
        i32 count = 0;
        u32 frame_id = 0;
        if (!read_frame_id(fd,canvas,frame_id)) return false;
        i32 parent = -1;
        u32 flags = 0;
        if ( !fread_checked(&count, sizeof(count), 1, fd) || count < 3 || count > MAX_STROKE_MASK_POINTS ) {
            return false;
        }
        if ( chained && (!fread_checked(&parent, sizeof(parent), 1, fd) || !fread_checked(&flags, sizeof(flags), 1, fd)
                         || parent < -1 || parent >= m || (flags & ~1u)) ) {
            return false;
        }
        StrokeMask* parent_mask = parent >= 0 ? canvas->masks[first + parent] : NULL;
        if ( parent_mask && parent_mask->depth >= STROKE_MASK_MAX_DEPTH ) { return false; }
        if (count > 16384 && !persist_has_payload(fd,geometry && geometry->compact ? ((i64(count)+4095)/4096)*8 : i64(count)*sizeof(v2l))) return false;
        v2l* points = (v2l*)mlt_calloc((size_t)count, sizeof(v2l), "Persist");
        if ( !points ) { return false; }
        bool read = geometry ? geometry->read(fd,points,count) : fread_checked(points, sizeof(v2l), (size_t)count, fd);
        StrokeMask* mask = read ? stroke_mask_create(points, count) : NULL;
        mlt_free(points, "Persist");
        if ( !mask ) { return false; }
        mask->inverted = (flags & 1u) != 0;
        mask->parent = parent_mask;
        mask->depth = parent_mask ? parent_mask->depth + 1 : 1;
        if (canvas->infinite)
            canvas->infinite->mask(*mask,frame_id,canvas_frame(canvas));
        push(&canvas->masks, mask);
    }
    i64 entry_count = 0;
    if ( !fread_checked(&entry_count, sizeof(entry_count), 1, fd) || entry_count < 0 ) { return false; }
    Layer* layer = NULL;
    for ( i64 e = 0; e < entry_count; ++e ) {
        i32 layer_id = 0;
        i64 stroke_index = 0;
        i32 mask_index = 0;
        if ( !fread_checked(&layer_id, sizeof(layer_id), 1, fd)
             || !fread_checked(&stroke_index, sizeof(stroke_index), 1, fd)
             || !fread_checked(&mask_index, sizeof(mask_index), 1, fd)
             || mask_index < 0 || mask_index >= mask_count ) {
            return false;
        }
        if ( !layer || layer->id != layer_id ) {
            for ( layer = canvas->root_layer; layer && layer->id != layer_id; layer = layer->next ) {}
        }
        if ( !layer || stroke_index < 0 || stroke_index >= layer->strokes.count ) { return false; }
        auto* stroke = get(&layer->strokes,stroke_index);
        stroke->mask = canvas->masks[first+mask_index];
        if (stroke->large_dab) {
            u32 current=canvas_frame(canvas);
            canvas->infinite->stroke(*stroke,current,current);
        }
    }
    return true;
}

static bool
perspective_state_valid(const PerspectiveState& state)
{
    return (state.enabled == 0 || state.enabled == 1)
        && (state.snap == 0 || state.snap == 1)
        && state.mode >= PerspectiveMode_1_POINT && state.mode < PerspectiveMode_COUNT
        && (state.initialized == 0 || state.initialized == 1)
        && (state.axis_horizon_lock == 0 || state.axis_horizon_lock == 1)
        && (state.snap_all_tools == 0 || state.snap_all_tools == 1)
        && (state.snap_vertical == 0 || state.snap_vertical == 1)
        && state.horizontal_scalar >= -1.0f && state.horizontal_scalar <= 1.0f
        && state.vertical_scalar >= -1.0f && state.vertical_scalar <= 1.0f
        && state.initialized_mode >= PerspectiveMode_1_POINT
        && state.initialized_mode < PerspectiveMode_COUNT;
}

static bool
read_perspective_current_footer(CanvasState* canvas, FILE* fd)
{
    u32 version = 0;
    u32 payload_size = 0;
    if ( !fread_checked(&version, sizeof(version), 1, fd)
         || !fread_checked(&payload_size, sizeof(payload_size), 1, fd)
         || payload_size > 256 * 1024 ) {
        return false;
    }
    u8* payload = (u8*)mlt_calloc(payload_size ? payload_size : 1, 1, "Persist");
    if ( !payload || !fread_checked(payload, 1, payload_size, fd) ) {
        if ( payload ) { mlt_free(payload, "Persist"); }
        return false;
    }
    bool framed=version==2 && canvas->infinite;
    if ( !framed && version != PERSPECTIVE_CURRENT_FORMAT_VERSION ) {
        milton_log("Discarding unsupported perspective metadata version %u.\n", version);
        mlt_free(payload, "Persist");
        return true;
    }

    const size_t fixed_size = sizeof(PersistPerspectiveCurrent)
                            + PerspectiveMode_COUNT * sizeof(PersistPerspectiveCurrent)
                            + sizeof(i32);
    bool valid = payload_size >= fixed_size;
    size_t offset = 0;
    PersistPerspectiveCurrent saved_state = {};
    PersistPerspectiveCurrent saved_modes[PerspectiveMode_COUNT] = {};
    i32 guide_count = 0;
    PerspectiveGuide* guides = NULL;
    if ( valid ) {
        memcpy(&saved_state, payload + offset, sizeof(saved_state));
        offset += sizeof(saved_state);
        memcpy(saved_modes, payload + offset, sizeof(saved_modes));
        offset += sizeof(saved_modes);
        memcpy(&guide_count, payload + offset, sizeof(guide_count));
        offset += sizeof(guide_count);
        valid = guide_count >= 0 && guide_count <= MAX_PERSPECTIVE_GUIDES
             && payload_size - offset
                == (size_t)guide_count * sizeof(PersistPerspectiveGuideCurrent)
                   + (framed ? sizeof(u32)*(1+PerspectiveMode_COUNT+guide_count) : 0);
    }
    if ( valid ) {
        guides = (PerspectiveGuide*)mlt_calloc(
            (size_t)max(guide_count, 1), sizeof(PerspectiveGuide), "Persist");
        valid = guides != NULL;
    }
    if ( valid ) {
        for ( i32 i = 0; i < guide_count; ++i ) {
            PersistPerspectiveGuideCurrent saved = {};
            memcpy(&saved, payload + offset + (size_t)i * sizeof(saved), sizeof(saved));
            memcpy(guides[i].name, saved.name, sizeof(guides[i].name));
            guides[i].name[PERSPECTIVE_GUIDE_NAME_LEN - 1] = 0;
            guides[i].state = restore_perspective(saved.state);
            valid = valid && perspective_state_valid(guides[i].state);
        }
    }
    PerspectiveState state = restore_perspective(saved_state);
    PerspectiveState mode_states[PerspectiveMode_COUNT] = {};
    for ( i32 i = 0; i < PerspectiveMode_COUNT; ++i ) {
        mode_states[i] = restore_perspective(saved_modes[i]);
        valid = valid && perspective_state_valid(mode_states[i]);
    }
    valid = valid && perspective_state_valid(state);
    if (valid && framed) {
        offset+=size_t(guide_count)*sizeof(PersistPerspectiveGuideCurrent);
        auto project=[&](PerspectiveState& mode) {
            u32 frame;
            memcpy(&frame,payload+offset,sizeof(frame));
            offset+=sizeof(frame);
            if (frame>=canvas->infinite->frames.size()) valid=false;
            else canvas->infinite->guide(mode,frame,canvas_frame(canvas));
        };
        project(state);
        for (auto& mode : mode_states) project(mode);
        for (int i=0;i<guide_count;++i) project(guides[i].state);
    }
    if ( valid ) {
        canvas->perspective = state;
        memcpy(canvas->perspective_mode_states, mode_states, sizeof(mode_states));
        reset(&canvas->perspective_guides);
        reserve(&canvas->perspective_guides, guide_count);
        for ( i32 i = 0; i < guide_count; ++i ) { push(&canvas->perspective_guides, guides[i]); }
        canvas->perspective_mode_states[canvas->perspective.mode] = canvas->perspective;
    }
    if ( guides ) { mlt_free(guides, "Persist"); }
    mlt_free(payload, "Persist");
    if ( !valid ) { milton_log("Discarding malformed perspective metadata.\n"); }
    return valid;
}

void
milton_load(Milton* milton, b32 confirm_upgrade, b32 upgrade_resolution)
{
    // Declare variables here to silence compiler warnings about using GOTO.
    RetiredStrokes retired;
    GeometryCodec geometry;
    u32 blocks_left = max_animation_blocks;
    i32 history_count = 0;
    i32 num_layers = 0;
    i32 saved_working_layer_id = 0;
    int err = 0;

    i32 layer_guid = 0;
    ColorButton* btn = NULL;
    MiltonGui* gui = NULL;
    auto saved_size = milton->view->screen_size;
    v2i file_size = saved_size;

    milton_log("Loading file %s\n", milton->persist->mlt_file_path);
    // Reset the canvas.
    milton_reset_canvas(milton);
    milton->flags &= ~MiltonStateFlags_AUTOSAVE_BLOCKED;
    // Files without a resolution tag use legacy coordinates.
    milton->persist->coordinate_resolution = MLT_RESOLUTION_LEGACY;

    CanvasState* canvas = milton->canvas;
#define READ(address, size, num, fd) do { ok = fread_checked(address,size,num,fd); if (!ok){ goto END; } } while(0)

    // Unload gpu data if the strokes have been cooked.
    gpu_free_strokes(milton->renderer, milton->canvas);
    mlt_assert(milton->persist->mlt_file_path);
    FILE* fd = platform_fopen(milton->persist->mlt_file_path, TO_PATH_STR("rb"));
    b32 ok = true;  // fread check
    b32 handled = false;  // when ok==false but we don't need to prompt a scary message.

    if ( fd ) {
        u32 milton_binary_version = (u32)-1;
        u32 milton_magic = (u32)-1;
        READ(&milton_magic, sizeof(u32), 1, fd);
        READ(&milton_binary_version, sizeof(u32), 1, fd);
        if (milton_binary_version == MLT_VERSION_ANIMATION) {
            READ(&milton_binary_version,4,1,fd);
            if (milton_binary_version < 13 || milton_binary_version > MLT_VERSION_COMPACT) {
                ok = false;
                goto END;
            }
            canvas->animation = new AnimationTimeline;
        }
        if (milton_binary_version==MLT_VERSION_COMPACT) {
            geometry.compact=true;
            READ(&milton_binary_version,sizeof(u32),1,fd);
            if (milton_binary_version<13 || milton_binary_version>MLT_VERSION_FRAMES) { ok=false; goto END; }
        }

        if (ok) {
            if ( milton_binary_version < MILTON_MINOR_VERSION ) {
                if ( !confirm_upgrade || platform_dialog_yesno (loc(TXT_upgrade_confirm), loc(TXT_upgrade_title)) ) {
                    milton->persist->mlt_binary_version = MILTON_MINOR_VERSION;
                    milton_log("Updating this file to latest mlt version.\n");
                } else {
                    ok = false;
                    handled = true;
                    goto END;
                }
            } else {
                milton->persist->mlt_binary_version = milton_binary_version;
            }
        }

        if ( milton_binary_version > MLT_VERSION_FRAMES ) {
            platform_dialog(loc(TXT_dialog_this_file_was_created_with_a_newer_version), loc(TXT_dialog_could_not_open));

            // Stop loading, but exit without prompting.
            ok = false;
            handled = true;
            goto END;
        }

        if ( milton_binary_version >= MLT_VERSION_WIDE_BRUSH ) {
            u32 resolution = 0;
            READ(&resolution, sizeof(resolution), 1, fd);
            if ( resolution != MLT_RESOLUTION_LEGACY && resolution != MLT_RESOLUTION_DEEP ) {
                milton_log("Unsupported canvas coordinate resolution %u.\n", resolution);
                platform_dialog(loc(TXT_dialog_this_canvas_uses_an_unsupported_coordinate_resolution), loc(TXT_dialog_could_not_open));
                ok = false;
                handled = true;
                goto END;
            }
            milton->persist->coordinate_resolution = resolution;
        }

        if ( milton_binary_version >= 9 ) {
            // Defaults
            *milton->view = {};

            READ(&milton->view->size, sizeof(u32), 1, fd); // Read size.
            if (milton->view->size > sizeof(CanvasView)) {
                ok = false;
                handled = true;
                goto END;
            }
            READ((u8*)milton->view + offsetof(CanvasView, screen_size),
                milton->view->size - sizeof(u32),
                1,
                fd);  // Rest of the struct.

            milton->view->size = sizeof(CanvasView);
        }
        else if ( milton_binary_version >= 4 && milton_binary_version < 9) {
            init_view(milton->view, milton_default_background_color(milton->settings),
                      milton->view->screen_size.x, milton->view->screen_size.y, MILTON_DEFAULT_SCALE);

            size_t bytes_offset = offsetof(CanvasView, screen_size);

            READ((u8*)milton->view + bytes_offset, sizeof(CanvasViewPreV9), 1, fd);

            // Patch angle, which was stomped by the old num_layers member, which we don't use anymore.
            milton->view->angle = 0.0f;
        } else {
            CanvasViewPreV4 legacy_view = {};
            READ(&legacy_view, sizeof(CanvasViewPreV4), 1, fd);
            milton->view->screen_size = legacy_view.screen_size;
            milton->view->scale = legacy_view.scale;
            milton->view->zoom_center = legacy_view.zoom_center;
            milton->view->pan_center = VEC2L(legacy_view.pan_center * -1);
            milton->view->background_color = legacy_view.background_color;
            milton->view->working_layer_id = legacy_view.working_layer_id;
            milton->view->angle = 0.0f;
        }

        // Keep the canvas point at the center even across window sizes.
        file_size = milton->view->screen_size;
        if ( file_size.w > 0 && file_size.h > 0 && saved_size.w > 0 && saved_size.h > 0 ) {
            v2i& anchor = milton->view->zoom_center;
            i64 x = (i64)anchor.x + saved_size.w/2 - file_size.w/2;
            i64 y = (i64)anchor.y + saved_size.h/2 - file_size.h/2;
            if ( x >= INT32_MIN && x <= INT32_MAX && y >= INT32_MIN && y <= INT32_MAX ) {
                anchor = {(i32)x, (i32)y};
            }
        }
        milton->view->screen_size = saved_size;

        // The process of loading changes state. working_layer_id changes when creating layers.
        saved_working_layer_id = milton->view->working_layer_id;

        if ( milton_magic != MILTON_MAGIC_NUMBER ) {
            platform_dialog(loc(TXT_dialog_mlt_file_could_not_be_loaded_magic_number), loc(TXT_dialog_problem));
            milton_unset_last_canvas_fname();
            ok = false;
            goto END;
        }

        num_layers = 0;
        READ(&num_layers, sizeof(i32), 1, fd);
        READ(&layer_guid, sizeof(i32), 1, fd);
        if (canvas->animation && !read_animation_settings(fd,*canvas->animation)) {
            ok = false;
            goto END;
        }
        if (milton_binary_version>=MLT_VERSION_FRAMES &&
            (milton->persist->coordinate_resolution!=MLT_RESOLUTION_DEEP || !read_frames(fd,canvas))) {
            ok = false;
            goto END;
        }

        for ( int layer_i = 0; ok && layer_i < num_layers; ++layer_i ) {
            i32 len = 0;
            READ(&len, sizeof(i32), 1, fd);

            if ( len > MAX_LAYER_NAME_LEN ) {
                milton_log("Corrupt file. Layer name is too long.\n");
                ok = false;
                goto END;
            }

            if (ok) { milton_new_layer(milton); }

            Layer* layer = milton->canvas->working_layer;

            READ(layer->name, sizeof(char), (size_t)len, fd);

            READ(&layer->id, sizeof(i32), 1, fd);
            READ(&layer->flags, sizeof(layer->flags), 1, fd);
            if (canvas->animation && !read_animation_row(fd,*canvas->animation,layer->id,blocks_left)) {
                ok = false;
                goto END;
            }
            if (!canvas->animation) {
                layer->flags &= ~LayerFlags_ANIMATION;
            } else if (!canvas->animation->keys[layer->id].empty()) {
                // Early MLT 23 files had frame rows but no explicit layer type.
                layer->flags |= LayerFlags_ANIMATION;
            }

            if ( ok ) {
                const bool cels = canvas->animation && (layer->flags & mlt_layer_cels);
                layer->flags &= ~mlt_layer_cels;
                if (cels) {
                    READ(&layer->static_cel,sizeof(i32),1,fd);
                    if (layer->static_cel < 0 || layer->static_cel > (INT_MAX >> 3)) { ok=false; goto END; }
                }
                i32 num_strokes = 0;
                READ(&num_strokes, sizeof(i32), 1, fd);

                // Early animation layers allowed drawing before adding any holds.
                if (!cels && layer->animated() && num_strokes && canvas->animation->keys[layer->id].empty()) {
                    auto& t = *canvas->animation;
                    t.keys[layer->id].push_back({t.playback_start,t.playback_end,true});
                }
                for ( i32 stroke_i = 0; ok && stroke_i < num_strokes; ++stroke_i ) {
                    Stroke stroke = {};

                    if (cels) {
                        READ(&stroke.cel,sizeof(i32),1,fd);
                        if (stroke.cel < 0 || stroke.cel > (INT_MAX >> 3)) { ok=false; goto END; }
                    }
                    stroke.id = milton->canvas->stroke_id_count++;

                    u32 frame_id = 0;
                    if (!read_frame_id(fd,canvas,frame_id)) { ok = false; goto END; }
                    if ( milton_binary_version < 7 ) {
                        BrushPreV7 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        restore_brush_pre_v7(&stroke.brush, saved);

                        // Previous versions used a magic value for the eraser.
                        v4f k_eraser_color = {23,34,45,56};

                        if (stroke.brush.color == k_eraser_color) {
                            stroke.flags |= StrokeFlag_ERASER;
                        }
                        stroke.brush.hardness = 10.0f;
                    }
                    else if ( milton_binary_version < 8 ) {
                        BrushPreV8 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        restore_brush_pre_v8(&stroke.brush, saved);
                        READ(&stroke.flags, sizeof(stroke.flags), 1, fd);
                        stroke.brush.hardness = 2.0f;
                    }
                    else {
                        if (!read_brushes(&stroke.brush, 1, fd, milton_binary_version)) {
                            ok = false;
                            goto END;
                        }
                        READ(&stroke.flags, sizeof(stroke.flags), 1, fd);
                    }

                    READ(&stroke.num_points, sizeof(i32), 1, fd);

                    if (stroke.num_points<=0 || stroke.num_points>STROKE_EDIT_POINTS ||
                        (stroke.num_points>16384 && !persist_has_payload(fd,geometry.compact ? ((i64(stroke.num_points)+4095)/4096)*16 : i64(stroke.num_points)*
                            (sizeof(f32)+(milton_binary_version>=4 ? sizeof(v2l) : sizeof(v2i)))))) {
                        milton_log("Invalid stroke point count %d\n",stroke.num_points);
                        ok=false;
                        goto END;
                    } else {
                        if ( milton_binary_version >= 4 ) {
                            stroke.points = arena_alloc_array(&canvas->arena, stroke.num_points, v2l);
                            if (!geometry.read(fd,stroke.points,stroke.num_points)) { ok=false; goto END; }
                        } else {
                            stroke.points = arena_alloc_array(&canvas->arena, stroke.num_points, v2l);
                            v2i* points_32bit = (v2i*)mlt_calloc((size_t)stroke.num_points, sizeof(v2i), "Persist");

                            READ(points_32bit, sizeof(v2i), (size_t)stroke.num_points, fd);
                            for (int i = 0; i < stroke.num_points; ++i) {
                                stroke.points[i] = VEC2L(points_32bit[i]);
                            }
                        }
#if STROKE_DEBUG_VIZ
                        stroke.debug_flags = arena_alloc_array(&canvas->arena, stroke.num_points, int);
#endif
                        stroke.pressures = arena_alloc_array(&canvas->arena, stroke.num_points, f32);
                        if (!geometry.read(fd,stroke.pressures,stroke.num_points)) { ok=false; goto END; }
                        READ(&stroke.layer_id, sizeof(i32), 1, fd);
                        if ( milton_binary_version >= 13 ) {
                            i32 angle_count = 0;
                            READ(&angle_count, sizeof(angle_count), 1, fd);
                            if ( angle_count != 0 && angle_count != stroke.num_points ) {
                                milton_log("ERROR: Invalid stroke angle count %d\n", angle_count);
                                ok = false;
                                goto END;
                            }
                            if ( angle_count ) {
                                stroke.angles = arena_alloc_array(&canvas->arena, angle_count, f32);
                                if (!geometry.read(fd,stroke.angles,angle_count)) { ok=false; goto END; }
                                for ( i32 ai = 0; ai < angle_count; ++ai ) {
                                    f32 angle = stroke.angles[ai];
                                    if ( angle != angle || angle < -1000.0f || angle > 1000.0f ) {
                                        milton_log("ERROR: Invalid stroke angle\n");
                                        ok = false;
                                        goto END;
                                    }
                                }
                            }
                        }
                        if (canvas->infinite && frame_id!=canvas_frame(canvas))
                            canvas->infinite->stroke(stroke,frame_id,canvas_frame(canvas));
                        if (!stroke.large_dab) stroke.bounding_rect = bounding_box_for_stroke(&stroke);
                        layer::layer_push_stroke(layer, stroke);
                    }
                }

                // Pressure opacity is a live tool option, not a property to inherit from saved paint.
                if (layer->id == saved_working_layer_id) {
                    i64 stroke_count = count(&layer->strokes);
                    if (stroke_count > 0) {
                        u32 pressure_flag = milton->working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY;
                        milton->working_stroke.flags = (layer->strokes[ stroke_count - 1]->flags
                                                       & ~(StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_FILL)) | pressure_flag;
                    }
                }
            }

            if ( milton_binary_version >= 4 ) {
                i64 num_effects = 0;
                READ(&num_effects, sizeof(num_effects), 1, fd);
                if ( num_effects > 0 ) {
                    LayerEffect** e = &layer->effects;
                    for ( i64 i = 0; i < num_effects; ++i ) {
                        mlt_assert(*e == NULL);
                        *e = arena_alloc_elem(&canvas->arena, LayerEffect);
                        READ(&(*e)->type, sizeof((*e)->type), 1, fd);
                        READ(&(*e)->enabled, sizeof((*e)->enabled), 1, fd);
                        switch ((*e)->type) {
                            case LayerEffectType_BLUR: {
                                READ(&(*e)->blur.original_scale, sizeof((*e)->blur.original_scale), 1, fd);
                                READ(&(*e)->blur.kernel_size, sizeof((*e)->blur.kernel_size), 1, fd);
                                if (milton_binary_version>=MLT_VERSION_FRAMES) {
                                    READ(&(*e)->source_level,4,1,fd);
                                    READ(&(*e)->source_scale,4,1,fd);
                                    if ((*e)->source_scale<0) { ok=false; goto END; }
                                }
                            } break;
                        }
                        e = &(*e)->next;
                    }
                }
            }
            if ( milton_binary_version >= 11 && !read_layer_groups(layer, &canvas->arena, fd, milton_binary_version) ) {
                milton_log("Corrupt isolated layer groups in canvas.\n");
                ok = false;
                goto END;
            }
            merge_compact_groups(layer);
        }
        milton->view->working_layer_id = saved_working_layer_id;

        if ( milton_binary_version >= 5 ) {
            v3f rgb;
            READ(&rgb, sizeof(v3f), 1, fd);
            gui_picker_from_rgb(&milton->gui->picker, rgb);
        } else {
            READ(&milton->gui->picker.data, sizeof(PickerData), 1, fd);
        }


        // Buttons
        {
            i32 button_count = 0;
            gui = milton->gui;
            btn = gui->picker.color_buttons;

            READ(&button_count, sizeof(i32), 1, fd);
            for ( i32 i = 0; i < button_count; ++i ) {
                v4f rgba;
                READ(&rgba, sizeof(rgba), 1, fd);
                if ( btn ) {
                    btn->rgba = rgba;
                    btn = btn->next;
                }
            }
            for ( ColorButton* clear = btn; clear; clear = clear->next ) {
                clear->rgba = {};
            }
        }

        // Brush
        if ( milton_binary_version >= 2 && milton_binary_version <= 5  ) {
            // PEN, ERASER
            for (int i = 0; i < 2; ++i) {
                BrushPreV7 saved = {};
                READ(&saved, sizeof(saved), 1, fd);
                restore_brush_pre_v7(&milton->brushes[i], saved);
            }
            // Sizes
            READ(&milton->brush_sizes, sizeof(i32), 2, fd);
        }
        else if ( milton_binary_version > 5 ) {
            u16 num_brushes = 0;
            READ(&num_brushes, sizeof(u16), 1, fd);
            if ( num_brushes > BrushEnum_COUNT
                 || (milton_binary_version >= MLT_VERSION_WIDE_BRUSH && num_brushes != BrushEnum_COUNT) ) {
                milton_log("Error loading file: invalid brush count: %d\n", num_brushes);
                ok = false;
                goto END;
            }
            if ( milton_binary_version < 7 ) {
                for (int i = 0; i < num_brushes; ++i) {
                    milton->brushes[i] = default_brush();
                    BrushPreV7 saved = {};
                    READ(&saved, sizeof(saved), 1, fd);
                    restore_brush_pre_v7(&milton->brushes[i], saved);
                }
            }
            else if (milton_binary_version < 8) {
                for (int i = 0; i < num_brushes; ++i) {
                    milton->brushes[i] = default_brush();
                    BrushPreV8 saved = {};
                    READ(&saved, sizeof(saved), 1, fd);
                    restore_brush_pre_v8(&milton->brushes[i], saved);
                }
            }
            else {
                if (!read_brushes(milton->brushes, num_brushes, fd, milton_binary_version)) {
                    ok = false;
                    goto END;
                }

            }

            READ(&milton->brush_sizes, sizeof(i32), num_brushes, fd);
        }

        history_count = 0;
        READ(&history_count, sizeof(history_count), 1, fd);
        reset(&milton->canvas->history);
        reserve(&milton->canvas->history, history_count);
        READ(milton->canvas->history.data, sizeof(*milton->canvas->history.data), (size_t)history_count, fd);
        milton->canvas->history.count = history_count;
        blocks_left = max_animation_blocks;
        for (const auto& h : canvas->history) {
            if (animation_row_history(h.type)) {
                auto row = std::make_shared<AnimationRow>();
                if (!canvas->animation || !canvas->animation->keys.count(h.layer_id) ||
                    !read_animation_blocks(fd,*row,canvas->animation->length,blocks_left)) {
                    ok = false;
                    goto END;
                }
                canvas->animation->undo_rows.push_back(row);
            }
            if (h.type != HistoryElement_ANIMATION_RANGE) { continue; }
            const int end = h.layer_id & 0xffff;
            if (!canvas->animation || h.layer_id < 0 || (h.layer_id >> 16) >= end || end > 9999) {
                ok = false;
                goto END;
            }
        }

        // MLT 3
        // Layer alpha
        if ( milton_binary_version >= 3 ) {
            Layer* l = milton->canvas->root_layer;
            for ( i64 i = 0; ok && i < num_layers; ++i ) {
                mlt_assert(l != NULL);
                READ(&l->alpha, sizeof(l->alpha), 1, fd);
                l = l->next;
            }
        } else {
            for ( Layer* l = milton->canvas->root_layer; l != NULL; l = l->next ) {
                l->alpha = 1.0f;
            }
        }

        // MLT 10
        // Grid sizes
        if ( milton_binary_version >= 10 ) {
          READ(&milton->grid_rows, sizeof(milton->grid_rows), 1, fd);
          READ(&milton->grid_columns, sizeof(milton->grid_columns), 1, fd);
        }

        // Keep the five original swatches in place so older builds can still open the canvas.
        {
            u32 magic = 0;
            size_t read = fread(&magic, 1, sizeof(magic), fd);
            if ( read == sizeof(magic) && magic == PICKER_HISTORY_FOOTER_MAGIC ) {
                ColorButton* extra = milton->gui->picker.color_buttons;
                for ( i32 i = 0; i < LEGACY_PICKER_HISTORY_COUNT; ++i ) { extra = extra->next; }
                for ( ; extra; extra = extra->next ) {
                    READ(&extra->rgba, sizeof(v4f), 1, fd);
                }
            } else if ( ferror(fd) ) {
                ok = false;
            }
        }
        if ( milton_binary_version >= 12 ) {
            u32 magic = 0;
            i32 count = 0;
            READ(&magic, sizeof(magic), 1, fd);
            READ(&count, sizeof(count), 1, fd);
            if ( magic != BACKGROUND_HISTORY_FOOTER_MAGIC || count < 0 || count > MAX_BACKGROUND_HISTORY ) {
                milton_log("Invalid background color history footer.\n");
                ok = false;
                goto END;
            }
            reserve(&canvas->background_changes, count);
            READ(canvas->background_changes.data, sizeof(BackgroundColorChange), (size_t)count, fd);
            canvas->background_changes.count = count;
            for ( i32 i = 0; i < count; ++i ) {
                BackgroundColorChange& change = canvas->background_changes[i];
                for ( int channel = 0; channel < 3; ++channel ) {
                    if ( !(change.before.d[channel] >= 0 && change.before.d[channel] <= 1)
                         || !(change.after.d[channel] >= 0 && change.after.d[channel] <= 1) ) {
                        milton_log("Invalid background color history value.\n");
                        ok = false;
                        goto END;
                    }
                }
            }
            for ( i64 i = 0; i < canvas->history.count; ++i ) {
                HistoryElement& entry = canvas->history[i];
                if ( entry.type == HistoryElement_BACKGROUND_COLOR
                     && (entry.layer_id < 0 || entry.layer_id >= count) ) {
                    milton_log("Invalid background color history index.\n");
                    ok = false;
                    goto END;
                }
            }

            reset(&canvas->bookmarks);
            bool read_bitmap_tips = false;
            bool read_speckle_maps = false;
            u32 footer_magic = 0;
            while ( ok && fread(&footer_magic, 1, sizeof(footer_magic), fd) == sizeof(footer_magic) ) {
              if ( footer_magic == VIEW_BOOKMARKS_FOOTER_MAGIC ) {
                i32 bookmark_count = 0;
                READ(&bookmark_count, sizeof(bookmark_count), 1, fd);
                if ( bookmark_count < 0 || bookmark_count > MAX_VIEW_BOOKMARKS ) {
                    milton_log("Invalid view bookmark footer.\n");
                    ok = false;
                    goto END;
                }
                reserve(&canvas->bookmarks, bookmark_count);
                READ(canvas->bookmarks.data, sizeof(ViewBookmark), (size_t)bookmark_count, fd);
                canvas->bookmarks.count = bookmark_count;
                for ( i32 i = 0; i < bookmark_count; ++i ) {
                    auto& b = canvas->bookmarks[i];
                    if (!canvas->infinite) memset(b.reserved,0,sizeof(b.reserved));
                    else if (bookmark_frame(b)>=canvas->infinite->frames.size()) { ok=false; goto END; }
                    canvas->bookmarks[i].name[VIEW_BOOKMARK_NAME_LEN - 1] = 0;
                }
              } else if ( footer_magic == STROKE_MASKS_FOOTER_MAGIC || footer_magic == STROKE_MASK_CHAINS_FOOTER_MAGIC ) {
                ok = read_stroke_masks_footer(canvas, fd, footer_magic == STROKE_MASK_CHAINS_FOOTER_MAGIC, &geometry);
                if ( !ok ) {
                    milton_log("Invalid stroke mask footer.\n");
                    goto END;
                }
              } else if ( footer_magic == SPECKLE_MAPS_FOOTER_MAGIC ) {
                ok = milton_binary_version >= MLT_VERSION_SPECKLE_MAPS && !read_speckle_maps
                     && read_speckle_maps_footer(canvas, fd, milton_binary_version >= MLT_VERSION_MERGE_PROGRAM);
                if ( !ok ) {
                    milton_log("Invalid embedded speckle map footer.\n");
                    goto END;
                }
                read_speckle_maps = true;
              } else if ( footer_magic == BITMAP_TIPS_FOOTER_MAGIC ) {
                ok = milton_binary_version >= MLT_VERSION_BITMAP_TIPS && !read_bitmap_tips
                     && read_retired_tips(canvas, fd, milton_binary_version, retired);
                if ( !ok ) {
                    milton_log("Invalid bitmap tip footer.\n");
                    goto END;
                }
                read_bitmap_tips = true;
              } else if ( footer_magic == FLIGHT_PATH_FOOTER_MAGIC
                          || footer_magic == FLIGHT_PATH_V2_FOOTER_MAGIC
                          || footer_magic == FLIGHT_PATH_V3_FOOTER_MAGIC ) {
                i32 keyframe_count = 0;
                double duration = 0.0;
                b32 loop = false;
                READ(&keyframe_count, sizeof(keyframe_count), 1, fd);
                READ(&duration, sizeof(duration), 1, fd);
                READ(&loop, sizeof(loop), 1, fd);
                if ( keyframe_count < 0 || keyframe_count > MAX_FLIGHT_PATH_KEYFRAMES
                     || !(duration >= 0.0 && duration <= 3600.0) || (loop != 0 && loop != 1) ) {
                    milton_log("Invalid flight path footer.\n");
                    ok = false;
                    goto END;
                }
                reserve(&canvas->flight_path, keyframe_count);
                reset(&canvas->flight_path);
                double previous_time = -1.0;
                for ( i32 i = 0; ok && i < keyframe_count; ++i ) {
                    FlightPathKeyframe keyframe = {};
                    u32 frame_id = 0;
                    if (!read_frame_id(fd,canvas,frame_id)) { ok=false; goto END; }
                    if ( footer_magic == FLIGHT_PATH_V3_FOOTER_MAGIC ) {
                        PersistFlightPathKeyframeV3 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        keyframe = restore_flight_path_keyframe(saved);
                    } else if ( footer_magic == FLIGHT_PATH_V2_FOOTER_MAGIC ) {
                        PersistFlightPathKeyframeV2 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        keyframe = restore_flight_path_keyframe(saved);
                    } else {
                        PersistFlightPathKeyframeV1 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        keyframe = restore_flight_path_keyframe(saved);
                    }
                    keyframe.frame_id = frame_id;
                    if ( !isfinite(keyframe.time) || keyframe.time < 0.0 || keyframe.time > 3600.0
                         || keyframe.time < previous_time || keyframe.scale <= 0
                         || !isfinite(keyframe.angle) || (keyframe.flipped != 0 && keyframe.flipped != 1)
                         || (keyframe.flythrough != 0 && keyframe.flythrough != 1)
                         || (keyframe.stop != 0 && keyframe.stop != 1)
                         || (keyframe.flythrough && keyframe.stop) ) {
                        milton_log("Invalid flight path keyframe.\n");
                        ok = false;
                        goto END;
                    }
                    previous_time = keyframe.time;
                    push(&canvas->flight_path, keyframe);
                }
                milton->flight_path->duration = max(duration, 0.1);
                milton->flight_path->loop = loop;
                milton->flight_path->playhead = 0.0;
                milton->flight_path->playing = false;
                milton->flight_path->selected_keyframe = -1;
              } else if ( footer_magic == PERSPECTIVE_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V2_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V3_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V4_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V5_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V6_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V7_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V8_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V9_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V10_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V11_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V12_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_CURRENT_FOOTER_MAGIC ) {
                if ( footer_magic == PERSPECTIVE_CURRENT_FOOTER_MAGIC ) {
                    if ( !read_perspective_current_footer(canvas, fd)
                         && !ferror(fd) ) {
                        milton_log("Continuing without perspective metadata.\n");
                    }
                    continue;
                }
                PerspectiveState state = {};
                if ( footer_magic == PERSPECTIVE_FOOTER_MAGIC ) {
                    PersistPerspectiveV1 saved = {};
                    READ(&saved, sizeof(saved), 1, fd);
                    state.enabled = saved.enabled;
                    state.snap = saved.snap;
                    state.mode = saved.mode;
                    state.initialized = saved.initialized;
                    state.points[0] = state.points[1] = saved.point;
                    state.initialized_mode = saved.mode;
                } else if ( footer_magic == PERSPECTIVE_V12_FOOTER_MAGIC ) {
                    PersistPerspectiveV12 saved = {};
                    READ(&saved, sizeof(saved), 1, fd);
                    state = restore_perspective({
                        saved.enabled, saved.snap, saved.mode, saved.initialized,
                        {saved.points[0], saved.points[1], saved.points[2]},
                        saved.initialized_mode, saved.axis_horizon_lock,
                        saved.snap_all_tools, saved.snap_vertical,
                        saved.horizontal_scalar, saved.vertical_scalar,
                        saved.five_point_radius,
                    });
                } else {
                    if ( footer_magic == PERSPECTIVE_V2_FOOTER_MAGIC ) {
                        PersistPerspectiveV2 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                    } else if ( footer_magic == PERSPECTIVE_V3_FOOTER_MAGIC ) {
                        PersistPerspectiveV3 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                    } else if ( footer_magic == PERSPECTIVE_V4_FOOTER_MAGIC ) {
                        PersistPerspectiveV4 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                    } else if ( footer_magic == PERSPECTIVE_V5_FOOTER_MAGIC ) {
                        PersistPerspectiveV5 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                        state.snap_vertical = saved.snap_vertical;
                    } else if ( footer_magic == PERSPECTIVE_V6_FOOTER_MAGIC ) {
                        PersistPerspectiveV6 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                        state.snap_vertical = saved.snap_vertical;
                    } else if ( footer_magic == PERSPECTIVE_V7_FOOTER_MAGIC ) {
                        PersistPerspectiveV7 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                        state.snap_vertical = saved.snap_vertical;
                    } else if ( footer_magic == PERSPECTIVE_V8_FOOTER_MAGIC
                                || footer_magic == PERSPECTIVE_V9_FOOTER_MAGIC
                                || footer_magic == PERSPECTIVE_V10_FOOTER_MAGIC ) {
                        PersistPerspectiveV9 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        memcpy(state.points, saved.points, sizeof(saved.points));
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                        state.snap_vertical = saved.snap_vertical;
                        if ( footer_magic == PERSPECTIVE_V10_FOOTER_MAGIC ) {
                            float old_depth = 0.75f;
                            READ(&old_depth, sizeof(old_depth), 1, fd);
                        }
                    } else if ( footer_magic == PERSPECTIVE_V11_FOOTER_MAGIC ) {
                        PersistPerspectiveV11 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        memcpy(state.points, saved.points, sizeof(saved.points));
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                        state.snap_vertical = saved.snap_vertical;
                        state.five_point_radius = saved.fisheye_radius_point;
                    } else {
                        READ(&state, sizeof(state), 1, fd);
                    }
                }
                if ( (state.enabled != 0 && state.enabled != 1)
                     || (state.snap != 0 && state.snap != 1)
                     || state.mode < PerspectiveMode_1_POINT
                     || state.mode >= PerspectiveMode_COUNT
                     || (state.initialized != 0 && state.initialized != 1)
                     || (state.axis_horizon_lock != 0 && state.axis_horizon_lock != 1)
                     || (state.snap_all_tools != 0 && state.snap_all_tools != 1)
                     || (state.snap_vertical != 0 && state.snap_vertical != 1)
                     || !(state.horizontal_scalar >= -1.0f && state.horizontal_scalar <= 1.0f)
                     || !(state.vertical_scalar >= -1.0f && state.vertical_scalar <= 1.0f)
                     || (state.initialized_mode < PerspectiveMode_1_POINT
                         || state.initialized_mode >= PerspectiveMode_COUNT) ) {
                    milton_log("Invalid perspective footer.\n");
                    ok = false;
                    goto END;
                }
                if ( footer_magic < PERSPECTIVE_V12_FOOTER_MAGIC ) {
                    state.horizontal_scalar = state.vertical_scalar = 0.0f;
                    const i64 radius = max((i64)milton->view->scale,
                                            (i64)milton->view->screen_size.w
                                            * milton->view->scale / 4);
                    if ( footer_magic < PERSPECTIVE_V11_FOOTER_MAGIC ) {
                        canvas_add_integral_offset(state.points[0].x, radius,
                                                   &state.five_point_radius.x);
                        state.five_point_radius.y = state.points[0].y;
                    }
                }
                if ( footer_magic < PERSPECTIVE_V8_FOOTER_MAGIC
                     && state.mode == PerspectiveMode_3_POINT ) {
                    state.initialized = false;
                }
                canvas->perspective = state;
                if ( footer_magic >= PERSPECTIVE_V9_FOOTER_MAGIC ) {
                    i32 guide_count = 0;
                    if ( footer_magic == PERSPECTIVE_V9_FOOTER_MAGIC ) {
                        PersistPerspectiveV9 saved_modes[PerspectiveMode_COUNT] = {};
                        READ(saved_modes, sizeof(PersistPerspectiveV9),
                             PerspectiveMode_COUNT, fd);
                        for ( i32 i = 0; i < PerspectiveMode_COUNT; ++i ) {
                            PerspectiveState& target = canvas->perspective_mode_states[i];
                            target = {};
                            target.enabled = saved_modes[i].enabled;
                            target.snap = saved_modes[i].snap;
                            target.mode = saved_modes[i].mode;
                            target.initialized = saved_modes[i].initialized;
                            memcpy(target.points, saved_modes[i].points,
                                   sizeof(saved_modes[i].points));
                            target.initialized_mode = saved_modes[i].initialized_mode;
                            target.axis_horizon_lock = saved_modes[i].axis_horizon_lock;
                            target.snap_all_tools = saved_modes[i].snap_all_tools;
                            target.snap_vertical = saved_modes[i].snap_vertical;
                            target.horizontal_scalar = target.vertical_scalar = 0.0f;
                            perspective_state_migrate_radius(milton, &target);
                        }
                    } else if ( footer_magic == PERSPECTIVE_V10_FOOTER_MAGIC ) {
                        PersistPerspectiveV10 saved_modes[PerspectiveMode_COUNT] = {};
                        READ(saved_modes, sizeof(PersistPerspectiveV10),
                             PerspectiveMode_COUNT, fd);
                        for ( i32 i = 0; i < PerspectiveMode_COUNT; ++i ) {
                            PerspectiveState& target = canvas->perspective_mode_states[i];
                            target = {};
                            target.enabled = saved_modes[i].enabled;
                            target.snap = saved_modes[i].snap;
                            target.mode = saved_modes[i].mode;
                            target.initialized = saved_modes[i].initialized;
                            memcpy(target.points, saved_modes[i].points, sizeof(target.points));
                            target.initialized_mode = saved_modes[i].initialized_mode;
                            target.axis_horizon_lock = saved_modes[i].axis_horizon_lock;
                            target.snap_all_tools = saved_modes[i].snap_all_tools;
                            target.snap_vertical = saved_modes[i].snap_vertical;
                            target.horizontal_scalar = target.vertical_scalar = 0.0f;
                            perspective_state_migrate_radius(milton, &target);
                        }
                    } else if ( footer_magic == PERSPECTIVE_V11_FOOTER_MAGIC ) {
                        PersistPerspectiveV11 saved_modes[PerspectiveMode_COUNT] = {};
                        READ(saved_modes, sizeof(PersistPerspectiveV11),
                             PerspectiveMode_COUNT, fd);
                        for ( i32 i = 0; i < PerspectiveMode_COUNT; ++i ) {
                            PerspectiveState& target = canvas->perspective_mode_states[i];
                            target = {};
                            target.enabled = saved_modes[i].enabled;
                            target.snap = saved_modes[i].snap;
                            target.mode = saved_modes[i].mode;
                            target.initialized = saved_modes[i].initialized;
                            memcpy(target.points, saved_modes[i].points, sizeof(target.points));
                            target.initialized_mode = saved_modes[i].initialized_mode;
                            target.axis_horizon_lock = saved_modes[i].axis_horizon_lock;
                            target.snap_all_tools = saved_modes[i].snap_all_tools;
                            target.snap_vertical = saved_modes[i].snap_vertical;
                            target.horizontal_scalar = target.vertical_scalar = 0.0f;
                            target.five_point_radius = saved_modes[i].fisheye_radius_point;
                        }
                    } else {
                        PersistPerspectiveV12 saved_modes[PerspectiveMode_COUNT] = {};
                        READ(saved_modes, sizeof(PersistPerspectiveV12),
                             PerspectiveMode_COUNT, fd);
                        for ( i32 i = 0; i < PerspectiveMode_COUNT; ++i ) {
                            canvas->perspective_mode_states[i] = restore_perspective({
                                saved_modes[i].enabled,
                                saved_modes[i].snap,
                                saved_modes[i].mode,
                                saved_modes[i].initialized,
                                {saved_modes[i].points[0], saved_modes[i].points[1],
                                 saved_modes[i].points[2]},
                                saved_modes[i].initialized_mode,
                                saved_modes[i].axis_horizon_lock,
                                saved_modes[i].snap_all_tools,
                                saved_modes[i].snap_vertical,
                                saved_modes[i].horizontal_scalar,
                                saved_modes[i].vertical_scalar,
                                saved_modes[i].five_point_radius,
                            });
                        }
                    }
                    READ(&guide_count, sizeof(guide_count), 1, fd);
                    if ( guide_count < 0 || guide_count > MAX_PERSPECTIVE_GUIDES ) {
                        milton_log("Invalid saved perspective guide footer.\n");
                        ok = false;
                        goto END;
                    }
                    reserve(&canvas->perspective_guides, guide_count);
                    canvas->perspective_guides.count = guide_count;
                    if ( footer_magic == PERSPECTIVE_V9_FOOTER_MAGIC ) {
                        PersistPerspectiveGuideV9 saved_guides[MAX_PERSPECTIVE_GUIDES] = {};
                        READ(saved_guides, sizeof(PersistPerspectiveGuideV9),
                             (size_t)guide_count, fd);
                        for ( i32 i = 0; i < guide_count; ++i ) {
                            PerspectiveGuide& guide = canvas->perspective_guides[i];
                            memcpy(guide.name, saved_guides[i].name,
                                   PERSPECTIVE_GUIDE_NAME_LEN);
                            guide.state = {};
                            guide.state.enabled = saved_guides[i].state.enabled;
                            guide.state.snap = saved_guides[i].state.snap;
                            guide.state.mode = saved_guides[i].state.mode;
                            guide.state.initialized = saved_guides[i].state.initialized;
                            memcpy(guide.state.points, saved_guides[i].state.points,
                                   sizeof(saved_guides[i].state.points));
                            guide.state.initialized_mode = saved_guides[i].state.initialized_mode;
                            guide.state.axis_horizon_lock = saved_guides[i].state.axis_horizon_lock;
                            guide.state.snap_all_tools = saved_guides[i].state.snap_all_tools;
                            guide.state.snap_vertical = saved_guides[i].state.snap_vertical;
                            guide.state.horizontal_scalar = guide.state.vertical_scalar = 0.0f;
                            perspective_state_migrate_radius(milton, &guide.state);
                        }
                    } else if ( footer_magic == PERSPECTIVE_V10_FOOTER_MAGIC ) {
                        PersistPerspectiveGuideV10* saved_guides =
                            (PersistPerspectiveGuideV10*)mlt_calloc(
                                (size_t)guide_count, sizeof(PersistPerspectiveGuideV10), "Persist");
                        READ(saved_guides, sizeof(PersistPerspectiveGuideV10),
                             (size_t)guide_count, fd);
                        for ( i32 i = 0; i < guide_count; ++i ) {
                            PerspectiveGuide& guide = canvas->perspective_guides[i];
                            memcpy(guide.name, saved_guides[i].name,
                                   PERSPECTIVE_GUIDE_NAME_LEN);
                            guide.state = {};
                            guide.state.enabled = saved_guides[i].state.enabled;
                            guide.state.snap = saved_guides[i].state.snap;
                            guide.state.mode = saved_guides[i].state.mode;
                            guide.state.initialized = saved_guides[i].state.initialized;
                            memcpy(guide.state.points, saved_guides[i].state.points,
                                   sizeof(guide.state.points));
                            guide.state.initialized_mode = saved_guides[i].state.initialized_mode;
                            guide.state.axis_horizon_lock = saved_guides[i].state.axis_horizon_lock;
                            guide.state.snap_all_tools = saved_guides[i].state.snap_all_tools;
                            guide.state.snap_vertical = saved_guides[i].state.snap_vertical;
                            guide.state.horizontal_scalar = guide.state.vertical_scalar = 0.0f;
                            perspective_state_migrate_radius(milton, &guide.state);
                        }
                        mlt_free(saved_guides, "Persist");
                    } else if ( footer_magic == PERSPECTIVE_V11_FOOTER_MAGIC ) {
                        PersistPerspectiveGuideV11* saved_guides =
                            (PersistPerspectiveGuideV11*)mlt_calloc(
                                (size_t)guide_count, sizeof(PersistPerspectiveGuideV11), "Persist");
                        READ(saved_guides, sizeof(PersistPerspectiveGuideV11),
                             (size_t)guide_count, fd);
                        for ( i32 i = 0; i < guide_count; ++i ) {
                            PerspectiveGuide& guide = canvas->perspective_guides[i];
                            memcpy(guide.name, saved_guides[i].name,
                                   PERSPECTIVE_GUIDE_NAME_LEN);
                            guide.state = {};
                            guide.state.enabled = saved_guides[i].state.enabled;
                            guide.state.snap = saved_guides[i].state.snap;
                            guide.state.mode = saved_guides[i].state.mode;
                            guide.state.initialized = saved_guides[i].state.initialized;
                            memcpy(guide.state.points, saved_guides[i].state.points,
                                   sizeof(guide.state.points));
                            guide.state.initialized_mode = saved_guides[i].state.initialized_mode;
                            guide.state.axis_horizon_lock = saved_guides[i].state.axis_horizon_lock;
                            guide.state.snap_all_tools = saved_guides[i].state.snap_all_tools;
                            guide.state.snap_vertical = saved_guides[i].state.snap_vertical;
                            guide.state.horizontal_scalar = guide.state.vertical_scalar = 0.0f;
                            guide.state.five_point_radius =
                                saved_guides[i].state.fisheye_radius_point;
                        }
                        mlt_free(saved_guides, "Persist");
                    } else {
                        PersistPerspectiveGuideV12* saved_guides =
                            (PersistPerspectiveGuideV12*)mlt_calloc(
                                (size_t)guide_count, sizeof(PersistPerspectiveGuideV12), "Persist");
                        READ(saved_guides, sizeof(PersistPerspectiveGuideV12),
                             (size_t)guide_count, fd);
                        for ( i32 i = 0; i < guide_count; ++i ) {
                            PerspectiveGuide& guide = canvas->perspective_guides[i];
                            memcpy(guide.name, saved_guides[i].name,
                                   PERSPECTIVE_GUIDE_NAME_LEN);
                            guide.state = restore_perspective({
                                saved_guides[i].state.enabled,
                                saved_guides[i].state.snap,
                                saved_guides[i].state.mode,
                                saved_guides[i].state.initialized,
                                {saved_guides[i].state.points[0],
                                 saved_guides[i].state.points[1],
                                 saved_guides[i].state.points[2]},
                                saved_guides[i].state.initialized_mode,
                                saved_guides[i].state.axis_horizon_lock,
                                saved_guides[i].state.snap_all_tools,
                                saved_guides[i].state.snap_vertical,
                                saved_guides[i].state.horizontal_scalar,
                                saved_guides[i].state.vertical_scalar,
                                saved_guides[i].state.five_point_radius,
                            });
                        }
                        mlt_free(saved_guides, "Persist");
                    }
                    for ( i32 i = 0; i < guide_count; ++i ) {
                        PerspectiveGuide* guide = &canvas->perspective_guides[i];
                        guide->name[PERSPECTIVE_GUIDE_NAME_LEN - 1] = 0;
                        if ( guide->state.mode < 0 || guide->state.mode >= PerspectiveMode_COUNT
                             || !(guide->state.horizontal_scalar >= -1.0f
                                  && guide->state.horizontal_scalar <= 1.0f)
                             || !(guide->state.vertical_scalar >= -1.0f
                                  && guide->state.vertical_scalar <= 1.0f) ) {
                            milton_log("Invalid saved perspective guide configuration.\n");
                            ok = false;
                            goto END;
                        }
                    }
                }
                canvas->perspective_mode_states[canvas->perspective.mode] = canvas->perspective;
              } else if ( footer_magic == PREVIEW_FOOTER_MAGIC ) {
                // Last, optional cache. A partial preview cannot invalidate the painting.
                read_preview_footer(&milton->save_frame, fd);
                break;
              } else {
                milton_log("Ignoring unknown file footer 0x%08x.\n", footer_magic);
                break;
              }
            }
            if ( ferror(fd) || (milton_binary_version >= MLT_VERSION_BITMAP_TIPS && !read_bitmap_tips)
                 || (milton_binary_version >= MLT_VERSION_SPECKLE_MAPS && !read_speckle_maps) ) {
                ok = false;
            }
            for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) {
                for ( i64 i = 0; i < layer->strokes.count; ++i ) {
                    Stroke* stroke = get(&layer->strokes, i);
                    if ( stroke->brush.shape == BrushShape_BRISTLE && !stroke->bristles ) {
                        milton_log("Bristle stroke has no embedded speckle map.\n");
                        ok = false;
                    }
                }
            }
        }

END:
        err = fclose(fd);
        if ( err != 0 ) { ok = false; }
        if ( ok && milton->persist->coordinate_resolution == MLT_RESOLUTION_DEEP
             && (milton->view->scale < MINIMUM_SCALE || milton->view->scale > INT32_MAX) ) {
            milton_log("Invalid deep-resolution view scale %lld.\n", (long long)milton->view->scale);
            ok = false;
        }
        // Finished loading
        if ( !ok ) {
            if ( !handled ) {
                platform_dialog(loc(TXT_dialog_tried_to_load_a_corrupt_milton_file_or), loc(TXT_error));
            }
            milton_reset_canvas_and_set_default(milton);
        } else {
            if (!retired.empty()) {
                platform_dialog(loc(TXT_retired_strokes),loc(TXT_dialog_problem));
                drop_retired_strokes(canvas,retired);
                free(milton->save_frame.pixels);
                milton->save_frame = {};
            }
            canvas->loaded_drawing = true;
            milton->canvas->background_color_set = true;
            i32 id = milton->view->working_layer_id;
            {  // Use working_layer_id to make working_layer point to the correct thing
                Layer* layer = milton->canvas->root_layer;
                while ( layer ) {
                    if ( layer->id == id ) {
                        milton->canvas->working_layer = layer;
                        break;
                    }
                    layer = layer->next;
                }
            }
            if (canvas->infinite)
                for (auto* l=canvas->root_layer; l; l=l->next) list_refresh_bounds(l);
            milton->canvas->layer_guid = layer_guid;
            // Replaying a legacy file must not silently replace it with
            // a program that the originating build cannot read.
            if (milton_binary_version < MLT_VERSION_MERGE_PROGRAM) {
                for (Layer* l=canvas->root_layer; l; l=l->next)
                    if (l->groups) milton->flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
            }

            if ( upgrade_resolution && milton->persist->coordinate_resolution == MLT_RESOLUTION_LEGACY ) {
                upgrade_loaded_legacy_resolution(milton, confirm_upgrade);
            }

            animation_restore_artwork(canvas);
            SaveFrame& frame = milton->save_frame;
            if ( frame.pixels && file_size.w > 0 && file_size.h > 0 ) {
                frame.view = *milton->view;
                gpu_begin_open_preview(milton->renderer, frame.view, file_size, frame.size, frame.pixels);
                frame.view.screen_size = file_size;
            }
            milton->render_settings.have_previous_view = false;
            milton->render_settings.navigation_preview = false;
            // Update GPU
            milton->flags |= MiltonStateFlags_JUST_SAVED;
        }
    } else {
        milton_log("milton_load: Could not open file!\n");
        milton_reset_canvas_and_set_default(milton);
    }
#undef READ
}

static bool
