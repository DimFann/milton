
static bool
test_navigation_drawing()
{
    const int size = 256;
    if ( !SDL_Init(SDL_INIT_VIDEO) ) {
        fprintf(stderr, "Navigation drawing test: SDL initialization failed: %s\n", SDL_GetError());
        return false;
    }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    SDL_Window* window = SDL_CreateWindow("Navigation drawing test", size, size,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Navigation drawing test: OpenGL initialization failed: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DestroyContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton.root_arena = arena_init(8 * 1024 * 1024);
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    PlatformState platform = {};
    platform.window = window;
    platform.width = platform.height = size;
    milton.platform = &platform;
    milton.flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
    milton.mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = false;
    RenderBackend* r = milton.renderer;
    bool passed = gpu_init(r, milton.view, &milton.gui->picker);
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Navigation drawing FAILED: %s\n", message); passed = false; }
    };
    {
        RenderSettings::WheelZoom path{};
        i64 scale=151097;
        for (int direction : {1,-1}) {
            i64 steps[8];
            for (int i=0;i<8;++i) {
                steps[i]=scale;
                scale=wheel_zoom_scale(path,scale,direction,1,INT32_MAX);
            }
            for (int i=7;i>=0;--i) {
                scale=wheel_zoom_scale(path,scale,-direction,1,INT32_MAX);
                check(scale==steps[i],"wheel reversal restores each exact cached scale");
            }
        }
        wheel_zoom_scale(path,scale,1,1,INT32_MAX);
        check(wheel_zoom_scale(path,2,-1,1,100)<10,"external zoom resets the wheel path");
    }
    if ( passed ) {
        gpu_resize(r, milton.view);
        gpu_update_canvas(r, milton.canvas, milton.view);
        gpu_update_brush_outline(r, -100, -100, -1);
        glViewport(0, 0, size, size);
        check(gpu_start_canvas_worker(r, window), "start canvas worker");
        auto frame = [&](v2l point, int flags, bool sample, int scale = 0,
                         MiltonMode mode = MiltonMode::MODE_COUNT) {
            MiltonInput input = {};
            input.mode_to_set = mode;
            input.flags = flags | MiltonInputFlags_IMGUI_GRABBED_INPUT;
            input.input_count = sample ? 1 : 0;
            input.scale = scale;
            input.points[0] = point;
            input.pressures[0] = NO_PRESSURE_INFO;
            if ( sample ) { platform.pointer = {(i32)point.x, (i32)point.y}; }
            milton_update_and_render(&milton, &input);
        };
        auto count = [&]() { return milton.canvas->working_layer->strokes.count; };
        frame({}, 0, false);
        frame({}, 0, false);
        {
            CanvasView saved_view = *milton.view;
            v2l centre = raster_to_canvas(milton.view, v2i_to_v2l(milton.view->screen_size / 2));
            milton.view->scale = saved_view.scale * 8;
            gpu_update_canvas(r, milton.canvas, milton.view);
            milton_reset_zoom(&milton);
            v2l after = raster_to_canvas(milton.view, v2i_to_v2l(milton.view->screen_size / 2));
            check(milton.view->scale == milton_initial_scale(&milton)
                  && fabs(milton_zoom_level(&milton, milton.view->scale) - 2.0) < 0.001,
                  "Reset Zoom must return to the default zoom level setting");
            check(fabs(canvas_coordinate_difference(after.x, centre.x)) <= 2.0 * saved_view.scale
                  && fabs(canvas_coordinate_difference(after.y, centre.y)) <= 2.0 * saved_view.scale,
                  "Reset Zoom must keep the canvas point at the screen centre");
            {
                Layer* layer = milton.canvas->working_layer;
                const i64 s = milton.view->scale;
                v2l c = raster_to_canvas(milton.view, v2i_to_v2l(milton.view->screen_size / 2));
                auto push_stroke = [&](v2l a, v2l b, u32 flags) {
                    Stroke st = {};
                    st.id = milton.canvas->stroke_id_count++;
                    st.layer_id = layer->id;
                    st.flags = flags;
                    st.num_points = 2;
                    st.points = arena_alloc_array(&milton.canvas->arena, 2, v2l);
                    st.pressures = arena_alloc_array(&milton.canvas->arena, 2, f32);
                    st.points[0] = a; st.points[1] = b;
                    st.pressures[0] = st.pressures[1] = 1.0f;
                    st.brush = default_brush();
                    st.brush.radius = 4 * s;
                    st.bounding_rect = bounding_box_for_stroke(&st);
                    layer::layer_push_stroke(layer, st);
                };
                push_stroke({c.x + 10 * s, c.y - 5 * s}, {c.x + 10 * s, c.y + 5 * s}, StrokeFlag_ERASER);
                push_stroke({c.x + 1000 * s, c.y}, {c.x + 1200 * s, c.y}, 0);
                push_stroke({c.x + 100 * s, c.y - 50 * s}, {c.x + 100 * s, c.y + 50 * s}, 0);
                i64 scale_before = milton.view->scale;
                check(milton_center_on_nearest_stroke(&milton)
                      && milton.view->pan_center == v2l{c.x + 100 * s, c.y}
                      && milton.view->zoom_center == milton.view->screen_size / 2
                      && milton.view->scale == scale_before,
                      "Nearest must centre on the closest visible paint stroke and keep the zoom");
                Stroke* highlighted = gui_nearest_highlight_stroke(&milton);
                check(milton.gui->nearest_highlight_start_ms != 0 && highlighted
                      && highlighted->points[0] == v2l{c.x + 100 * s, c.y - 50 * s},
                      "Nearest must highlight the stroke it centred on");
                layer->flags &= ~LayerFlags_VISIBLE;
                v2l unused;
                check(!milton_find_nearest_stroke_point(&milton, c, &unused),
                      "Nearest must ignore strokes in hidden layers");
                layer->flags |= LayerFlags_VISIBLE;
                milton.view->angle = 1.0f;
                milton.view->flipped = 1;
                milton.view->scale = s * 4;
                milton_go_home(&milton);
                check(milton.view->pan_center == v2l{} && milton.view->angle == 0.0f && !milton.view->flipped
                      && milton.view->scale == milton_initial_scale(&milton)
                      && milton.view->zoom_center == milton.view->screen_size / 2,
                      "Home must return to the origin at the default zoom without rotation");
                gpu_free_strokes(r, milton.canvas);
                reset(&layer->strokes);
                gui_nearest_highlight(&milton, NULL);
                check(milton.gui->nearest_highlight_start_ms == 0,
                      "the Nearest highlight must end when its stroke is gone");

                reset(&milton.canvas->bookmarks);
                milton.view->pan_center = {c.x + 7 * s, c.y - 3 * s};
                milton.view->zoom_center = milton.view->screen_size / 2;
                milton.view->scale = s * 2;
                milton.view->angle = 0.75f;
                milton.view->flipped = 1;
                check(milton_bookmark_add(&milton) && milton_bookmark_add(&milton)
                      && milton.canvas->bookmarks.count == 2
                      && strcmp(milton.canvas->bookmarks[0].name, "Bookmark 1") == 0
                      && strcmp(milton.canvas->bookmarks[1].name, "Bookmark 2") == 0,
                      "+ must save numbered bookmarks");
                milton_go_home(&milton);
                check(milton_bookmark_go(&milton, 0)
                      && milton.view->pan_center == v2l{c.x + 7 * s, c.y - 3 * s}
                      && milton.view->zoom_center == milton.view->screen_size / 2
                      && milton.view->scale == s * 2 && milton.view->angle == 0.75f && milton.view->flipped,
                      "a bookmark must restore its position, zoom and rotation");
                milton_go_home(&milton);
                check(milton_bookmark_overwrite(&milton, 1)
                      && milton.canvas->bookmarks[1].center == v2l{}
                      && milton.canvas->bookmarks[1].scale == milton_initial_scale(&milton)
                      && strcmp(milton.canvas->bookmarks[1].name, "Bookmark 2") == 0,
                      "s must overwrite the bookmark with the current view and keep its name");
                milton_bookmark_delete(&milton, 0);
                check(milton.canvas->bookmarks.count == 1
                      && strcmp(milton.canvas->bookmarks[0].name, "Bookmark 2") == 0
                      && milton_bookmark_add(&milton)
                      && strcmp(milton.canvas->bookmarks[1].name, "Bookmark 3") == 0,
                      "- must delete the bookmark and new names must not repeat existing ones");
                reset(&milton.canvas->bookmarks);
            }
            *milton.view = saved_view;
            milton_update_brushes(&milton);
            gpu_update_canvas(r, milton.canvas, milton.view);
        }
        milton.current_mode = MiltonMode::PEN;
        platform.is_pointer_down = true;
        frame({80, 80}, 0, true);
        check(milton.working_stroke.num_points > 0, "prepare a working stroke for dirty bounds");
        milton.working_stroke.bounding_rect.top_left = {INT64_MIN, INT64_MIN};
        milton.working_stroke.bounding_rect.bot_right = {INT64_MAX, INT64_MAX};
        frame({}, 0, false);
        check(milton.render_settings.dirty_bounds_precision_limited
              && milton.render_settings.do_full_redraw && milton.working_stroke.num_points > 0,
              "unrepresentable dirty bounds use a full redraw without cancelling the stroke");
        milton.working_stroke.bounding_rect = bounding_box_for_stroke(&milton.working_stroke);
        frame({}, 0, false);
        check(!milton.render_settings.dirty_bounds_precision_limited,
              "representable dirty bounds resume partial redraw");
        const i64 beyond_raster = ((i64)INT32_MAX + 1) * milton.view->scale;
        milton.working_stroke.bounding_rect.top_left = {
            milton.view->pan_center.x - beyond_raster, milton.view->pan_center.y - beyond_raster};
        milton.working_stroke.bounding_rect.bot_right = {
            milton.view->pan_center.x + beyond_raster, milton.view->pan_center.y + beyond_raster};
        frame({}, 0, false);
        check(milton.render_settings.dirty_bounds_precision_limited
              && milton.render_settings.do_full_redraw,
              "dirty bounds exceeding 32-bit raster dimensions use a full redraw");
        platform.is_pointer_down = false;
        frame({}, MiltonInputFlags_END_STROKE, false);
        check(!milton.render_settings.dirty_bounds_precision_limited,
              "dirty-bounds limitation clears after the stroke");
        const MiltonMode tools[] = {MiltonMode::PEN, MiltonMode::ERASER, MiltonMode::BLUR,
                                    MiltonMode::PRIMITIVE_LINE, MiltonMode::PRIMITIVE_RECTANGLE,
                                    MiltonMode::PRIMITIVE_GRID};
        for ( MiltonMode tool : tools ) {
            milton.current_mode = tool;
            i64 before = count();
            platform.is_pointer_down = true;
            platform.is_space_down = true;
            platform.is_panning = true;
            frame({60, 60}, MiltonInputFlags_PANNING, true);
            frame({100, 100}, MiltonInputFlags_PANNING, true);
            check(count() == before && milton.working_stroke.num_points == 0,
                  "panning must not create tool strokes");
            platform.is_space_down = false;
            platform.is_panning = false;
            frame({120, 120}, 0, true);
            check(count() == before && milton.working_stroke.num_points == 0,
                  "a contact begun during navigation remains blocked after navigation ends");
            platform.is_pointer_down = false;
            frame({120, 120}, MiltonInputFlags_END_STROKE, true);
            check(count() == before, "navigation contact release must not create a stroke");
            platform.is_pointer_down = true;
            frame({80, 80}, 0, true);
            platform.is_pointer_down = false;
            frame({80, 80}, MiltonInputFlags_END_STROKE, false);
            check(count() == before + 1, "a new contact must draw normally after navigation");
        }
        milton.current_mode = MiltonMode::PEN;
        platform.is_pointer_down = true;
        frame({40, 50}, 0, true);
        v2l original_point = milton.working_stroke.points[0];
        i64 before = count();
        platform.is_panning = true;
        frame({200, 200}, MiltonInputFlags_PANNING, true);
        check(count() == before + 1 && milton.working_stroke.num_points == 0
              && peek(&milton.canvas->working_layer->strokes)->points[0] == original_point
              && peek(&milton.canvas->working_layer->strokes)->num_points == 1,
              "starting navigation finishes an existing stroke without navigation samples");
        platform.is_panning = false;
        platform.is_pointer_down = false;
        frame({200, 200}, MiltonInputFlags_END_STROKE, true);
        milton.current_mode = MiltonMode::TRANSFORM;
        milton.transform->fsm = TransformModeFSM::START;
        platform.is_pointer_down = true;
        before = count();
        f32 old_angle = milton.view->angle;
        frame({200, 128}, 0, true);
        frame({190, 160}, 0, true);
        check(milton.view->angle != old_angle && count() == before,
              "rotation must receive its samples without drawing");
        milton.current_mode = MiltonMode::BLUR;
        frame({160, 180}, 0, true);
        check(count() == before && milton.working_stroke.num_points == 0,
              "releasing rotate while still touching must not start a blur stroke");
        platform.is_pointer_down = false;
        frame({160, 180}, MiltonInputFlags_END_STROKE, true);
        check(count() == before, "the rotation release sample must remain blocked");
        frame({}, 0, false);
        milton.current_mode = MiltonMode::PEN;
        const int variants[] = {0, 1, 2};
        for ( int variant : variants ) {
            before = count();
            platform.is_pointer_down = true;
            platform.is_middle_button_down = variant == 0;
            frame({90, 90}, variant == 1 ? MiltonInputFlags_TRANSFORM_INPUT : 0,
                  true, variant == 2 ? 1 : 0);
            platform.is_middle_button_down = false;
            frame({100, 100}, 0, true);
            platform.is_pointer_down = false;
            frame({100, 100}, MiltonInputFlags_END_STROKE, true);
            check(count() == before && milton.working_stroke.num_points == 0,
                  "middle-button pan, batched navigation and wheel zoom must block drawing");
            frame({}, 0, false);
        }
        before = count();
        frame({95, 95}, MiltonInputFlags_TRANSFORM_INPUT | MiltonInputFlags_END_STROKE, true);
        check(count() == before, "a completed navigation contact in one event batch must not draw");
        frame({}, 0, false);
        frame({95, 95}, MiltonInputFlags_END_STROKE, true);
        check(count() == before + 1, "a fresh press-and-release batch must still draw");
        milton.current_mode = MiltonMode::PRIMITIVE_LINE;
        platform.is_pointer_down = true;
        frame({30, 30}, 0, true);
        before = count();
        platform.is_panning = true;
        frame({200, 200}, MiltonInputFlags_PANNING, true);
        check(count() == before + 1 && milton.primitive_fsm == Primitive_WAITING,
              "interrupting a primitive must finish it and reset its input state");
        platform.is_panning = false;
        platform.is_pointer_down = false;
        frame({}, MiltonInputFlags_END_STROKE, false);
        frame({}, 0, false);
        for ( MiltonMode tool : tools ) {
            milton.current_mode = tool;
            before = count();
            platform.is_pointer_down = true;
            frame({70, 70}, 0, true, 0, MiltonMode::EYEDROPPER);
            check(count() == before && milton.working_stroke.num_points == 0
                  && milton.current_mode == MiltonMode::EYEDROPPER,
                  "entering the eyedropper must not draw queued samples");
            frame({80, 80}, 0, true);
            frame({90, 90}, 0, true, 0, tool);
            frame({100, 100}, 0, true);
            check(count() == before && milton.working_stroke.num_points == 0,
                  "leaving the eyedropper while touching must keep the contact blocked");
            platform.is_pointer_down = false;
            frame({110, 110}, MiltonInputFlags_END_STROKE, true);
            check(count() == before, "the eyedropper release must not create a stroke");
            frame({}, 0, false);
            platform.is_pointer_down = true;
            frame({80, 80}, 0, true);
            platform.is_pointer_down = false;
            frame({80, 80}, MiltonInputFlags_END_STROKE, false);
            check(count() == before + 1, "drawing must resume on the next contact after picking");
        }
        milton.current_mode = MiltonMode::PEN;
        size_t bytes = (size_t)size * size * 4;
        milton.eyedropper->buffer = (u8*)mlt_calloc(bytes, 1, "Bitmap");
        milton.eyedropper->sample_view = *milton.view;
        for ( size_t i = 0; i < bytes; i += 4 ) {
            milton.eyedropper->buffer[i] = 30;
            milton.eyedropper->buffer[i + 1] = 180;
            milton.eyedropper->buffer[i + 2] = 90;
            milton.eyedropper->buffer[i + 3] = 255;
        }
        before = count();
        frame({95, 95}, MiltonInputFlags_CLICKUP | MiltonInputFlags_END_STROKE,
              true, 0, MiltonMode::EYEDROPPER);
        v3f picked = gui_get_picker_rgb(milton.gui);
        check(count() == before && milton.current_mode == MiltonMode::PEN
              && fabsf(picked.r - 30.0f / 255) < 0.01f
              && fabsf(picked.g - 180.0f / 255) < 0.01f
              && fabsf(picked.b - 90.0f / 255) < 0.01f,
              "a single-batch pick must sample the color and return without drawing");
        frame({}, 0, false);
        platform.is_pointer_down = true;
        frame({40, 50}, 0, true);
        v2l stroke_start = milton.working_stroke.points[0];
        frame({150, 150}, 0, true, 0, MiltonMode::EYEDROPPER);
        check(count() == before + 1 && milton.working_stroke.num_points == 0
              && peek(&milton.canvas->working_layer->strokes)->num_points == 1
              && peek(&milton.canvas->working_layer->strokes)->points[0] == stroke_start,
              "picking must finish an existing stroke without adding picker samples");
        platform.is_pointer_down = false;
        frame({150, 150}, MiltonInputFlags_CLICKUP | MiltonInputFlags_END_STROKE, true);
        before = count();
        frame({}, 0, false);
        milton.mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = true;
        gui_anchor_picker_top_right(milton.gui, size);
        ColorPicker* picker = &milton.gui->picker;
        v2i empty_picker_point = {-1, -1};
        Rect bounds = get_bounds_for_picker_and_colors(picker);
        for ( i32 y = bounds.top; y < bounds.bottom && empty_picker_point.x < 0; ++y ) {
            for ( i32 x = bounds.left; x < bounds.right; ++x ) {
                v2i p = {x, y};
                if ( !picker_hits_wheel(picker, v2i_to_v2f(p))
                     && !picker_hits_triangle(picker, v2i_to_v2f(p))
                     && !picker_hit_history_buttons(picker, milton.gui->scale, p) ) {
                    empty_picker_point = p;
                    break;
                }
            }
        }
        check(empty_picker_point.x >= 0, "picker contains a non-color area");
        if ( empty_picker_point.x >= 0 ) {
            platform.is_pointer_down = true;
            frame(VEC2L(empty_picker_point), 0, true);
            check(milton.gui->owns_user_input, "picker owns a contact begun in its empty area");
            frame({10, 10}, 0, true);
            platform.is_pointer_down = false;
            frame({10, 10}, MiltonInputFlags_END_STROKE, true);
            check(count() == before && !milton.gui->owns_user_input,
                  "dragging from the picker onto the canvas must not draw");
        }
        milton.mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = false;
        const MiltonMode limit_tools[] = {MiltonMode::PEN, MiltonMode::ERASER, MiltonMode::BLUR};
        for ( MiltonMode tool : limit_tools ) {
            for ( int variant = 0; variant < 4; ++variant ) {
                int smooth = variant / 2, side = variant % 2;
                CanvasView original_view = *milton.view;
                milton.current_mode = tool;
                milton.view->pan_center = {side == 0 ? INT64_MAX - 4 : INT64_MIN + 4, 0};
                milton.view->zoom_center = {};
                milton.view->angle = 0;
                milton.view->flipped = 0;
                milton.view->scale = 4;
                if ( smooth ) { milton.flags |= MiltonStateFlags_BRUSH_SMOOTHING; }
                else { milton.flags &= ~MiltonStateFlags_BRUSH_SMOOTHING; }
                reset_working_stroke(&milton);
                before = count();
                i64 history_before = milton.canvas->history.count;
                MiltonInput packet = {};
                packet.input_count = 2;
                packet.points[0] = {side == 0 ? 1 : -1, 0};
                packet.points[1] = {side == 0 ? 2 : -2, 0};
                packet.pressures[0] = packet.pressures[1] = NO_PRESSURE_INFO;
                platform.is_pointer_down = true;
                if ( side == 1 ) {
                    packet.input_count = 1;
                    milton_stroke_input(&milton, &packet);
                    check(milton.working_stroke.num_points == 1,
                          "representable samples are accepted at the canvas boundary");
                    packet.points[0] = packet.points[1];
                }
                milton_stroke_input(&milton, &packet);
                check(milton.working_stroke.num_points == 0
                      && (milton.flags & MiltonStateFlags_STROKE_INPUT_ERROR)
                      && count() == before && milton.canvas->history.count == history_before
                      && milton.selection->toast_n == -3 && milton.render_settings.do_full_redraw,
                      "out-of-range samples cancel the entire stroke and show a warning");
                packet.input_count = 1;
                packet.points[0] = {side == 0 ? -1 : 1, 0};
                milton_stroke_input(&milton, &packet);
                check(milton.working_stroke.num_points == 0,
                      "cancelled contact remains blocked until release");
                *milton.view = original_view;
                gpu_update_canvas(r, milton.canvas, milton.view);
                milton.flags |= MiltonStateFlags_FINISH_CURRENT_STROKE;
                frame({}, 0, false);
                check((milton.flags & MiltonStateFlags_STROKE_INPUT_ERROR) != 0,
                      "synthetic stroke finish must not unblock a held contact");
                platform.is_pointer_down = false;
                frame({}, MiltonInputFlags_END_STROKE, false);
                check(!(milton.flags & MiltonStateFlags_STROKE_INPUT_ERROR) && count() == before,
                      "release clears the rejected contact without committing it");
                platform.is_pointer_down = true;
                frame({80, 80}, 0, true);
                platform.is_pointer_down = false;
                frame({}, MiltonInputFlags_END_STROKE, false);
                check(count() == before + 1, "drawing resumes after a rejected contact");
            }
        }
        const MiltonMode primitives[] = {MiltonMode::PRIMITIVE_LINE, MiltonMode::PRIMITIVE_RECTANGLE,
                                          MiltonMode::PRIMITIVE_GRID};
        auto primitive_input = [&](MiltonMode tool, v2l point) {
            MiltonInput input = {};
            input.input_count = 1;
            input.points[0] = point;
            if ( tool == MiltonMode::PRIMITIVE_LINE ) { milton_primitive_line_input(&milton, &input, false); }
            else if ( tool == MiltonMode::PRIMITIVE_RECTANGLE ) { milton_primitive_rectangle_input(&milton, &input, false); }
            else { milton_primitive_grid_input(&milton, &input, false); }
        };
        CanvasView saved_view = *milton.view;
        milton.grid_columns = milton.grid_rows = 2;
        for ( MiltonMode tool : primitives ) {
            for ( int side = 0; side < 2; ++side ) {
                milton.current_mode = tool;
                milton.view->pan_center = {side == 0 ? INT64_MAX - 4 : INT64_MIN + 4, 0};
                milton.view->zoom_center = {};
                milton.view->angle = 0;
                milton.view->flipped = 0;
                milton.view->scale = 4;
                before = count();
                i64 history_before = milton.canvas->history.count;
                platform.is_pointer_down = true;
                primitive_input(tool, {0, 0});
                check(milton.primitive_fsm == Primitive_DRAWING && milton.working_stroke.num_points > 0,
                      "primitive accepts a representable starting point");
                primitive_input(tool, {side == 0 ? 2 : -2, 0});
                check(milton.primitive_fsm == Primitive_WAITING && milton.working_stroke.num_points == 0
                      && (milton.flags & MiltonStateFlags_STROKE_INPUT_ERROR)
                      && milton.selection->toast_n == -3 && count() == before
                      && milton.canvas->history.count == history_before,
                      "out-of-range primitive cancels atomically and warns");
                primitive_input(tool, {0, 0});
                check(milton.working_stroke.num_points == 0, "rejected primitive contact remains blocked");
                *milton.view = saved_view;
                gpu_update_canvas(r, milton.canvas, milton.view);
                milton.flags |= MiltonStateFlags_FINISH_CURRENT_STROKE;
                frame({}, 0, false);
                check((milton.flags & MiltonStateFlags_STROKE_INPUT_ERROR) != 0,
                      "synthetic finish does not unblock a rejected primitive");
                platform.is_pointer_down = false;
                frame({}, MiltonInputFlags_END_STROKE, false);
                check(!(milton.flags & MiltonStateFlags_STROKE_INPUT_ERROR) && count() == before,
                      "primitive release does not commit cancelled geometry");
                platform.is_pointer_down = true;
                frame({80, 80}, 0, true);
                platform.is_pointer_down = false;
                frame({}, MiltonInputFlags_END_STROKE, false);
                check(count() == before + 1, "primitive drawing resumes after release");
            }
        }
        const MiltonMode area_primitives[] = {MiltonMode::PRIMITIVE_RECTANGLE, MiltonMode::PRIMITIVE_GRID};
        for ( MiltonMode tool : area_primitives ) {
            for ( int side = 0; side < 2; ++side ) {
                milton.current_mode = tool;
                milton.view->pan_center = {side == 0 ? INT64_MAX - 4 : INT64_MIN + 4, 0};
                milton.view->zoom_center = {};
                milton.view->angle = 0.7853981634f;
                milton.view->flipped = 0;
                milton.view->scale = 4;
                platform.is_pointer_down = true;
                before = count();
                primitive_input(tool, {-2, -2});
                primitive_input(tool, {2, 2});
                check(milton.working_stroke.num_points == 0 && milton.primitive_fsm == Primitive_WAITING
                      && (milton.flags & MiltonStateFlags_STROKE_INPUT_ERROR) && count() == before,
                      "rotated primitive rejects an unrepresentable intermediate corner");
                *milton.view = saved_view;
                gpu_update_canvas(r, milton.canvas, milton.view);
                platform.is_pointer_down = false;
                frame({}, MiltonInputFlags_END_STROKE, false);
            }
        }
        for ( int side = 0; side < 2; ++side ) {
            milton.view->pan_center = {side == 0 ? INT64_MAX - 4 : INT64_MIN + 4, 17};
            milton.view->zoom_center = {};
            milton.view->angle = 0;
            milton.view->flipped = 0;
            milton.view->scale = 4;
            v2l pan_before = milton.view->pan_center;
            v2i original_size = milton.view->screen_size;
            milton_resize_and_pan(&milton, {side == 0 ? -2 : 2, 1}, original_size + v2i{1, 1});
            check(milton.view->pan_center == pan_before && milton.selection->toast_n == -5
                  && milton.view->screen_size == original_size + v2i{1, 1},
                  "overflowing pan is rejected atomically without preventing resize");
            // An infinite canvas can rebase at this distance. Compare the
            // camera position in world coordinates across the pan.
            auto grid = [&]() {
                auto* world = milton.canvas->infinite;
                return world ? world->frames[world->current] : InfiniteCanvas::Frame{};
            };
            const auto expected = grid().at({side == 0 ? INT64_MAX - 8 : INT64_MIN + 8, 17});
            milton_resize_and_pan(&milton, {side == 0 ? 1 : -1, 0}, original_size);
            const auto actual = milton.view->pan_center;
            check(grid().at({actual.x,actual.y}) == expected,
                  "panning away from a coordinate boundary succeeds");

            milton.view->pan_center = pan_before;
            milton.view->zoom_center = {side == 0 ? 0 : original_size.x, 0};
            CanvasView rejected_view = *milton.view;
            MiltonInput zoom = {};
            binding_dispatch_action(Action_ZOOM_IN, &zoom, &milton, {});
            check(zoom.scale == 0 && milton.view->pan_center == rejected_view.pan_center
                  && milton.view->zoom_center == rejected_view.zoom_center
                  && milton.selection->toast_n == -5,
                  "unrepresentable zoom anchor does not queue a zoom");
            u8 unchanged[] = {17, 18, 19, 20};
            bool exported = gpu_render_to_buffer(&milton, unchanged, 1, 0, 0, 1, 1, 1);
            check(!exported && unchanged[0] == 17 && unchanged[1] == 18
                  && unchanged[2] == 19 && unchanged[3] == 20
                  && memcmp(milton.view, &rejected_view, sizeof(rejected_view)) == 0,
                  "unrepresentable export camera leaves the view and output untouched");
            milton.view->zoom_center = original_size / 2;
            rejected_view = *milton.view;
            exported = gpu_render_to_buffer(&milton, unchanged, 1, side == 0 ? 256 : -256, 0, 1, 1, 1);
            check(!exported && unchanged[0] == 17
                  && memcmp(milton.view, &rejected_view, sizeof(rejected_view)) == 0,
                  "unrepresentable export crop leaves the view and output untouched");
        }
        milton.view->pan_center = {12345, -54321};
        milton.view->zoom_center = {37, 51};
        milton.view->angle = 0.41f;
        milton.view->flipped = 1;
        milton.view->scale = 8;
        CanvasView ordinary = *milton.view;
        v2l delta = {17, -23};
        f32 px = -(f32)delta.x, py = (f32)delta.y;
        f32 cs = cosf(ordinary.angle), sn = sinf(ordinary.angle);
        v2l expected_pan = ordinary.pan_center - v2f_to_v2l({px * cs - py * sn, py * cs + px * sn}) * ordinary.scale;
        milton_resize_and_pan(&milton, delta, ordinary.screen_size);
        check(milton.view->pan_center == expected_pan, "ordinary rotated and flipped pan remains unchanged");
        v2i anchor = {71, 89};
        v2l expected_anchor = raster_to_canvas(milton.view, VEC2L(anchor));
        check(milton_set_zoom_at_point(&milton, anchor)
              && milton.view->pan_center == expected_anchor && milton.view->zoom_center == anchor,
              "ordinary zoom anchor preserves the existing camera transform");
        v2l interpolated = {};
        check(peek_out_interpolate_pan({INT64_MAX - 10, INT64_MIN + 10},
                                       {INT64_MAX - 2, INT64_MIN + 2}, 0.5f, &interpolated)
              && interpolated == v2l{INT64_MAX - 6, INT64_MIN + 6},
              "peek animation preserves local precision at signed boundaries");
        interpolated = {17, 18};
        check(!peek_out_interpolate_pan({INT64_MIN, 0}, {INT64_MAX, 0}, 0.5f, &interpolated)
              && interpolated == v2l{17, 18},
              "peek animation rejects an imprecise span atomically");
        milton.view->pan_center = {INT64_MAX - 4, 17};
        milton.view->zoom_center = milton.view->screen_size / 2;
        milton.view->angle = 0;
        milton.view->flipped = 0;
        milton.view->scale = 4;
        v2l peek_begin = milton.view->pan_center;
        MiltonMode previous_mode = milton.current_mode;
        platform.pointer = milton.view->zoom_center + v2i{2, 0};
        peek_out_trigger_start(&milton, 0);
        check(milton.current_mode == MiltonMode::PEEK_OUT, "peek begins at a representable center");
        peek_out_trigger_stop(&milton);
        check(milton.current_mode == previous_mode && milton.view->pan_center == peek_begin
              && milton.view->zoom_center == milton.view->screen_size / 2
              && milton.selection->toast_n == -5,
              "failed peek exit restores the original camera and mode");
        *milton.view = saved_view;
        gpu_update_canvas(r, milton.canvas, milton.view);
        milton.current_mode = MiltonMode::PRIMITIVE_GRID;
        platform.is_pointer_down = true;
        before = count();
        milton.grid_columns = 0;
        primitive_input(milton.current_mode, {10, 20});
        check((milton.flags & MiltonStateFlags_STROKE_INPUT_ERROR) && milton.selection->toast_n == -4
              && milton.working_stroke.num_points == 0 && count() == before,
              "invalid grid dimensions cancel with a distinct warning");
        platform.is_pointer_down = false;
        frame({}, MiltonInputFlags_END_STROKE, false);
        milton.grid_columns = milton.grid_rows = 2;
        platform.is_pointer_down = true;
        primitive_input(milton.current_mode, {10, 20});
        milton.grid_rows = MILTON_MAX_GRID_SIZE + 1;
        primitive_input(milton.current_mode, {22, 28});
        check((milton.flags & MiltonStateFlags_STROKE_INPUT_ERROR) && milton.selection->toast_n == -4
              && milton.working_stroke.num_points == 0 && count() == before,
              "invalid dimensions during a grid drag cancel existing geometry");
        platform.is_pointer_down = false;
        frame({}, MiltonInputFlags_END_STROKE, false);
        milton.grid_columns = milton.grid_rows = 2;
        milton.view->pan_center = {};
        milton.view->zoom_center = {};
        milton.view->angle = 0;
        milton.view->flipped = 0;
        milton.view->scale = 4;
        primitive_input(milton.current_mode, {10, 20});
        primitive_input(milton.current_mode, {22, 28});
        const v2l expected_grid[] = {{40, 80}, {88, 80}, {88, 112}, {40, 112}, {40, 80},
                                     {40, 112}, {64, 112}, {64, 80}, {88, 80},
                                     {40, 80}, {40, 96}, {88, 96}};
        bool geometry_ok = milton.working_stroke.num_points == 12;
        for ( int i = 0; i < 12 && geometry_ok; ++i ) {
            geometry_ok &= milton.working_stroke.points[i] == expected_grid[i];
        }
        check(geometry_ok, "normal grid geometry remains unchanged");
        reset_working_stroke(&milton);
        milton.primitive_fsm = Primitive_WAITING;
        const v2l expected_rectangle[] = {{40, 80}, {88, 80}, {88, 112}, {40, 112}, {40, 80}};
        for ( MiltonMode tool : primitives ) {
            if ( tool == MiltonMode::PRIMITIVE_GRID ) { continue; }
            primitive_input(tool, {10, 20});
            primitive_input(tool, {22, 28});
            int points = tool == MiltonMode::PRIMITIVE_LINE ? 2 : 5;
            bool matches = milton.working_stroke.num_points == points;
            for ( int i = 0; i < points && matches; ++i ) {
                v2l expected = tool == MiltonMode::PRIMITIVE_LINE && i == 1
                               ? expected_rectangle[2] : expected_rectangle[i];
                matches &= milton.working_stroke.points[i] == expected;
            }
            check(matches, "normal line and rectangle geometry remains unchanged");
            reset_working_stroke(&milton);
            milton.primitive_fsm = Primitive_WAITING;
        }
        milton.view->scale = 1;
        platform.is_pointer_down = true;
        primitive_input(milton.current_mode, {INT32_MIN, 0});
        primitive_input(milton.current_mode, {INT32_MAX, 0});
        check((milton.flags & MiltonStateFlags_STROKE_INPUT_ERROR)
              && milton.working_stroke.num_points == 0 && count() == before,
              "grid rejects an unrepresentable raster span without overflowing");
        *milton.view = saved_view;
        gpu_update_canvas(r, milton.canvas, milton.view);
        platform.is_pointer_down = false;
        frame({}, MiltonInputFlags_END_STROKE, false);
        milton.current_mode = MiltonMode::PEN;
        before = count();
        selection_command(&milton, SelCmd_ARM_LASSO);
        MiltonInput rejected_selection = {};
        rejected_selection.mode_to_set = MiltonMode::MODE_COUNT;
        rejected_selection.input_count = 1;
        rejected_selection.points[0] = {INT64_MAX, 0};
        platform.pointer = {80, 80};
        platform.is_pointer_down = true;
        milton_update_and_render(&milton, &rejected_selection);
        check(milton.selection->input_rejected && milton.selection->armed
              && milton.working_stroke.num_points == 0 && count() == before,
              "rejected lasso input must not fall through to drawing");
        rejected_selection.points[0] = {80, 80};
        milton_update_and_render(&milton, &rejected_selection);
        check(milton.working_stroke.num_points == 0 && count() == before,
              "rejected selection contact stays blocked through the drawing pipeline");
        platform.is_pointer_down = false;
        frame({}, MiltonInputFlags_END_STROKE, false);
        selection_command(&milton, SelCmd_CANCEL);
        frame({}, 0, false);
        platform.is_pointer_down = true;
        frame({80, 80}, 0, true);
        platform.is_pointer_down = false;
        frame({}, MiltonInputFlags_END_STROKE, false);
        check(count() == before + 1, "drawing resumes after a rejected selection is released");

        Selection* selection = milton.selection;
        Layer* selected_layer = milton.canvas->working_layer;
        selection->active = true;
        selection->layer_id = selected_layer->id;
        selection->n = 1;
        selection->items = (SelItem*)calloc(1, sizeof(SelItem));
        if ( !selection->items ) { milton_die_gracefully("Cannot allocate selection input test items."); }
        i32 selected_index = (i32)(selected_layer->strokes.count - 1);
        selection->items[0].index = selected_index;
        sel_snapshot(&milton);
        v2l selected_point = get(&selected_layer->strokes, selected_index)->points[0];
        CanvasView before_distant_view = *milton.view;
        milton.view->pan_center = {selection->origin.x + ((i64)1 << 41), selection->origin.y};
        gpu_update_canvas(r, milton.canvas, milton.view);
        frame({}, 0, false);
        frame({}, 0, false);
        before = count();
        MiltonInput distant_input = {};
        distant_input.mode_to_set = MiltonMode::MODE_COUNT;
        distant_input.input_count = 1;
        distant_input.points[0] = {80, 80};
        distant_input.pressures[0] = NO_PRESSURE_INFO;
        platform.pointer = {80, 80};
        platform.is_pointer_down = true;
        milton_update_and_render(&milton, &distant_input);
        platform.is_pointer_down = false;
        frame({}, MiltonInputFlags_END_STROKE, false);
        check(count() == before + 1 && selection->active && !selection->input_rejected
              && get(&selected_layer->strokes, selected_index)->points[0] == selected_point,
              "drawing far from a bounded selection leaves the selection unchanged");
        selection_reset(&milton);
        *milton.view = before_distant_view;
        gpu_update_canvas(r, milton.canvas, milton.view);
    }
    if ( platform.cursor_eyedropper ) { SDL_DestroyCursor(platform.cursor_eyedropper); }
    gpu_free_strokes(r, milton.canvas);
    gpu_release_data(r);
    arena_free(&milton.root_arena);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    fprintf(passed ? stdout : stderr, "Navigation drawing input: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
