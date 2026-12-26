static bool
test_canvas_worker(Milton* milton, SDL_Window* window)
{
    RenderBackend* r = milton->renderer;
    CanvasView* view = milton->view;
    CanvasView saved_view = *view;
    RenderSettings saved_settings = milton->render_settings;
    PlatformState* saved_platform = milton->platform;
    u32 saved_flags = milton->flags;
    bool saved_visible = milton->mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING];
    bool saved_transitions = r->disable_display_transitions;
    int saved_render_flags = r->flags;
    u64 saved_navigation_budget = r->navigation_cache_budget;
    SDL_GLContext foreground = SDL_GL_GetCurrentContext();
    size_t capacity = (size_t)r->width * r->height * 4;
    u8* actual = (u8*)calloc(capacity, 1);
    u8* expected = (u8*)calloc(capacity, 1);
    if ( !actual || !expected ) { milton_die_gracefully("Cannot allocate worker test pixels."); }
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Canvas worker FAILED: %s\n", message); passed = false; }
    };
    {
        CanvasSnapshot scene = {};
        CanvasView source = *view;
        source.screen_size = {256, 256};
        source.zoom_center = {128, 128};
        source.pan_center = {};
        source.scale = 4;
        source.angle = 0.31f;
        source.flipped = true;
        CanvasView result = {};
        check(canvas_peripheral_view(source, &scene, false, &result)
              && result.pan_center == source.pan_center && result.scale == 9
              && result.screen_size == v2i{512, 512} && result.angle == source.angle && result.flipped,
              "normal peripheral view preserves its camera");
        for ( int side = 0; side < 2; ++side ) {
            source.pan_center = {side == 0 ? INT64_MAX - 100 : INT64_MIN + 100, 0};
            CanvasView unchanged = result;
            check(!canvas_peripheral_view(source, &scene, false, &result)
                  && memcmp(&result, &unchanged, sizeof(result)) == 0,
                  "peripheral views reject overflow without changing their output");
            check(!canvas_peripheral_view(source, &scene, true, &result)
                  && memcmp(&result, &unchanged, sizeof(result)) == 0,
                  "whole-canvas previews reject overflow without changing their output");
        }
        source.pan_center = {};
        CanvasSnapshotStroke distant = {};
        distant.key.bounds.top_left = {-(i64(1) << 50), -(i64(1) << 50)};
        distant.key.bounds.bot_right = {(i64(1) << 50), (i64(1) << 50)};
        CanvasSnapshotLayer layer = {};
        layer.flags = LayerFlags_VISIBLE;
        layer.alpha = 1;
        push(&layer.strokes, &distant);
        push(&scene.layers, layer);
        CanvasView unchanged = result;
        check(!canvas_peripheral_view(source, &scene, true, &result)
              && memcmp(&result, &unchanged, sizeof(result)) == 0,
              "whole-canvas previews reject an unrepresentable overview scale");
        release(&scene.layers[0].strokes);
        release(&scene.layers);
    }
    auto check_indicator = [&](bool visible) {
        check(gpu_canvas_rendering(r) == visible, "render activity must reflect queued or active work");
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = NULL;
        io.DisplaySize = ImVec2((float)r->width, (float)r->height);
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        io.DeltaTime = 0.25f;
        int previous_alpha = -1;
        const ImVec2 center(io.DisplaySize.x - 20, io.DisplaySize.y - 20);
        for ( int pulse = 0; pulse < 2; ++pulse ) {
            ImGui::NewFrame();
            io.MousePos = center;
            gui_rendering_indicator(milton, center);
            ImDrawList* draw = ImGui::GetForegroundDrawList();
            check((draw->VtxBuffer.Size > 0) == visible, "render dot must disappear when idle");
            if ( visible ) {
                float min_y = FLT_MAX, max_y = -FLT_MAX, min_x = FLT_MAX, max_x = -FLT_MAX;
                int alpha = 0;
                for ( const ImDrawVert& vertex : draw->VtxBuffer ) {
                    min_y = min(min_y, vertex.pos.y); max_y = max(max_y, vertex.pos.y);
                    min_x = min(min_x, vertex.pos.x); max_x = max(max_x, vertex.pos.x);
                    alpha = max(alpha, (int)(vertex.col >> IM_COL32_A_SHIFT));
                }
                check(max_y - min_y <= 10 * milton->gui->scale && max_x - min_x <= 10 * milton->gui->scale
                      && fabsf((min_x + max_x) * 0.5f - center.x) < 1
                      && fabsf((min_y + max_y) * 0.5f - center.y) < 1,
                      "render dot must remain compact at the resource-readout position");
                check(alpha > 0 && alpha != previous_alpha, "render dot must pulse while work is active");
                previous_alpha = alpha;
            }
            ImGui::Render();
            check(!io.WantCaptureMouse, "render dot must not intercept canvas input");
        }
        ImGui::DestroyContext();
        ImGui::SetCurrentContext(previous);
        if ( visible ) {
            PlatformState pointer = {};
            pointer.cursor_pick = SDL_GetCursor();
            platform_update_eyedropper_cursor(&pointer, v3f{0.25f, 0.5f, 0.75f}, 1);
            check(pointer.cursor_eyedropper && SDL_GetCursor() == pointer.cursor_eyedropper
                  && gpu_canvas_rendering(r),
                  "eyedropper swatch must install on the native cursor while reconstruction is blocked");
            SDL_SetCursor(pointer.cursor_pick);
            if ( pointer.cursor_eyedropper ) { SDL_DestroyCursor(pointer.cursor_eyedropper); }
        }
    };
    auto clip = [&](ClipFlags flags) {
        gpu_clip_strokes_and_update(&milton->root_arena, r, view, view->scale, milton->canvas->root_layer,
                                    &milton->working_stroke, 0, 0, r->width, r->height, flags);
    };
    auto frame = [&]() {
        clip(ClipFlags_TILE_SCENE);
        gpu_render(r, 0, 0, r->width, r->height);
    };
    auto read = [&](u8* pixels) {
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, r->width, r->height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    auto wait = [&](SDL_AtomicInt* value, int desired) {
        u32 began = SDL_GetTicks();
        while ( SDL_GetAtomicInt(value) != desired && (u32)(SDL_GetTicks() - began) < 10000 ) {
            SDL_PumpEvents();
            SDL_Delay(1);
        }
        return SDL_GetAtomicInt(value) == desired;
    };
    auto compare_view_texture = [&](GLuint texture, CanvasView source, const char* label) {
        read(actual);
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->tiles->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        glReadPixels(0, 0, source.screen_size.w, source.screen_size.h, GL_RGBA, GL_UNSIGNED_BYTE, expected);
        double cs = cos(source.angle), ss = sin(source.angle), fs = source.flipped ? -1 : 1;
        double ct = cos(view->angle), st = sin(view->angle), ft = view->flipped ? -1 : 1;
        int worst = 0;
        for ( int y = 0; y < r->height; ++y ) {
            for ( int x = 0; x < r->width; ++x ) {
                double dx = x + 0.5 - view->zoom_center.x;
                double dy = r->height - y - 0.5 - view->zoom_center.y;
                double wx = (view->pan_center.x - source.pan_center.x
                             + view->scale * (ct * ft * dx - st * dy)) / source.scale;
                double wy = (view->pan_center.y - source.pan_center.y
                             + view->scale * (st * ft * dx + ct * dy)) / source.scale;
                double sx = fs * (cs * wx + ss * wy) + source.zoom_center.x;
                double sy = -ss * wx + cs * wy + source.zoom_center.y;
                if ( fabs(sx) < 0.001 || fabs(sy) < 0.001
                     || fabs(sx - source.screen_size.w) < 0.001
                     || fabs(sy - source.screen_size.h) < 0.001 ) { continue; }
                bool inside = sx >= 0 && sy >= 0 && sx < source.screen_size.w && sy < source.screen_size.h;
                sx -= 0.5; sy = source.screen_size.h - sy - 0.5;
                int ix = (int)floor(sx), iy = (int)floor(sy);
                double tx = sx - ix, ty = sy - iy;
                for ( int channel = 0; channel < 4; ++channel ) {
                    double value = channel == 3 ? 255 : 255 * r->background_color.d[channel];
                    if ( inside ) {
                        value = 0;
                        for ( int j = 0; j < 2; ++j ) {
                            for ( int i = 0; i < 2; ++i ) {
                                int px = clamp(ix + i, 0, source.screen_size.w - 1);
                                int py = clamp(iy + j, 0, source.screen_size.h - 1);
                                value += expected[((size_t)py * source.screen_size.w + px) * 4 + channel]
                                         * (i ? tx : 1 - tx) * (j ? ty : 1 - ty);
                            }
                        }
                    }
                    worst = max(worst, abs((int)actual[((size_t)y * r->width + x) * 4 + channel]
                                           - (int)floor(value + 0.5)));
                }
            }
        }
        fprintf(stdout, "Canvas worker %s reprojection: %d LSB\n", label, worst);
        check(worst <= 2, label);
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
    };
    auto render_reference = [&](bool preview) {
        if ( preview ) {
            clip(ClipFlags_NAVIGATION_PREVIEW);
            gpu_render_canvas(r, 0, 0, r->width, r->height, 1, true);
            read(expected);
        } else {
            CanvasWorker* worker = r->canvas_worker;
            CanvasTileCache* presentation = r->tiles;
            r->canvas_worker = NULL;
            r->tiles = NULL;
            clip(ClipFlags_TILE_SCENE);
            check(gpu_render_tile_cache(r, 0, 0, r->width, r->height), "synchronous reference must render");
            read(expected);
            gpu_clear_tile_cache(r);
            r->tiles = presentation;
            r->canvas_worker = worker;
        }
    };
    auto compare = [&](bool preview, const char* label) {
        read(actual);
        render_reference(preview);
        int worst = 0;
        for ( size_t i = 0; i < (size_t)r->width * r->height * 4; ++i ) {
            worst = max(worst, abs((int)actual[i] - (int)expected[i]));
        }
        fprintf(stdout, "Canvas worker %s: worst difference %d LSB\n", label, worst);
        check(worst <= (preview ? 0 : 2), label);
    };
    const size_t export_bytes = 192 * 192 * 4;
    u8 export_before[export_bytes], export_after[export_bytes];
    check(gpu_render_to_buffer(milton, export_before, 2, 224, 280, 96, 96, 1), "export before worker starts");
    bool started = gpu_start_canvas_worker(r, window);
    check(started, "shared-context renderer must start");
    if ( started ) {
        CanvasWorker* worker = r->canvas_worker;
        SDL_SetAtomicInt(&worker->disable_peripheral, 1);
        r->disable_display_transitions = true;
        r->flags = RenderBackendFlags_NONE;
        SDL_SetAtomicInt(&worker->hold, 1);
        frame();
        int first = worker->requested_generation;
        check(wait(&worker->entered, first), "worker must receive its first snapshot");
        check_indicator(true);
        check(SDL_GetAtomicInt(&worker->render_thread) != (int)SDL_GetCurrentThreadID(),
              "reconstruction must execute on another thread");
        Stroke* source = get(&milton->canvas->root_layer->strokes, 0);
        v2l original_point = source->points[0];
        Rect original_bounds = source->bounding_rect;
        CanvasSnapshotStroke* frozen = worker->scene->layers[0].strokes[0];
        source->points[0].x += view->scale;
        check(frozen->data.points != source->points && frozen->data.points[0] == original_point
              && frozen->data.render_handle == 0,
              "worker samples and render handles must not alias mutable UI state");
        source->points[0] = original_point;

        ImGuiContext* previous_imgui = ImGui::GetCurrentContext();
        ImGuiContext* input_imgui = ImGui::CreateContext();
        ImGui::SetCurrentContext(input_imgui);
        PlatformState platform = {};
        platform.width = r->width; platform.height = r->height;
        platform.window_id = SDL_GetWindowID(window);
        milton->platform = &platform;
        milton->flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
        milton->mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = false;
        SDL_Event key = {};
        key.type = SDL_EVENT_KEY_DOWN; key.key.windowID = platform.window_id;
        key.key.key = SDLK_SPACE; key.key.scancode = SDL_SCANCODE_SPACE;
        check(SDL_PushEvent(&key) == 1, "must queue navigation key while worker is blocked");
        SDL_Event mouse = {};
        mouse.type = SDL_EVENT_MOUSE_BUTTON_DOWN; mouse.button.windowID = platform.window_id;
        mouse.button.button = SDL_BUTTON_LEFT; mouse.button.x = 500; mouse.button.y = 350;
        check(SDL_PushEvent(&mouse) == 1, "must queue pan contact");
        MiltonInput input = sdl_event_loop(milton, &platform);
        panning_update(&platform, false);
        input.flags |= MiltonInputFlags_PANNING | MiltonInputFlags_IMGUI_GRABBED_INPUT;
        input.input_count = 0;
        milton_update_and_render(milton, &input);
        SDL_Event motion = {};
        motion.type = SDL_EVENT_MOUSE_MOTION; motion.motion.windowID = platform.window_id;
        motion.motion.x = 532; motion.motion.y = 374;
        check(SDL_PushEvent(&motion) == 1, "must queue pan movement");
        input = sdl_event_loop(milton, &platform);
        panning_update(&platform, false);
        v2l delta = platform.pan_point - platform.pan_start;
        milton_resize_and_pan(milton, delta, {platform.width, platform.height});
        input.flags |= MiltonInputFlags_PANNING | MiltonInputFlags_IMGUI_GRABBED_INPUT;
        input.input_count = 0;
        milton_update_and_render(milton, &input);
        check(platform.is_space_down && platform.is_panning && delta == v2l{32, 24}
              && view->pan_center != saved_view.pan_center
              && SDL_GetAtomicInt(&worker->hold) && SDL_GetAtomicInt(&worker->completed) != first
              && worker->requested && worker->requested_preview && r->tiles->navigation_valid
              && r->clip_array.count == 0 && !r->tiles->display_fading
              && r->tile_builds == 0 && r->tile_composites == 0,
              "real queued navigation must update and display without waiting for a blocked worker");
        compare_view_texture(r->tiles->navigation_texture, r->tiles->navigation_view, "navigation while worker blocked");
        key.type = SDL_EVENT_KEY_UP;
        mouse.type = SDL_EVENT_MOUSE_BUTTON_UP;
        check(SDL_PushEvent(&key) == 1 && SDL_PushEvent(&mouse) == 1, "must queue navigation release");
        sdl_event_loop(milton, &platform);
        panning_update(&platform, false);
        Layer* undo_layer = milton->canvas->root_layer;
        i64 undo_count = undo_layer->strokes.count;
        push(&milton->canvas->history, HistoryElement{HistoryElement_STROKE_ADD, undo_layer->id});
        key.type = SDL_EVENT_KEY_DOWN;
        key.key.key = SDLK_Z;
        key.key.scancode = SDL_SCANCODE_Z;
        key.key.mod = SDL_KMOD_LCTRL;
        check(SDL_PushEvent(&key) == 1, "must queue undo while worker is blocked");
        input = sdl_event_loop(milton, &platform);
        input.flags |= MiltonInputFlags_IMGUI_GRABBED_INPUT;
        milton_update_and_render(milton, &input);
        check(undo_layer->strokes.count == undo_count - 1
              && SDL_GetAtomicInt(&worker->hold) && !worker->requested
              && !r->tiles->navigation_valid && !r->tiles->display_fading,
              "queued undo must register without waiting for the worker");
        compare(true, "undo while worker blocked");
        key.key.mod = SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT;
        check(SDL_PushEvent(&key) == 1, "must queue redo while worker is blocked");
        input = sdl_event_loop(milton, &platform);
        input.flags |= MiltonInputFlags_IMGUI_GRABBED_INPUT;
        milton_update_and_render(milton, &input);
        check(undo_layer->strokes.count == undo_count && !worker->requested,
              "queued redo must restore history without waiting for the worker");
        pop(&milton->canvas->history);
        ImGui::DestroyContext();
        ImGui::SetCurrentContext(previous_imgui);
        milton->platform = saved_platform;
        milton->flags = saved_flags;
        milton->mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = saved_visible;
        milton->gui->visible = saved_visible;
        milton->render_settings = saved_settings;

        r->flags = RenderBackendFlags_NONE;
        view->angle = 0.1f;
        frame();
        int intermediate = worker->requested_generation;
        *view = saved_view;
        view->scale = 512;
        view->screen_size = {512, 512};
        view->zoom_center = {256, 256};
        view->pan_center = {16 * view->scale, 0};
        gpu_resize(r, view);
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        int latest = worker->requested_generation;
        check(latest != first && latest != intermediate, "new view requests must replace queued work");
        SDL_SetAtomicInt(&worker->hold, 0);
        check(wait(&worker->completed, latest), "latest zoom/resize request must complete");
        r->disable_display_transitions = false;
        frame();
        check(!r->tiles->display_fading && !r->tiles->display_preview,
              "a completed worker frame must display without a rendered-quality fade");
        check(wait(&worker->rendering, 0), "worker must become idle after full reconstruction");
        i64 saved_pending = r->cook_pending;
        r->cook_pending = 1;
        check_indicator(false);
        r->cook_pending = saved_pending;
        r->flags = RenderBackendFlags_BRUSH_RESIZING;
        frame();
        check(r->tiles->display_paused, "resizing must still hold worker-result presentation");
        r->flags = RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_CANVAS_TRANSFORMING;
        frame();
        check(!r->tiles->display_paused && !r->tiles->display_fading && r->tiles->display_preview,
              "navigation must preempt a held worker result");
        r->disable_display_transitions = true;
        r->flags = RenderBackendFlags_NONE;
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "refinement must resume after interrupting a held worker result");
        frame();
        check(r->tiles->display_ready && worker->front_generation == latest
              && r->tiles->entries.count == 0 && r->tile_builds == 0 && r->tile_composites == 0,
              "only the latest complete result may be displayed, with no foreground tile jobs");
        compare(false, "latest zoom/resize result");
        frame();
        check(worker->requested_generation == latest, "unchanged frames must not resubmit snapshots");

        SDL_SetAtomicInt(&worker->hold, 1);
        gpu_free_strokes(source, 1, r);
        source->points[0].x += 8 * view->scale;
        source->bounding_rect = bounding_box_for_stroke(source);
        frame();
        int edited = worker->requested_generation;
        check(wait(&worker->entered, edited), "worker must receive edited snapshot");
        frozen = worker->scene->layers[0].strokes[0];
        v2l frozen_point = frozen->data.points[0];
        gpu_free_strokes(source, 1, r);
        source->points[0].x += 8 * view->scale;
        source->bounding_rect = bounding_box_for_stroke(source);
        frame();
        latest = worker->requested_generation;
        check(frozen->data.points[0] == frozen_point && frozen_point != source->points[0],
              "edits must not mutate samples held by an in-flight request");
        SDL_SetAtomicInt(&worker->hold, 0);
        check(wait(&worker->completed, latest), "latest edited scene must complete after cancellation");
        frame();
        compare(false, "latest immutable edit");

        frame();  // The reference comparison drew into the canvas texture.
        Layer* history_layer = milton->canvas->root_layer;
        check(gpu_can_update_history_tiles(r, milton->canvas, *view),
              "completed worker frame is eligible for local history");
        const size_t history_bytes = (size_t)r->width * r->height * 4;
        std::vector<u8> old_frame(history_bytes);
        read(old_frame.data());
        SDL_SetAtomicInt(&worker->hold, 1);
        Stroke undone = pop(&history_layer->strokes);
        r->flags = RenderBackendFlags_HISTORY_CHANGED | RenderBackendFlags_LOCAL_STROKE_HISTORY;
        frame();
        latest = worker->requested_generation;
        read(actual);
        check(worker->requested_local_history && !r->tiles->display_ready
              && memcmp(actual, old_frame.data(), history_bytes) == 0,
              "stationary undo retains the last frame while its tiles are queued");
        r->flags = RenderBackendFlags_NONE;
        SDL_SetAtomicInt(&worker->hold, 0);
        check(wait(&worker->completed, latest), "stationary worker undo must finish");
        frame();
        compare(false, "stationary worker undo");

        push(&history_layer->strokes, undone);
        r->flags = RenderBackendFlags_HISTORY_CHANGED | RenderBackendFlags_LOCAL_STROKE_HISTORY;
        frame();
        latest = worker->requested_generation;
        r->flags = RenderBackendFlags_NONE;
        check(wait(&worker->completed, latest), "stationary worker redo must finish");
        frame();
        compare(false, "stationary worker redo");

        Layer* tilt_layer = milton->canvas->root_layer;
        Stroke tilted = {};
        tilted.id = milton->canvas->stroke_id_count++;
        tilted.layer_id = tilt_layer->id;
        tilted.num_points = 2;
        tilted.points = arena_alloc_array(&milton->canvas->arena, 2, v2l);
        tilted.pressures = arena_alloc_array(&milton->canvas->arena, 2, f32);
        tilted.angles = arena_alloc_array(&milton->canvas->arena, 2, f32);
        tilted.points[0] = raster_to_canvas(view, v2l{r->width / 4, r->height / 2});
        tilted.points[1] = raster_to_canvas(view, v2l{r->width * 3 / 4, r->height / 2});
        tilted.pressures[0] = tilted.pressures[1] = 1;
        tilted.angles[0] = 0;
        tilted.angles[1] = 1.570796f;
        tilted.brush = default_brush();
        tilted.brush.shape = BrushShape_RECTANGLE;
        tilted.brush.shape_aspect = 0.2f;
        tilted.brush.radius = 18 * view->scale;
        tilted.brush.pressure_size = 0;
        tilted.brush.color = to_premultiplied(v3f{0.8f, 0.1f, 0.2f}, 1);
        tilted.bounding_rect = bounding_box_for_stroke(&tilted);
        Stroke* tilted_stroke = layer::layer_push_stroke(tilt_layer, tilted);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "worker must finish the tilted stroke");
        frame();
        compare(false, "per-sample tilt");
        gpu_free_strokes(tilted_stroke, 1, r);
        pop(&tilt_layer->strokes);

        for ( int i = 0; i < 16; ++i ) {
            view->angle = 0.005f * (i % 3);
            view->pan_center.x = (i % 5) * 8 * view->scale;
            gpu_update_canvas(r, milton->canvas, view);
            frame();
            check(!r->tiles->display_ready || worker->front_generation == worker->requested_generation,
                  "rapid unblocked requests must never display an obsolete generation");
        }
        view->angle = 0;
        view->pan_center.x = 16 * view->scale;
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "worker must converge after rapid camera requests");
        frame();
        compare(false, "rapid camera requests");

        gpu_set_navigation_cache_budget(r, 0);
        frame();
        CanvasView navigation_start = *view;
        SDL_SetAtomicInt(&worker->hold, 1);
        GLuint frozen_texture = 0;
        for ( int transform = 0; transform < 5; ++transform ) {
            *view = navigation_start;
            if ( transform == 0 ) { view->pan_center.x += 8 * view->scale; }
            if ( transform == 1 ) { view->scale /= 2; }
            if ( transform == 2 ) { view->angle += 0.37f; }
            if ( transform == 3 ) { view->flipped = !view->flipped; }
            if ( transform == 4 ) { view->screen_size = {640, 480}; view->zoom_center = {320, 240}; }
            gpu_resize(r, view);
            gpu_update_canvas(r, milton->canvas, view);
            r->flags = RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_CANVAS_TRANSFORMING;
            frame();
            if ( !frozen_texture ) { frozen_texture = r->tiles->navigation_texture; }
            check(r->tiles->navigation_valid && r->tiles->navigation_texture == frozen_texture
                  && memcmp(&r->tiles->navigation_view, &navigation_start, sizeof(CanvasView)) == 0
                  && r->clip_array.count == 0 && r->cook_pending == 0,
                  "camera updates must reproject one immutable snapshot without traversing or cooking strokes");
            compare_view_texture(frozen_texture, navigation_start, "pan/zoom/rotation/flip/resize");
        }
        *view = navigation_start;
        view->pan_center.x += view->screen_size.w * view->scale;
        gpu_resize(r, view);
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        latest = worker->requested_generation;
        SDL_SetAtomicInt(&worker->hold, 0);
        check(wait(&worker->completed, latest), "worker must fill newly exposed navigation regions");
        frame();
        check(worker->preview && r->tiles->navigation_valid && r->clip_array.count == 0,
              "exposed navigation regions must use asynchronous raster coverage, not foreground stroke replay");
        compare_view_texture(worker->preview, worker->preview_view, "newly exposed coverage");
        CanvasView preview_camera = *view;
        *view = worker->preview_view;
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->tiles->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, worker->preview, 0);
        glReadPixels(0, 0, view->screen_size.w, view->screen_size.h, GL_RGBA, GL_UNSIGNED_BYTE, actual);
        gpu_resize(r, view);
        gpu_update_canvas(r, milton->canvas, view);
        glViewport(0, 0, r->width, r->height);
        clip(ClipFlags_NAVIGATION_PREVIEW);
        gpu_render_canvas(r, 0, 0, r->width, r->height, 1, true);
        read(expected);
        int preview_worst = 0;
        for ( size_t i = 0; i < (size_t)r->width * r->height * 4; ++i ) {
            preview_worst = max(preview_worst, abs((int)actual[i] - (int)expected[i]));
        }
        check(preview_worst <= 2, "reduced-resolution worker pixels must match their published view, not the previous GL viewport");
        *view = preview_camera;
        gpu_resize(r, view);
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        float navigation_alpha = milton->canvas->root_layer->alpha;
        milton->canvas->root_layer->alpha *= 0.5f;
        frame();
        frame();
        check(!r->tiles->navigation_valid && !r->tiles->capture_ready,
              "scene edits during navigation must not pin stale artwork or capture placeholder background");
        milton->canvas->root_layer->alpha = navigation_alpha;
        frame();
        r->flags = RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_SELECTION_TRANSFORMING;
        frame();
        check(!r->tiles->navigation_valid && !worker->requested,
              "selection transforms must invalidate camera snapshots and retain their live-stroke preview");
        r->flags = RenderBackendFlags_NONE;
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "accurate refinement must resume after raster navigation");
        frame();
        check(!r->tiles->navigation_valid && !worker->preview && r->tiles->display_ready,
              "accurate completion must retire navigation snapshots and asynchronous gap coverage");
        compare(false, "after raster navigation");
        *view = navigation_start;
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "original view must refine after navigation tests");
        frame();

        CanvasView cached_view = *view;
        read(expected);
        u64 frame_bytes = canvas_raster_bytes(cached_view);
        gpu_set_navigation_cache_budget(r, 3 * frame_bytes);
        view->pan_center.x += 2 * view->screen_size.w * view->scale;
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "another region must finish before cache revisit");
        frame();
        check(worker->history.count > 0 && worker->history_bytes <= r->navigation_cache_budget,
              "previous full-quality regions must remain in the bounded raster cache");
        SDL_SetAtomicInt(&worker->hold, 1);
        CanvasView away=*view;
        *view=cached_view;
        gpu_update_canvas(r,milton->canvas,view);
        frame();
        const u8* restored=nullptr;
        CanvasView sampled{};
        check(r->tiles->display_ready && !r->sampling_pixels &&
              gpu_get_last_rendered_canvas(r,&restored,&sampled) && restored &&
              !memcmp(&sampled,view,sizeof(sampled)),
              "exact revisit settles without worker replay and remains sampleable");
        *view=away;
        gpu_update_canvas(r,milton->canvas,view);
        frame();
        check(r->tiles->display_ready,"return to the displaced full-resolution frame");
        *view = cached_view;
        gpu_update_canvas(r, milton->canvas, view);
        r->flags = RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_CANVAS_TRANSFORMING;
        frame();
        read(actual);
        int revisit_worst = 0;
        for ( size_t i = 0; i < frame_bytes; ++i ) {
            revisit_worst = max(revisit_worst, abs((int)actual[i] - (int)expected[i]));
        }
        check(revisit_worst <= 2 && r->clip_array.count == 0,
              "revisiting an uncovered region must restore cached pixels while the worker is blocked");
        fprintf(stdout, "Canvas raster cache blocked-worker revisit: %d LSB\n", revisit_worst);
        latest = worker->requested_generation;
        SDL_SetAtomicInt(&worker->hold, 0);
        check(wait(&worker->completed, latest), "revisit gap preview must finish");
        frame();
        GLuint old_preview = worker->preview;
        view->pan_center.x += 4 * view->screen_size.w * view->scale;
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "new gap preview must finish");
        frame();
        bool retained_preview = false;
        for ( CanvasRasterPreview& raster : worker->history ) {
            retained_preview |= raster.texture == old_preview && raster.preview;
        }
        check(old_preview && retained_preview, "replaced low-resolution coverage must be retained too");
        GLuint gap_cached = worker->preview;
        CanvasView gap_texture_view = worker->preview_view, gap_camera = *view;
        view->pan_center.x += 2 * view->screen_size.w * view->scale;
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "another gap preview must finish before revisit");
        frame();
        SDL_SetAtomicInt(&worker->hold, 1);
        *view = gap_camera;
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        compare_view_texture(gap_cached, gap_texture_view, "retained gap coverage while worker blocked");
        for ( int transform = 0; transform < 3; ++transform ) {
            *view = cached_view;
            view->pan_center.x += view->scale * view->screen_size.w / 2;
            if ( transform == 0 ) { view->angle += 0.37f; }
            if ( transform == 1 ) { view->flipped = !view->flipped; }
            if ( transform == 2 ) { view->scale *= 2; }
            gpu_update_canvas(r, milton->canvas, view);
            frame();
            read(actual);
            glClearColor(r->background_color.r, r->background_color.g, r->background_color.b, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            for ( int quality = 0; quality < 2; ++quality ) {
                for ( CanvasRasterPreview& raster : worker->history ) {
                    if ( raster.preview == (quality == 0) ) { gpu_draw_view_texture(r, raster.texture, raster.view); }
                }
                if ( quality == 0 && worker->preview ) { gpu_draw_view_texture(r, worker->preview, worker->preview_view); }
            }
            gpu_draw_view_texture(r, r->tiles->navigation_texture, r->tiles->navigation_view);
            read(expected);
            check(memcmp(actual, expected, frame_bytes) == 0,
                  "coverage culling must match drawing all cached rasters across rotation, flip, and zoom");
        }
        u64 smaller_budget = worker->history_bytes - 1;
        i64 old_count = worker->history.count;
        i64 oldest = 0;
        for ( i64 i = 1; i < old_count; ++i ) {
            if ( worker->history[i].touched < worker->history[oldest].touched ) { oldest = i; }
        }
        GLuint evicted = worker->history[oldest].texture;
        gpu_set_navigation_cache_budget(r, smaller_budget);
        check(worker->history_bytes <= smaller_budget && worker->history.count < old_count && !glIsTexture(evicted),
              "lowering the VRAM target must immediately free the least-recently-used retained texture");
        check(worker->history.count > 0, "edit invalidation must start with populated raster history");
        float cache_alpha = milton->canvas->root_layer->alpha;
        milton->canvas->root_layer->alpha *= 0.5f;
        frame();
        check(worker->history.count == 0 && worker->history_bytes == 0,
              "artwork edits must discard all flattened raster history");
        SDL_SetAtomicInt(&worker->hold, 0);
        milton->canvas->root_layer->alpha = cache_alpha;
        *view = cached_view;
        r->flags = RenderBackendFlags_NONE;
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "accurate drawing view must resume after cache tests");
        frame();
        view->pan_center.x += 2 * view->screen_size.w * view->scale;
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "background invalidation must start with another rendered region");
        frame();
        check(worker->history.count > 0, "background invalidation must start with populated raster history");
        view->background_color = {0.12f, 0.23f, 0.34f};
        gpu_update_background(r, view->background_color);
        r->flags = RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_CANVAS_TRANSFORMING;
        frame();
        check(worker->history.count == 0 && !r->tiles->navigation_valid,
              "changing the canvas background must invalidate opaque raster snapshots");
        *view = cached_view;
        gpu_update_background(r, view->background_color);
        gpu_update_canvas(r, milton->canvas, view);
        r->flags = RenderBackendFlags_NONE;
        SDL_SetAtomicInt(&worker->disable_peripheral, 0);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "full quality must resume after changing the background");
        frame();

        gpu_set_navigation_cache_budget(r, 8 * frame_bytes);
        check(wait(&worker->peripheral_completed, latest), "idle worker must generate near and whole-canvas coverage");
        frame();
        int peripheral_count = 0;
        CanvasRasterPreview whole = {};
        for ( CanvasRasterPreview& raster : worker->history ) {
            peripheral_count += raster.peripheral != 0;
            if ( raster.peripheral == 2 ) { whole = raster; }
        }
        check(peripheral_count == 2 && whole.texture && worker->history_bytes <= r->navigation_cache_budget,
              "both peripheral levels must stay within the configured cache budget");
        for ( i64 i = worker->history.count; i-- > 0; ) {
            if ( worker->history[i].peripheral != 2 ) { canvas_raster_remove(worker, i); }
        }
        SDL_SetAtomicInt(&worker->hold, 1);
        SDL_SetAtomicInt(&worker->disable_peripheral, 1);
        *view = whole.view;
        gpu_resize(r, view);
        gpu_update_canvas(r, milton->canvas, view);
        r->tiles->navigation_valid = r->tiles->capture_ready = false;
        r->flags = RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_CANVAS_TRANSFORMING;
        frame();
        compare_view_texture(whole.texture, whole.view, "idle whole-canvas coverage while worker blocked");
        int ink_pixels = 0;
        for ( size_t i = 0; i < (size_t)r->width * r->height * 4; i += 4 ) {
            ink_pixels += abs((int)actual[i] - (int)(255 * view->background_color.r)) > 4
                          || abs((int)actual[i + 1] - (int)(255 * view->background_color.g)) > 4
                          || abs((int)actual[i + 2] - (int)(255 * view->background_color.b)) > 4;
        }
        check(ink_pixels > 0, "idle overview must contain actual artwork, not just background");
        SDL_SetAtomicInt(&worker->hold, 0);
        *view = cached_view;
        view->scale *= 64;
        gpu_resize(r, view);
        gpu_update_canvas(r, milton->canvas, view);
        SDL_SetAtomicInt(&worker->single_tile_batches, 1);
        SDL_SetAtomicInt(&worker->hold_after_partial, 1);
        r->flags = RenderBackendFlags_NONE;
        r->disable_display_transitions = false;
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->partial_completed, latest), "native tile coverage must publish before the whole view finishes");
        frame();
        check(worker->refinement && !r->tiles->display_ready && !r->tiles->display_fading
              && SDL_GetAtomicInt(&worker->completed) != latest && r->clip_array.count == 0,
              "completed tiles must display immediately over raster previews without foreground replay or a whole-view fade");
        check(gpu_canvas_rendering(r), "render activity must remain visible through partial tile completion");
        render_reference(false);
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->tiles->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, worker->refinement, 0);
        glReadPixels(0, 0, r->width, r->height, GL_RGBA, GL_UNSIGNED_BYTE, actual);
        int opaque = 0, transparent = 0, partial_worst = 0;
        for ( size_t i = 0; i < (size_t)r->width * r->height * 4; i += 4 ) {
            transparent += actual[i + 3] == 0;
            if ( actual[i + 3] == 255 ) {
                ++opaque;
                for ( int channel = 0; channel < 4; ++channel ) {
                    partial_worst = max(partial_worst, abs((int)actual[i + channel] - (int)expected[i + channel]));
                }
            }
        }
        check(opaque > 0 && transparent > 0 && partial_worst <= 2,
              "partial native frames must match full-quality pixels and leave unfinished regions transparent");
        fprintf(stdout, "Progressive tiles: %d completed pixels, %d preview pixels, %d LSB\n",
                opaque, transparent, partial_worst);
        CanvasView partial_view = *view;
        view->pan_center.x += view->scale * view->screen_size.w;
        gpu_update_canvas(r, milton->canvas, view);
        r->flags = RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_CANVAS_TRANSFORMING;
        frame();
        check(!worker->refinement && !r->tiles->display_fading && r->clip_array.count == 0,
              "new navigation must immediately discard old-view partial coverage without waiting for the worker");
        *view = partial_view;
        gpu_update_canvas(r, milton->canvas, view);
        r->flags = RenderBackendFlags_NONE;
        SDL_SetAtomicInt(&worker->single_tile_batches, 0);
        frame();
        latest = worker->requested_generation;
        SDL_SetAtomicInt(&worker->hold, 0);
        check(wait(&worker->completed, latest), "progressive native reconstruction must finish");
        frame();
        check(!worker->refinement && !r->tiles->display_fading,
              "accurate completion must retire partial coverage without adding a fade");
        r->disable_display_transitions = true;
        compare(false, "completed progressive tiles");
        *view = cached_view;
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "drawing view must restore after progressive tests");
        frame();

        {
            CanvasView original_view = *view;
            static glDrawElementsProc* original_draw;
            static CanvasWorker* hooked_worker;
            static SDL_AtomicInt hook_generation, hook_entered, hook_release, hook_draws;
            original_draw = glDrawElements;
            hooked_worker = worker;
            SDL_SetAtomicInt(&hook_generation, -1);
            SDL_SetAtomicInt(&hook_entered, 0);
            SDL_SetAtomicInt(&hook_release, 0);
            SDL_SetAtomicInt(&hook_draws, 0);
            glDrawElements = [](GLenum mode, GLsizei count, GLenum type, const void* indices) {
                if ( (int)SDL_GetCurrentThreadID() == SDL_GetAtomicInt(&hooked_worker->render_thread)
                     && SDL_GetAtomicInt(&hook_generation) == SDL_GetAtomicInt(&hooked_worker->entered) ) {
                    SDL_AddAtomicInt(&hook_draws, 1);
                    SDL_SetAtomicInt(&hook_entered, 1);
                    while ( !SDL_GetAtomicInt(&hook_release) ) { SDL_Delay(1); }
                }
                original_draw(mode, count, type, indices);
            };
            SDL_SetAtomicInt(&worker->disable_peripheral, 0);
            view->pan_center.x += view->scale;
            gpu_update_canvas(r, milton->canvas, view);
            frame();
            int idle_generation = worker->requested_generation;
            check(wait(&worker->completed, idle_generation), "worker must finish before cancellation test");
            SDL_SetAtomicInt(&hook_generation, idle_generation);
            bool entered_preview = wait(&hook_entered, 1);
            check(entered_preview, "idle preview must enter the controlled draw");
            view->pan_center.x += view->scale;
            gpu_update_canvas(r, milton->canvas, view);
            frame();
            latest = worker->requested_generation;
            SDL_SetAtomicInt(&worker->disable_peripheral, 1);
            SDL_SetAtomicInt(&hook_release, 1);
            check(wait(&worker->completed, latest), "new work must finish after cancelling idle preview");
            check(!entered_preview || SDL_GetAtomicInt(&hook_draws) <= 3,
                  "obsolete idle preview must stop without replaying the remaining strokes");
            glDrawElements = original_draw;
            *view = original_view;
            gpu_update_canvas(r, milton->canvas, view);
            frame();
            latest = worker->requested_generation;
            check(wait(&worker->completed, latest), "drawing view must restore after preview cancellation");
            frame();
        }

        Stroke* working = &milton->working_stroke;
        Stroke saved_working = *working;
        i32 saved_stroke_id = milton->canvas->stroke_id_count;
        Layer* drawing_layer = milton->canvas->root_layer;
        const u32 drawing_flags[] = {0, StrokeFlag_ERASER, StrokeFlag_BLUR};
        const char* drawing_labels[] = {"drawing pen", "drawing eraser", "drawing blur"};
        for ( int tool = 0; tool < array_count(drawing_flags); ++tool ) {
            frame();
            read(expected);
            SDL_SetAtomicInt(&worker->hold, 1);
            working->layer_id = drawing_layer->id;
            working->num_points = 2;
            working->flags = drawing_flags[tool];
            working->brush = default_brush();
            working->brush.radius = 24 * view->scale;
            working->brush.alpha = 0.7f;
            working->brush.color = to_premultiplied(v3f{0.25f, 0.45f, 0.75f}, 0.7f);
            working->points[0] = raster_to_canvas(view, v2l{240, 240});
            working->points[1] = raster_to_canvas(view, v2l{280, 280});
            working->pressures[0] = working->pressures[1] = 1;
            working->bounding_rect = bounding_box_for_stroke(working);
            frame();
            int drawing = worker->requested_generation;
            check(wait(&worker->entered, drawing), "worker must receive the initial drawing snapshot");
            read(actual);
            check(r->tiles->display_ready && !r->tiles->display_preview
                  && memcmp(actual, expected, (size_t)r->width * r->height * 4) == 0,
                  "starting a stroke must retain rendered paint while the worker is blocked");
            if ( tool == 0 ) {
                Eyedropper sample = {};
                Eyedropper* saved_eyedropper = milton->eyedropper;
                milton->eyedropper = &sample;
                int request = worker->requested_generation;
                u64 began = SDL_GetPerformanceCounter();
                eyedropper_init(milton);
                double elapsed = canvas_profile_elapsed(began);
                bool matches = sample.buffer && sample.sample_view.screen_size == view->screen_size;
                size_t row_bytes = (size_t)r->width * 4;
                for ( int y = 0; matches && y < r->height; ++y ) {
                   matches = memcmp(sample.buffer + y * row_bytes,
                                    expected + (r->height - 1 - y) * row_bytes, row_bytes) == 0;
                }
                check(matches && worker->requested_generation == request && SDL_GetAtomicInt(&worker->hold),
                     "picking while rendering must copy the last completed frame, not replay the pending stroke");
                check(elapsed < 50, "starting cached color picking must not wait for reconstruction");
                fprintf(stdout, "Cached eyedropper start with blocked renderer: %.2f ms\n", elapsed);
                eyedropper_deinit(&sample);
                milton->eyedropper = saved_eyedropper;
            }
            check(worker->history.count == 0, "new paint must invalidate cached peripheral artwork");
            working->pressures[1] = 0.6f;
            frame();
            latest = worker->requested_generation;
            check(latest != drawing && SDL_GetAtomicInt(&worker->minimum_generation) <= drawing,
                  "new stroke samples must queue latest work without cancelling in-flight drawing");
            SDL_SetAtomicInt(&worker->hold_after_completion, 1);
            SDL_SetAtomicInt(&worker->hold, 0);
            check(wait(&worker->entered, latest) && SDL_GetAtomicInt(&worker->completed) == drawing,
                  "in-flight drawing must finish before the next queued snapshot begins");
            frame();
            check(r->tiles->display_ready && !r->tiles->display_preview && worker->front_generation == drawing,
                  "completed drawing progress must display even while newer samples are pending");
            SDL_SetAtomicInt(&worker->hold, 0);
            check(wait(&worker->completed, latest), "latest drawing samples must complete");
            frame();
            compare(false, drawing_labels[tool]);

            frame();
            read(expected);
            SDL_SetAtomicInt(&worker->hold, 1);
            working->points[1].x += 4 * view->scale;
            working->bounding_rect = bounding_box_for_stroke(working);
            frame();
            drawing = worker->requested_generation;
            check(wait(&worker->entered, drawing), "worker must receive the final drawing snapshot");
            Stroke committed = {};
            copy_stroke(&milton->canvas->arena, view, working, &committed);
            committed.id = milton->canvas->stroke_id_count++;
            layer::layer_push_stroke(drawing_layer, committed);
            reset_working_stroke(milton);
            frame();
            latest = worker->requested_generation;
            read(actual);
            check(r->tiles->display_ready && !r->tiles->display_preview
                  && SDL_GetAtomicInt(&worker->minimum_generation) <= drawing
                  && memcmp(actual, expected, (size_t)r->width * r->height * 4) == 0,
                  "committing a stroke must retain rendered paint and in-flight progress");
            SDL_SetAtomicInt(&worker->hold, 0);
            check(wait(&worker->completed, latest), "committed drawing must finish");
            frame();
            compare(false, "committed drawing");
        }
        {
            i64 saved_scale = view->scale;
            view->scale += view->scale / 8;
            gpu_update_canvas(r, milton->canvas, view);
            working->layer_id = drawing_layer->id;
            working->num_points = 2;
            working->flags = 0;
            working->brush = default_brush();
            working->brush.shape = BrushShape_BRISTLE;
            working->brush.radius = 24 * view->scale;
            working->bristles = &DEFAULT_BRISTLES;
            working->points[0] = raster_to_canvas(view, v2l{240, 240});
            working->points[1] = raster_to_canvas(view, v2l{280, 280});
            working->pressures[0] = working->pressures[1] = 1;
            check(canvas_worker_has_bristles(milton->canvas->root_layer, working),
                  "visible working bristles must use native replay");
            drawing_layer->flags &= ~LayerFlags_VISIBLE;
            check(!canvas_worker_has_bristles(milton->canvas->root_layer, working),
                  "hidden bristles must not affect the worker route");
            drawing_layer->flags |= LayerFlags_VISIBLE;
            for ( int update = 0; update < 2; ++update ) {
                working->points[1].x += view->scale;
                working->bounding_rect = bounding_box_for_stroke(working);
                frame();
                latest = worker->requested_generation;
                check(wait(&worker->completed, latest), "bristle worker drawing must complete");
                if ( update == 1 ) {
                    check(worker->profile.replay_hits == 1,
                          "bristle drawing must reuse its completed background");
                }
                frame();
                read(actual);
                r->replay_valid = false;
                clip(ClipFlags_JUST_CLIP);
                gpu_render_canvas(r, 0, 0, r->width, r->height, 1, false);
                read(expected);
                int worst = 0;
                for ( size_t i = 0; i < (size_t)r->width * r->height * 4; ++i ) {
                    worst = max(worst, abs((int)actual[i] - (int)expected[i]));
                }
                check(worst <= 2, "bristle worker output must match native-resolution replay");
            }
            Stroke committed = {};
            copy_stroke(&milton->canvas->arena, view, working, &committed);
            committed.id = milton->canvas->stroke_id_count++;
            layer::layer_push_stroke(drawing_layer, committed);
            reset_working_stroke(milton);
            check(canvas_worker_has_bristles(milton->canvas->root_layer, working),
                  "visible committed bristles must use native replay");
            frame();
            latest = worker->requested_generation;
            check(wait(&worker->completed, latest), "committed bristle worker rendering must complete");
            frame();
            read(actual);
            r->replay_valid = false;
            clip(ClipFlags_JUST_CLIP);
            gpu_render_canvas(r, 0, 0, r->width, r->height, 1, false);
            read(expected);
            int worst = 0;
            for ( size_t i = 0; i < (size_t)r->width * r->height * 4; ++i ) {
                worst = max(worst, abs((int)actual[i] - (int)expected[i]));
            }
            check(worst <= 2, "committed bristles must retain native-resolution rendering");

            test_selection_drag(milton,drawing_layer,frame,read,wait,check,actual,expected);

            // A single worker snapshot can contain several commits or undos.
            // Compare the rewind to the independent full replay above.
            u64 saved_budget = r->stroke_budget;
            for ( int attempt = 0; attempt < 2; ++attempt ) {
                for ( int i = 0; i < 2; ++i ) {
                    Stroke extra = {};
                    copy_stroke(&milton->canvas->arena, view, &committed, &extra);
                    extra.id = milton->canvas->stroke_id_count++;
                    for ( int j = 0; j < extra.num_points; ++j ) { extra.points[j].x += (i+1) * 32 * view->scale; }
                    extra.bounding_rect = bounding_box_for_stroke(&extra);
                    layer::layer_push_stroke(drawing_layer, extra);
                }
                frame();
                check(wait(&worker->completed, worker->requested_generation), "multiple commits must finish");
                frame();
                if ( attempt ) { r->stroke_budget = 1; }
                for ( int i = 0; i < 2; ++i ) {
                    Stroke extra = pop(&drawing_layer->strokes);
                    gpu_free_strokes(&extra, 1, r);
                }
                frame();
                check(wait(&worker->completed, worker->requested_generation), "multiple undos must finish");
                check(worker->profile.replay_hits == (attempt ? 0 : 1),
                      "multiple undos should reuse replay unless the buffer was evicted");
                frame();
                read(actual);
                worst = 0;
                for ( size_t i = 0; i < (size_t)r->width * r->height * 4; ++i ) {
                    worst = max(worst, abs((int)actual[i] - (int)expected[i]));
                }
                check(worst <= 2, "multiple undos must match full replay");
            }
            r->stroke_budget = saved_budget;

            view->scale *= 2;
            gpu_update_canvas(r, milton->canvas, view);
            SDL_SetAtomicInt(&worker->single_tile_batches, 1);
            SDL_SetAtomicInt(&worker->hold, 1);
            frame();
            int cold = worker->requested_generation;
            check(wait(&worker->entered, cold), "worker must receive the cold bristle view");
            SDL_SetAtomicInt(&worker->hold_after_partial, 1);
            SDL_SetAtomicInt(&worker->hold, 0);
            check(wait(&worker->partial_completed, cold), "cold bristles must publish a progressive frame");
            canvas_raster_trim(worker, 0);
            r->tiles->navigation_valid = false;
            frame();
            check(worker->preview && !r->tiles->display_ready && r->clip_array.count == 0
                  && SDL_GetAtomicInt(&worker->completed) != cold,
                  "cold bristle progress must display without replaying on the input thread");
            if ( worker->preview ) {
                compare_view_texture(worker->preview, worker->preview_view, "progressive bristle preview");
            }
            working->layer_id = drawing_layer->id;
            working->num_points = 2;
            working->flags = 0;
            working->brush = committed.brush;
            working->bristles = &DEFAULT_BRISTLES;
            working->points[0] = raster_to_canvas(view, v2l{240, 240});
            working->points[1] = raster_to_canvas(view, v2l{280, 280});
            working->pressures[0] = working->pressures[1] = 1;
            working->bounding_rect = bounding_box_for_stroke(working);
            frame();
            latest = worker->requested_generation;
            check(latest != cold && SDL_GetAtomicInt(&worker->hold),
                  "new drawing must queue while the progressive replay is paused");
            SDL_SetAtomicInt(&worker->single_tile_batches, 0);
            SDL_SetAtomicInt(&worker->hold, 0);
            check(wait(&worker->completed, latest), "cold bristles must converge on the latest drawing");
            frame();
            read(actual);
            r->replay_valid = false;
            clip(ClipFlags_JUST_CLIP);
            gpu_render_canvas(r, 0, 0, r->width, r->height, 1, false);
            read(expected);
            worst = 0;
            for ( size_t i = 0; i < (size_t)r->width * r->height * 4; ++i ) {
                worst = max(worst, abs((int)actual[i] - (int)expected[i]));
            }
            check(worst <= 2, "progressive bristles must finish with exact native-resolution pixels");
            reset_working_stroke(milton);
            // Force one stroke per budgeted pass on a fresh camera. The
            // visible blur should trigger one preview and one final replay.
            SDL_SetAtomicInt(&worker->single_tile_batches, 1);
            view->scale = saved_scale;
            gpu_update_canvas(r, milton->canvas, view);
            frame();
            latest = worker->requested_generation;
            check(wait(&worker->completed, latest), "filtered bristle replay must finish");
            check(worker->profile.batches <= 2 && worker->profile.blur_runs > 0,
                  "filtered bristles must not replay filters for every geometry batch");
            SDL_SetAtomicInt(&worker->single_tile_batches, 0);
            frame();
            Stroke removed = pop(&drawing_layer->strokes);
            gpu_free_strokes(&removed, 1, r);
            view->scale = saved_scale;
            gpu_update_canvas(r, milton->canvas, view);
            frame();
            latest = worker->requested_generation;
            check(wait(&worker->completed, latest), "worker must restore the non-bristle scene");
            frame();
        }
        frame();
        read(expected);
        SDL_SetAtomicInt(&worker->hold, 1);
        Stroke tap = {};
        copy_stroke(&milton->canvas->arena, view,
                    get(&drawing_layer->strokes, drawing_layer->strokes.count - 1), &tap);
        tap.id = milton->canvas->stroke_id_count++;
        layer::layer_push_stroke(drawing_layer, tap);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->entered, latest), "worker must receive a stroke committed between frames");
        read(actual);
        check(r->tiles->display_ready && !r->tiles->display_preview
              && memcmp(actual, expected, (size_t)r->width * r->height * 4) == 0,
              "a stroke committed between frames must not switch to preview");
        SDL_SetAtomicInt(&worker->hold, 0);
        check(wait(&worker->completed, latest), "stroke committed between frames must finish");
        frame();
        compare(false, "stroke committed between frames");
        SDL_SetAtomicInt(&worker->reference_only, 1);
        SDL_SetAtomicInt(&worker->disable_peripheral, 0);
        view->angle += 0.0001f;
        gpu_update_canvas(r, milton->canvas, view);
        frame();
        latest = worker->requested_generation;
        check(wait(&worker->completed, latest), "reference replay must warm before idle coverage");
        frame();
        check(wait(&worker->peripheral_completed, latest), "idle coverage must also run after reference replay");
        frame();
        SDL_SetAtomicInt(&worker->disable_peripheral, 1);
        for ( int tool = 0; tool < array_count(drawing_flags); ++tool ) {
            for ( int update = 0; update < 2; ++update ) {
                working->num_points = 2;
                working->flags = drawing_flags[tool];
                working->points[0] = raster_to_canvas(view, v2l{240, 240});
                working->points[1] = raster_to_canvas(view, v2l{280, 280});
                working->pressures[0] = 1;
                working->pressures[1] = 0.8f - update * 0.2f;
                working->bounding_rect = bounding_box_for_stroke(working);
                frame();
                latest = worker->requested_generation;
                check(wait(&worker->completed, latest), "reference-path drawing must complete");
                if ( tool == 0 && update == 0 ) {
                    check(worker->profile.replay_hits == 1, "idle peripheral rendering must preserve the main replay prefix");
                }
                if ( update != 0 ) {
                    fprintf(stdout, "Canvas worker reference %s: %d replay hits, %d dependent blur passes\n",
                            drawing_labels[tool], worker->profile.replay_hits, worker->profile.blur_runs);
                    check(worker->profile.replay_hits == 1,
                          "same-view worker drawing must reuse its replay prefix");
                }
                frame();
            }
        }
        reset_working_stroke(milton);
        SDL_SetAtomicInt(&worker->reference_only, 0);
        for ( int tool = 0; tool < array_count(drawing_flags) + 1; ++tool ) {
            Stroke removed = pop(&drawing_layer->strokes);
            gpu_free_strokes(&removed, 1, r);
        }
        *working = saved_working;
        milton->canvas->stroke_id_count = saved_stroke_id;

        SDL_SetAtomicInt(&worker->hold, 1);
        gpu_free_strokes(source, 1, r);
        source->points[0] = original_point;
        source->bounding_rect = original_bounds;
        *view = saved_view;
        gpu_resize(r, view);
        gpu_update_canvas(r, milton->canvas, view);
        check(gpu_render_to_buffer(milton, export_after, 2, 224, 280, 96, 96, 1), "export after worker activity");
        check(memcmp(export_before, export_after, export_bytes) == 0,
              "export must remain pixel-identical and independent of pending worker requests");
        gpu_stop_canvas_worker(r);
        check(!r->canvas_worker && SDL_GL_GetCurrentContext() == foreground,
              "shutdown must cancel pending work without losing the UI context");
        check(gpu_start_canvas_worker(r, window), "worker must restart after complete resource cleanup");
        gpu_stop_canvas_worker(r);
    }
    r->flags = saved_render_flags;
    r->disable_display_transitions = saved_transitions;
    gpu_set_navigation_cache_budget(r, saved_navigation_budget);
    free(expected); free(actual);
    fprintf(passed ? stdout : stderr, "Isolated canvas worker: %s\n", passed ? "passed" : "FAILED");
    return passed;
}
