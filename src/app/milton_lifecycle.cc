// Portions from upstream src/milton.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

void
reset_working_stroke(Milton* milton)
{
    milton->working_stroke.group_id = 0;
    milton->working_stroke.num_points = 0;
    milton->working_stroke.angles = NULL;
    milton->working_stroke.bristles = nullptr;
    milton->working_stroke.mask = NULL;
    if ( milton->gui ) {
        milton->gui->perspective_snap_pending = false;
        milton->gui->perspective_snap_active = false;
        milton->gui->perspective_snap_vertical = false;
    }
    gpu_reset_stroke(milton->renderer, milton->working_stroke.render_handle);
    milton->working_stroke.bounding_rect = rect_without_size();
}


void
milton_init(Milton* milton, i32 width, i32 height, f32 ui_scale, PATH_CHAR* file_to_open, MiltonInitFlags init_flags)
{
    b32 init_graphics = !(init_flags & MiltonInit_FOR_TEST);
    b32 read_from_disk = !(init_flags & MiltonInit_FOR_TEST);

    init_localization();

    milton->canvas = arena_bootstrap(CanvasState, arena, 1024*1024);
    milton->working_stroke.points    = arena_alloc_array(&milton->root_arena, STROKE_MAX_POINTS, v2l);
    milton->working_stroke.pressures = arena_alloc_array(&milton->root_arena, STROKE_MAX_POINTS, f32);
    milton->working_angles = arena_alloc_array(&milton->root_arena, STROKE_MAX_POINTS, f32);
#if STROKE_DEBUG_VIZ
    milton->working_stroke.debug_flags = arena_alloc_array(&milton->root_arena, STROKE_MAX_POINTS, int);
#endif

    reset_working_stroke(milton);

    milton->current_mode = MiltonMode::PEN;

    milton->renderer = gpu_allocate_render_backend(&milton->root_arena);

    milton->smooth_filter = arena_alloc_elem(&milton->root_arena, SmoothFilter);

    if (init_graphics) { milton->gl = arena_alloc_elem(&milton->root_arena, MiltonGLState); }
    milton->gui = arena_alloc_elem(&milton->root_arena, MiltonGui);
    milton->settings = arena_alloc_elem(&milton->root_arena, MiltonSettings);
    milton->eyedropper = arena_alloc_elem(&milton->root_arena, Eyedropper);
    milton->persist = arena_alloc_elem(&milton->root_arena, MiltonPersist);
    milton->drag_brush = arena_alloc_elem(&milton->root_arena, MiltonDragBrush);
    milton->drag_zoom = arena_alloc_elem(&milton->root_arena, MiltonDragZoom);
    milton->transform = arena_alloc_elem(&milton->root_arena, TransformMode);
    milton->selection = selection_create(&milton->root_arena);
    milton->flight_path = arena_alloc_elem(&milton->root_arena, FlightPath);
    milton->flight_video = arena_alloc_elem(&milton->root_arena, FlightVideoExport);
    milton->flight_path->duration = 10.0;
    milton->flight_path->pixels_per_second = 40.0f;
    milton_flight_path_clear_selection(milton);
    milton->flight_path->snap_to_keyframes = false;

    milton->persist->mlt_binary_version = MLT_VERSION_WIDE_BRUSH;
    milton->persist->coordinate_resolution = MLT_RESOLUTION_DEEP;
    milton->persist->target_MB_per_sec = 0.2f;

    gui_init(&milton->root_arena, milton->gui, ui_scale);
    settings_init(milton->settings, init_graphics ? platform_dedicated_vram_bytes() : 0);

    milton->peek_out = arena_alloc_elem(&milton->root_arena, PeekOut);

    b32 loaded_settings = false;
    if (read_from_disk) {
        loaded_settings = milton_settings_load(milton->settings);
        milton->brush_library = &user_brush_library();
    }

    if (!loaded_settings) {
        set_default_bindings(&milton->settings->bindings);
        if (read_from_disk) { milton_settings_save(milton->settings); }
    }
    if ( milton->settings->ffmpeg_path[0] ) {
        milton->flight_video->ffmpeg_verified = platform_ffmpeg_verify(
            milton->settings->ffmpeg_path, milton->flight_video->ffmpeg_version,
            sizeof(milton->flight_video->ffmpeg_version));
        if ( milton->flight_video->ffmpeg_verified ) {
            milton->flight_video->resolution = FlightVideoResolution_1080P;
            milton->flight_video->fps_index = 1;
            milton->flight_video->quality_index = 1;
        }
    }
    if (!milton->settings->shift_drag_unbound_migrated) {
        Binding* bs = &milton->settings->bindings.bindings[Action_DRAG_BRUSH_SIZE];
        Binding* br = &milton->settings->bindings.bindings[ActionRelease_DRAG_BRUSH_SIZE];
        const ModifierFlags unreachable = (ModifierFlags)(Modifier_CTRL | Modifier_ALT | Modifier_SHIFT | Modifier_WIN);
        if ( bs->modifiers == Modifier_SHIFT ) { bs->modifiers = unreachable; }
        if ( br->modifiers == Modifier_SHIFT ) { br->modifiers = unreachable; }
        milton->settings->shift_drag_unbound_migrated = 1;
    }
    if (!milton->settings->unbound_prims_migrated) {
        Binding* rect = &milton->settings->bindings.bindings[Action_MODE_PRIMITIVE_RECTANGLE];
        Binding* grid = &milton->settings->bindings.bindings[Action_MODE_PRIMITIVE_GRID];
        if ( rect->bound_key == 'r' && rect->modifiers == Modifier_NONE ) { rect->bound_key = Binding::UNBOUND; }
        if ( grid->bound_key == 'g' && grid->modifiers == Modifier_NONE ) { grid->bound_key = Binding::UNBOUND; }
        milton->settings->unbound_prims_migrated = 1;
    }

    milton->view = arena_alloc_elem(&milton->root_arena, CanvasView);

    init_view(milton->view, milton_default_background_color(milton->settings), width, height, milton_initial_scale(milton));
    gui_anchor_picker_top_right(milton->gui, width);
    if ( init_graphics ) {
        if (!gpu_init(milton->renderer, milton->view, &milton->gui->picker,
                      milton->settings->high_precision_canvas != 0))
            milton_die_gracefully(loc(TXT_fatal_shader));
    }

    if (init_graphics) { gpu_update_background(milton->renderer, milton->view->background_color); }

    { // Get/Set Milton Canvas (.mlt) file
        if ( file_to_open == NULL ) {
            PATH_CHAR* last_fname = milton_get_last_canvas_fname();

            if ( last_fname != NULL ) {
                milton_set_canvas_file(milton, last_fname);
            } else {
                milton_set_default_canvas_file(milton);
            }
        }
        else {
            milton_set_canvas_file(milton, file_to_open);
        }
    }

    // Set default brush.
    {
        milton->liquefy_radius = 40;
        milton->liquefy_strength = 75;
        for ( int i = 0; i < BrushEnum_COUNT; ++i ) {

            milton->brushes[i].alpha = 1.0f;
            milton->brushes[i] = default_brush();
            milton->brushes[i].alpha = 1.0f;
            milton->brushes[i].hardness = k_max_hardness;

            switch ( i ) {
            case BrushEnum_PEN: {
                milton->brush_sizes[i] = 30;
            } break;
            case BrushEnum_ERASER: {
                milton->brush_sizes[i] = 40;
            } break;
            case BrushEnum_BLUR: {
                milton->brush_sizes[i] = 40;
                milton->brushes[i].alpha = 0.5f;
                milton->brushes[i].pressure_size = 0;
                milton->brushes[i].hardness = 8.0f;
            } break;
            case BrushEnum_PRIMITIVE: {
                milton->brush_sizes[i] = 10;
            } break;
            case BrushEnum_NOBRUSH: { {
                milton->brush_sizes[i] = 1;
            } } break;
            default: {
                INVALID_CODE_PATH;
            } break;
            }
            mlt_assert(milton->brush_sizes[i] > 0 && milton->brush_sizes[i] <= MILTON_MAX_BRUSH_SIZE);
        }
    }

    // Set default grid sizes
    {
      milton->grid_rows = 4;
      milton->grid_columns = 4;
    }

    milton->persist->last_save_time = {};
    // Note: This will fill out uninitialized data like default layers.
    if (read_from_disk) { milton_load(milton); }

    milton_validate(milton);

    // Enable brush smoothing by default
    if ( !milton_brush_smoothing_enabled(milton) ) {
        milton_toggle_brush_smoothing(milton);
    }

    // Default mode GUI visibility
    milton->mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = true;

#if MILTON_ENABLE_PROFILING
    milton->viz_window_visible = false;  // hidden by default
#endif

    milton->flags |= MiltonStateFlags_RUNNING;

#if MILTON_ENABLE_PROFILING
    profiler_init();
#endif

#if MILTON_SAVE_ASYNC
    milton->save_mutex = SDL_CreateMutex();
    milton->save_cond = SDL_CreateCondition();
    milton->save_thread = SDL_CreateThread(milton_save_thread, "Save thread", (void*)milton);
#endif
}

void
upload_gui(Milton* milton)
{
    if (milton->gl)
    {
        gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
        gpu_resize(milton->renderer, milton->view);
        gpu_update_picker(milton->renderer, &milton->gui->picker);
    }
}

void
milton_resize_and_pan(Milton* milton, v2l pan_delta, v2i new_screen_size)
{
    if ( milton->max_width <= new_screen_size.w ) {
        milton->max_width = new_screen_size.w + 256;
    }
    if ( milton->max_height <= new_screen_size.h ) {
        milton->max_height = new_screen_size.h + 256;
    }

    if ( new_screen_size.w < milton->max_width && new_screen_size.h < milton->max_height ) {
        bool resized = milton->view->screen_size != new_screen_size;
        milton->view->screen_size = new_screen_size;
        gui_anchor_picker_top_right(milton->gui, new_screen_size.w);

        f32 x = milton->view->flipped ? -(f32)pan_delta.x : (f32)pan_delta.x;
        f32 y = pan_delta.y;

        double dx,dy;
        if (vulkan_presenter.renderer && milton->view->angle!=0) {
            // Preserve whole screen pixels for the Vulkan pan cache. Round
            // only after converting the rotated drag to canvas units.
            double c=cos(double(milton->view->angle)), s=sin(double(milton->view->angle));
            dx=-std::round((x*c-y*s)*milton->view->scale);
            dy=-std::round((y*c+x*s)*milton->view->scale);
        } else {
            f32 c=cosf(milton->view->angle), s=sinf(milton->view->angle);
            dx=-trunc(double(x*c-y*s))*milton->view->scale;
            dy=-trunc(double(y*c+x*s))*milton->view->scale;
        }
        v2l pan_center;
        const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
        if ( milton->view->scale > 0 && milton->view->scale <= INT32_MAX
             && fabs(dx) <= limit && fabs(dy) <= limit
             && canvas_add_integral_offset(milton->view->pan_center.x, dx, &pan_center.x)
             && canvas_add_integral_offset(milton->view->pan_center.y, dy, &pan_center.y) ) {
            milton->view->pan_center = pan_center;
            if (canvas_infinite_enabled(milton) && (fabs(double(pan_center.x))>0x1p35 ||
                fabs(double(pan_center.y))>0x1p35) && !milton->working_stroke.num_points &&
                selection_frame_ready(milton) && (pan_delta.x || pan_delta.y) && canvas_begin_frames(milton)) {
                auto& world = *milton->canvas->infinite;
                auto origin = world.frames[world.current];
                origin.origin = origin.at({pan_center.x,pan_center.y});
                if (canvas_enter_frame(milton,world.intern(origin))) milton->view->pan_center = {};
            }
        } else {
            milton_warn_navigation_limit(milton);
        }

        if ( resized ) { upload_gui(milton); }
        else if ( milton->gl ) { gpu_update_canvas(milton->renderer, milton->canvas, milton->view); }
    } else {
        milton_die_gracefully(loc(TXT_fatal_display_size));
    }
}

void
milton_reset_canvas(Milton* milton)
{
    milton_flush_save(milton);
    free(milton->save_frame.pixels);
    milton->save_frame = {};
    gpu_cancel_open_preview(milton->renderer);
    if ( milton->flight_video ) { milton_flight_video_cancel(milton); }
    delete milton->save_animation;
    milton->save_animation = nullptr;
    gpu_clear_onions(milton->renderer);
    delete milton->canvas->animation;
    CanvasState* canvas = milton->canvas;

    gpu_free_strokes(milton->renderer, milton->canvas);
    milton->persist->mlt_binary_version = MLT_VERSION_WIDE_BRUSH;
    milton->persist->coordinate_resolution = MLT_RESOLUTION_DEEP;
    milton->persist->last_save_time = {};
    for ( int i = 0; i < BrushEnum_COUNT; ++i ) { milton->brush_ref_size[i] = 0; }

    selection_reset(milton);

    // Clear history
    delete canvas->infinite;
    release(&canvas->history);
    release(&canvas->redo_stack);
    release(&canvas->background_changes);
    release(&canvas->bookmarks);
    release(&canvas->flight_path);
    release(&canvas->perspective_guides);
    for ( i64 i = 0; i < canvas->masks.count; ++i ) { stroke_mask_free(canvas->masks.data[i]); }
    release(&canvas->masks);
    release(&canvas->speckle_maps);
    milton->working_stroke.bristles = nullptr;
    release(&canvas->stroke_graveyard);

    size_t size = canvas->arena.min_block_size;
    arena_free(&canvas->arena);  // Note: This destroys the canvas
    milton->canvas = arena_bootstrap(CanvasState, arena, size);
    milton->canvas->perspective.horizontal_scalar = 0.0f;
    milton->canvas->perspective.vertical_scalar = 0.0f;
    *milton->flight_path = {};
    milton->flight_path->duration = 10.0;
    milton->flight_path->pixels_per_second = 40.0f;
    milton->flight_path->selected_keyframe = -1;
    milton->flight_path->snap_to_keyframes = false;

    mlt_assert(milton->canvas->history.count == 0);
    milton->gui->perspective_dragging = -1;
    milton->gui->perspective_dragging_fixture = false;
    milton->gui->perspective_snap_pending = false;
    milton->gui->perspective_snap_active = false;
    milton->gui->perspective_snap_vertical = false;
}

void
milton_reset_canvas_and_set_default(Milton* milton)
{
    milton_reset_canvas(milton);
    milton->flags &= ~MiltonStateFlags_AUTOSAVE_BLOCKED;

    // New Root
    milton_new_layer(milton);

    // New View
    init_view(milton->view,
        milton_default_background_color(milton->settings),
        milton->view->screen_size.x,
        milton->view->screen_size.y,
        milton_initial_scale(milton));
    gpu_update_background(milton->renderer, milton->view->background_color);

    // Reset color buttons
    for ( ColorButton* b = milton->gui->picker.color_buttons; b!=NULL; b=b->next ) {
        b->rgba = {};
    }

    // gui init
    {
        MiltonGui* gui = milton->gui;
        gui->picker.data.hsv = { 0.0f, 1.0f, 0.7f };
        gui->visible = true;

        picker_init(&gui->picker);

        gui->preview_pos      = v2i{-1, -1};
        gui->preview_pos_prev = v2i{-1, -1};

        exporter_init(&gui->exporter);
    }

    milton_update_brushes(milton);

    milton_set_default_canvas_file(milton);
    upload_gui(milton);
}

static void
push_mode(Milton* milton, MiltonMode mode)
{
    if (milton->n_mode_stack < MODE_STACK_MAX) {
        milton->mode_stack[ milton->n_mode_stack++ ] = mode;
    }
}

static MiltonMode
pop_mode(Milton* milton)
{
    MiltonMode result = MiltonMode::PEN;
    if (milton->n_mode_stack) {
        result = milton->mode_stack[ --milton->n_mode_stack ];
    }
    return result;
}

MiltonMode
milton_leave_mode(Milton* milton)
{
    if (milton->current_mode == MiltonMode::EYEDROPPER) {
        eyedropper_deinit(milton->eyedropper);
        if ( milton->platform && milton->platform->cursor_eyedropper
             && SDL_GetCursor() == milton->platform->cursor_eyedropper ) {
            SDL_SetCursor(milton->platform->cursor_pick);
        }
    }
    MiltonMode leaving = milton->current_mode;
    if ( leaving == MiltonMode::EXPORTING ) {
        exporter_init(&milton->gui->exporter);
    }
    milton->current_mode = pop_mode(milton);
    return leaving;
}

void
milton_enter_mode(Milton* milton, MiltonMode mode)
{
    if ( mode != milton->current_mode ) {
        if (mode == MiltonMode::EYEDROPPER) {
            eyedropper_init(milton);
        }
        push_mode(milton, milton->current_mode);
        milton->current_mode = mode;

        if (is_user_drawing(milton)) {
            milton->flags |= MiltonStateFlags_FINISH_CURRENT_STROKE;
        }
    }
}

void
milton_try_quit(Milton* milton)
{
    milton->flags &= ~MiltonStateFlags_RUNNING;
}

void
milton_save_postlude(Milton* milton)
{
    MiltonPersist* p = milton->persist;
    p->last_save_time = platform_get_walltime();
    p->last_save_stroke_count = layer::count_strokes(milton->canvas->root_layer);

    milton->flags &= ~MiltonStateFlags_LAST_SAVE_FAILED;
}

#if MILTON_SAVE_ASYNC
void
trigger_async_save(Milton* milton)
{
    SDL_LockMutex(milton->save_mutex);
    {
        milton_prepare_save(milton);
        milton->save_flag = SaveEnum_SAVE_REQUESTED;
    }
    SDL_UnlockMutex(milton->save_mutex);
}

void
milton_kill_save_thread(Milton* milton)
{
    SDL_LockMutex(milton->save_mutex);
    milton->save_flag = SaveEnum_KILL;
    SDL_UnlockMutex(milton->save_mutex);

    // Do a save tick.
    SDL_LockMutex(milton->save_mutex);
    SDL_SignalCondition(milton->save_cond);
    SDL_UnlockMutex(milton->save_mutex);

    SDL_WaitThread(milton->save_thread, NULL);
}

int
milton_save_thread(void* state_)
{
    Milton* milton = (Milton*)state_;
    MiltonPersist* p = milton->persist;

    b32 running = true;
    float time_to_wait_s = 0.0f;
    u64 wait_begin_us = perf_counter();

    while ( running ) {
        bool do_save = false;
        SDL_LockMutex(milton->save_mutex);

        if ( milton->save_flag != SaveEnum_KILL ) {
            SDL_WaitCondition(milton->save_cond, milton->save_mutex);
        }

        if ( milton->save_flag == SaveEnum_KILL ) {
            running = false;
        }
        else {
            float time_waited_s = perf_count_to_sec(perf_counter() - wait_begin_us);
            if (time_waited_s <= time_to_wait_s) {
                time_to_wait_s -= time_waited_s;
            }
            else {
                if ( milton->save_flag == SaveEnum_SAVE_REQUESTED ) {
                    do_save = true;
                    milton->save_flag = SaveEnum_WAITING;
                }
            }
            wait_begin_us = perf_counter();
        }

        // Keep the request, destination and temporary file together until
        // the atomic replacement finishes, including during Ctrl+S and quit.
        if ( do_save ) {
            // Wait. Either one frame, or the time to stay below bandwidth.
            u64 begin_us = perf_counter();
            u64 bytes_written = milton_write_canvas(milton);
            u64 duration_us = perf_counter() - begin_us;

            // Sleep, if necessary.
            float duration_s = duration_us / 1000000.0f;

            float MB_written = bytes_written / (1024.0f * 1024.0f);
            float MB_per_sec = MB_written / duration_s;

            if (MB_per_sec > p->target_MB_per_sec) {
                time_to_wait_s = MB_written / p->target_MB_per_sec - duration_s;
                wait_begin_us = perf_counter();
            }
        }
        SDL_UnlockMutex(milton->save_mutex);
    }
    return 0;
}
#endif

void
milton_new_layer(Milton* milton)
{
    CanvasState* canvas = milton->canvas;
    i32 id = canvas->layer_guid++;
    milton_log("Increased guid to %d\n", canvas->layer_guid);
    milton_new_layer_with_id(milton, id);
}

void
milton_new_layer_with_id(Milton* milton, i32 new_id)
{
    CanvasState* canvas = milton->canvas;
    Layer* layer = canvas->merged_free;
    if (layer) {
        canvas->merged_free = layer->next;
        layer->prev = layer->next = nullptr;
        layer->effects = nullptr;
    } else layer = arena_alloc_elem(&canvas->arena, Layer);
    {
        layer->id = new_id;
        layer->flags = LayerFlags_VISIBLE;
        layer->active_cel = layer->static_cel = 0;
        layer->strokes.arena = &canvas->arena;
        layer->alpha = 1.0f;
        strokelist_init_bucket(&layer->strokes.root);
    }
    snprintf(layer->name, MAX_LAYER_NAME_LEN, loc(TXT_layer_format), layer->id);

    if ( canvas->root_layer != NULL ) {
        Layer* top = layer::get_topmost(canvas->root_layer);
        top->next = layer;
        layer->prev = top;
        milton_set_working_layer(milton, top->next);
    } else {
        canvas->root_layer = layer;
        milton_set_working_layer(milton, layer);
    }
}

void
milton_set_working_layer(Milton* milton, Layer* layer)
{
    milton->canvas->working_layer = layer;
    milton->view->working_layer_id = layer->id;
}

void
milton_delete_working_layer(Milton* milton)
{
    Layer* layer = milton->canvas->working_layer;
    if ( layer->next || layer->prev ) {
        if (layer->next) layer->next->prev = layer->prev;
        if (layer->prev) layer->prev->next = layer->next;

        Layer* wl = NULL;
        if (layer->next) wl = layer->next;
        else wl = layer->prev;
        milton_set_working_layer(milton, wl);
    }
    if ( layer == milton->canvas->root_layer ) {
        milton->canvas->root_layer = milton->canvas->working_layer;
    }
}

b32
milton_brush_smoothing_enabled(Milton* milton)
{
    b32 enabled = (milton->flags & MiltonStateFlags_BRUSH_SMOOTHING);
    return enabled;
}

void
milton_toggle_brush_smoothing(Milton* milton)
{
    if ( milton_brush_smoothing_enabled(milton) ) {
        milton->flags &= ~MiltonStateFlags_BRUSH_SMOOTHING;
    } else {
        milton->flags |= MiltonStateFlags_BRUSH_SMOOTHING;
    }
}

static void
milton_validate(Milton* milton)
{
    // Make sure that the history reflects the strokes that exist
    i64 num_layers=0;
    for ( Layer* l = milton->canvas->root_layer; l != NULL; l = l->next ) {
        ++num_layers;
    }
    i32* layer_ids = (i32*)mlt_calloc((size_t)num_layers, sizeof(i32), "Validate");
    i64 i = 0;
    for ( Layer* l = milton->canvas->root_layer; l != NULL; l = l->next ) {
        layer_ids[i] = l->id;
        ++i;
    }

    i64 history_count = 0;
    bool has_background_history = false;
    for ( i64 hi = 0; hi < milton->canvas->history.count; ++hi ) {
        if ( milton->canvas->history.data[hi].type == HistoryElement_BACKGROUND_COLOR ) {
            has_background_history = true;
        }
        if ( milton->canvas->history.data[hi].type != HistoryElement_STROKE_ADD
             && milton->canvas->history.data[hi].type != HistoryElement_STROKE_ADD_JOINED ) { continue; }
        i32 id = milton->canvas->history.data[hi].layer_id;
        for ( i64 li = 0; li < num_layers; ++li ) {
            if ( id == layer_ids[li] ) {
                ++history_count;
            }
        }
    }

    i64 stroke_count = layer::count_strokes(milton->canvas->root_layer);
    // Operations such as Merge Down intentionally clear old stroke history.
    // Do not discard subsequent background edits or invent older undo steps.
    // Modern MLT files can deliberately contain just a suffix of adds
    // following a merge. Rebuilding would also discard joined undo steps.
    if ( history_count != stroke_count && !has_background_history
         && (history_count > stroke_count || milton->persist->mlt_binary_version < MLT_VERSION_WIDE_BRUSH) ) {
        milton_log("WARNING: Recreating history. File says History: %d(max %d) Actual strokes: %d\n",
                   history_count, milton->canvas->history.count,
                   stroke_count);
        reset(&milton->canvas->history);
        i32 id = 0;
        for ( Layer *l = milton->canvas->root_layer;
              l != NULL;
              l = l->next ) {
            for ( i64 si = 0; si < l->strokes.count; ++si ) {
                Stroke* s = get(&l->strokes, si);
                HistoryElement he = { HistoryElement_STROKE_ADD, s->layer_id };
                push(&milton->canvas->history, he);
            }
        }
    }

    mlt_free(layer_ids, "Validate");
}


// Copy points from in_stroke to out_stroke, but do interpolation to smooth it out.
static void
