static bool
test_blur_performance(Milton* milton, bool compare_spectral)
{
    const int width = 1920, height = 1080;
    auto* r = milton->renderer;
    auto* view = milton->view;
    view->screen_size = {width, height};
    view->zoom_center = {width / 2, height / 2};
    gpu_resize(r, view);
    gpu_update_canvas(r, milton->canvas, view);
    glViewport(0, 0, width, height);
    Layer* layer = milton->canvas->working_layer;
    auto add = [&](int index, u32 flags) {
        Stroke stroke = {};
        stroke.id = milton->canvas->stroke_id_count++;
        stroke.layer_id = layer->id;
        stroke.num_points = 2;
        stroke.points = arena_alloc_array(&milton->canvas->arena, 2, v2l);
        stroke.pressures = arena_alloc_array(&milton->canvas->arena, 2, f32);
        int y = 180 + (index % 12) * 55;
        stroke.points[0] = raster_to_canvas(view, v2l{400, y});
        stroke.points[1] = raster_to_canvas(view, v2l{1450, y + 100});
        stroke.pressures[0] = stroke.pressures[1] = 1;
        stroke.flags = flags;
        stroke.brush = default_brush();
        stroke.brush.radius = 64 * view->scale;
        stroke.brush.alpha = 0.6f;
        stroke.brush.color = to_premultiplied(v3f{0.2f + 0.04f * index, 0.5f, 0.75f}, 0.6f);
        stroke.brush.pressure_size = 0;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        layer::layer_push_stroke(layer, stroke);
    };
    for ( int i = 0; i < 12; ++i ) { add(i, 0); }
    for ( int i = 0; i < 12; ++i ) { add(i, StrokeFlag_BLUR); }
    if ( compare_spectral ) { return test_spectral_blur_performance(milton, width, height); }
    float background_alpha = 0.0f;
    auto draw = [&](bool uncached = false, bool preview = false) {
        if ( uncached ) { r->replay_valid = false; }
        gpu_clip_strokes_and_update(&milton->root_arena, r, view, view->scale, milton->canvas->root_layer,
                                    &milton->working_stroke, 0, 0, width, height,
                                    preview ? ClipFlags_NAVIGATION_PREVIEW : ClipFlags_JUST_CLIP);
        gpu_render_canvas(r, 0, 0, width, height, background_alpha, preview);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        u8 pixel[4];
        glReadPixels(width / 2, height / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    };
    auto measure = [&](bool uncached, bool preview = false) {
        draw(uncached, preview);
        u64 start = SDL_GetPerformanceCounter();
        for ( int i = 0; i < 8; ++i ) { draw(uncached, preview); }
        return 1000.0 * (SDL_GetPerformanceCounter() - start) / (8 * SDL_GetPerformanceFrequency());
    };
    double blur_ms = measure(true);
    double cached_blur_ms = measure(false);
    Stroke* working = &milton->working_stroke;
    working->layer_id = layer->id;
    working->num_points = 2;
    working->points[0] = raster_to_canvas(view, v2l{700, 500});
    working->points[1] = raster_to_canvas(view, v2l{1250, 570});
    working->pressures[0] = working->pressures[1] = 1;
    working->flags = 0;
    working->brush = default_brush();
    working->brush.radius = 32 * view->scale;
    working->brush.color = to_premultiplied(v3f{0.2f, 0.5f, 0.75f}, 0.6f);
    working->bounding_rect = bounding_box_for_stroke(working);
    double pen_ms = measure(true);
    double cached_pen_ms = measure(false);
    bool passed = r->replay_cache_hit && r->blur_filter_runs == 0;
    fprintf(stdout, "1080p blur replay uncached/cached: %.2f / %.2f ms; ordinary pen uncached/cached: %.2f / %.2f ms\n",
            blur_ms, cached_blur_ms, pen_ms, cached_pen_ms);

    size_t bytes = (size_t)width * height * 4;
    auto* reference = (u8*)mlt_calloc(bytes, 1, "Blur cache test");
    auto* cached = (u8*)mlt_calloc(bytes, 1, "Blur cache test");
    auto read = [&](u8* pixels) { glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels); };
    auto matches_reference = [&]() {
        read(cached);
        draw(true);
        read(reference);
        return memcmp(reference, cached, bytes) == 0;
    };
    passed = passed && matches_reference();
    double start_ms = 0, end_ms = 0;
    for ( int i = 0; i < 3; ++i ) {
        Stroke committed = {};
        copy_stroke(&milton->canvas->arena, view, working, &committed);
        committed.id = milton->canvas->stroke_id_count++;
        layer::layer_push_stroke(layer, committed);
        reset_working_stroke(milton);
        u64 start = SDL_GetPerformanceCounter();
        draw();
        end_ms += 1000.0 * (SDL_GetPerformanceCounter() - start) / SDL_GetPerformanceFrequency();
        passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0 && matches_reference();
        working->num_points = 2;
        working->bounding_rect = bounding_box_for_stroke(working);
        start = SDL_GetPerformanceCounter();
        draw();
        start_ms += 1000.0 * (SDL_GetPerformanceCounter() - start) / SDL_GetPerformanceFrequency();
        passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0 && matches_reference();
    }
    fprintf(stdout, "Stroke start / commit average: %.2f / %.2f ms (no old blur passes)\n", start_ms / 3, end_ms / 3);

    read(reference);
    Stroke* hidden_blur = get(&layer->strokes, 12);
    gpu_free_strokes(hidden_blur, 1, r);
    double preview_ms = measure(true, true);
    read(cached);
    passed = passed && r->blur_filter_runs == 0 && r->opacity_stroke_runs == 0
             && get_render_element(hidden_blur->render_handle)->vbo_stroke == 0
             && r->cook_pending == 0 && gpu_needs_navigation_preview(r)
             && memcmp(reference, cached, bytes) != 0;
    working->flags = StrokeFlag_BLUR;
    u64 working_revision = get_render_element(working->render_handle)->revision;
    draw(true, true);
    passed = passed && get_render_element(working->render_handle)->revision == working_revision
             && r->blur_filter_runs == 0 && r->opacity_stroke_runs == 0;
    working->flags = 0;
    r->flags |= RenderBackendFlags_NAVIGATION_PREVIEW;
    draw(true);
    read(cached);
    passed = passed && r->blur_filter_runs > 0 && r->opacity_stroke_runs > 0
             && get_render_element(hidden_blur->render_handle)->vbo_stroke != 0
             && memcmp(reference, cached, bytes) == 0;
    r->flags &= ~RenderBackendFlags_NAVIGATION_PREVIEW;
    fprintf(stdout, "Navigation preview: %.2f ms; no blur masks or hidden blur uploads; full quality restored pixel-for-pixel\n", preview_ms);
    working->num_points = 0;
    draw();
    draw();
    passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0 && matches_reference();
    working->num_points = 2;
    draw();
    passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0;
    working->points[1].y += view->scale * 8;
    working->bounding_rect = bounding_box_for_stroke(working);
    draw();
    passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0 && matches_reference();
    working->flags = StrokeFlag_BLUR;
    draw();
    passed = passed && r->replay_cache_hit && r->blur_filter_runs == 1 && matches_reference();
    working->flags = 0;
    working->brush.color = to_premultiplied(v3f{0.24f, 0.5f, 0.75f}, 0.6f);
    draw();
    passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0 && matches_reference();

    Stroke removed = pop(&layer->strokes);
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    push(&layer->strokes, removed);
    draw();
    passed = passed && r->replay_cache_hit && matches_reference();
    Stroke* changed = get(&layer->strokes, 0);
    gpu_free_strokes(changed, 1, r);
    changed->brush.color = to_premultiplied(v3f{0.8f, 0.1f, 0.2f}, 0.6f);
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    view->pan_center.x += 8 * view->scale;
    view->angle = 0.1f;
    view->flipped = 1;
    gpu_update_canvas(r, milton->canvas, view);
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    gpu_update_background(r, v3f{0.5f, 0.4f, 0.3f});
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    layer->flags &= ~LayerFlags_VISIBLE;
    draw();
    passed = passed && !r->replay_cache_hit && !gpu_needs_navigation_preview(r) && matches_reference();
    layer->flags |= LayerFlags_VISIBLE;
    draw();
    passed = passed && gpu_needs_navigation_preview(r) && matches_reference();
    background_alpha = 1.0f;
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    gpu_resize(r, view);
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();

    Layer* lower = layer;
    milton_new_layer(milton);
    layer = milton->canvas->working_layer;
    add(2, 0);
    add(2, StrokeFlag_BLUR);
    working->layer_id = layer->id;
    working->flags = StrokeFlag_ERASER;
    working->brush.alpha = 0.5f;
    draw();
    draw();
    passed = passed && r->replay_cache_hit && matches_reference();
    lower->alpha = 0.4f;
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    LayerEffect effect = {};
    effect.type = LayerEffectType_BLUR;
    effect.enabled = true;
    effect.blur.original_scale = (i32)view->scale;
    effect.blur.kernel_size = 3;
    lower->effects = &effect;
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    effect.blur.kernel_size = 5;
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    // Effects belong to a layer: moving the same effect must invalidate the prefix.
    lower->effects = nullptr;
    layer->effects = &effect;
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    layer->effects = nullptr;

    view->screen_size = {3200, 900};
    view->zoom_center = view->screen_size / 2;
    gpu_resize(r, view);
    gpu_update_canvas(r, milton->canvas, view);
    glViewport(0, 0, 3200, 900);
    gpu_clip_strokes_and_update(&milton->root_arena, r, view, view->scale, milton->canvas->root_layer,
                                working, 0, 0, 3200, 900);
    gpu_render_canvas(r, 0, 0, 3200, 900, background_alpha);
    mlt_free(reference, "Blur cache test");
    mlt_free(cached, "Blur cache test");
    passed = passed && glGetError() == GL_NO_ERROR;
    fprintf(passed ? stdout : stderr, "Blur cache pixels, working pen/eraser, undo/redo, edits, view, background, layers and effects: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_blur_banding(Milton* milton, SDL_Window* window)
{
    CanvasView* view = milton->view;
    Layer* layer = milton->canvas->working_layer;
    const int size = view->screen_size.w;
    auto add = [&](v2l a, v2l b, int radius, int gray, float alpha, u32 flags) {
        Stroke stroke = {};
        stroke.id = milton->canvas->stroke_id_count++;
        stroke.layer_id = layer->id;
        stroke.num_points = 2;
        stroke.points = arena_alloc_array(&milton->canvas->arena, 2, v2l);
        stroke.pressures = arena_alloc_array(&milton->canvas->arena, 2, f32);
        stroke.points[0] = raster_to_canvas(view, a);
        stroke.points[1] = raster_to_canvas(view, b);
        stroke.pressures[0] = stroke.pressures[1] = 1;
        stroke.brush = default_brush();
        stroke.brush.radius = radius * view->scale;
        stroke.brush.alpha = alpha;
        float value = gray / 255.0f;
        stroke.brush.color = to_premultiplied(v3f{value, value, value}, alpha);
        stroke.flags = flags;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        layer::layer_push_stroke(layer, stroke);
    };
    add({40, 160}, {280, 160}, 100, 100, 1, 0);
    add({96, 32}, {96, 288}, 64, 96, 1, 0);
    for ( int i = 0; i < 8; ++i ) {
        add({148 + i * 3, 42}, {172 - i * 3, 278}, 48, 255, 0.75f, StrokeFlag_BLUR);
    }

    constexpr int span = 96, start = 112, y = 160;
    u16 ramp[span * 4] = {};
    auto read = [&](RenderBackend* renderer) {
        glBindFramebufferEXT(GL_FRAMEBUFFER, renderer->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, renderer->canvas_texture, 0);
        glReadPixels(start, y, span, 1, GL_RGBA, GL_UNSIGNED_SHORT, ramp);
        int levels = 0;
        for ( int i = 0; i < span; ++i ) {
            int j = 0;
            while ( j < i && ramp[4 * j] != ramp[4 * i] ) { ++j; }
            levels += j == i;
        }
        return levels;
    };
    auto draw = [&](RenderBackend* renderer) {
        gpu_update_canvas(renderer, milton->canvas, view);
        gpu_clip_strokes_and_update(&milton->root_arena, renderer, view, view->scale, milton->canvas->root_layer,
                                    &milton->working_stroke, 0, 0, size, size);
        gpu_render_canvas(renderer, 0, 0, size, size);
        return read(renderer);
    };
    RenderBackend* standard = milton->renderer;
    const int levels8 = draw(standard);
    gpu_free_strokes(standard, milton->canvas);
    RenderBackend* precise = gpu_allocate_render_backend(&milton->root_arena);
    bool passed = gpu_init(precise, view, NULL, true);
    const int levels16 = passed ? draw(precise) : 0;
    passed = passed && levels8 <= 6 && levels16 >= 24;

    int worker_levels = 0, dithered = 0;
    bool stable_output = false;
    if ( passed && gpu_start_canvas_worker(precise, window) ) {
        CanvasWorker* worker = precise->canvas_worker;
        SDL_AtomicSet(&worker->disable_peripheral, 1);
        u32 started = SDL_GetTicks();
        do {
            gpu_render(precise, 0, 0, size, size);
            if ( precise->tiles && precise->tiles->display_ready ) { break; }
            SDL_Delay(1);
        } while ( precise->canvas_worker && SDL_GetTicks() - started < 5000 );
        if ( precise->tiles && precise->tiles->display_ready ) {
            u8 presented[span * 4], redrawn[span * 4];
            glReadPixels(start, y, span, 1, GL_RGBA, GL_UNSIGNED_BYTE, presented);
            worker_levels = read(precise);
            for ( int i = 0; i < span; ++i ) {
                int nearest = (ramp[4 * i] + 128) / 257;
                dithered += presented[4 * i] != nearest;
            }
            gpu_render(precise, 0, 0, size, size);
            glReadPixels(start, y, span, 1, GL_RGBA, GL_UNSIGNED_BYTE, redrawn);
            stable_output = memcmp(presented, redrawn, sizeof(presented)) == 0;
        }
    }
    gpu_stop_canvas_worker(precise);
    gpu_free_strokes(precise, milton->canvas);
    canvas_worker_release_renderer(precise);
    reset(&layer->strokes);
    standard->replay_valid = false;
    if ( standard->vao ) { glBindVertexArray(standard->vao); }
    passed = passed && worker_levels >= 24 && dithered > 0 && stable_output && glGetError() == GL_NO_ERROR;
    fprintf(passed ? stdout : stderr,
            "Overlapping blur ramp levels: standard %d, high precision %d, worker %d; dithered pixels %d (%s)\n",
            levels8, levels16, worker_levels, dithered, passed ? "stable redraw" : "FAILED");
    return passed;
}

static bool
test_blur(bool benchmark = false, bool high_precision = false, bool compare_spectral = false)
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) {
        fprintf(stderr, "Cannot initialize blur test video: %s\n", SDL_GetError());
        return false;
    }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 320;
    SDL_Window* window = SDL_CreateWindow("Blur test", 0, 0, size, size, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize blur test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    auto* r = milton.renderer;
    CanvasView* view = milton.view;
    view->screen_size = {size, size};
    gui_anchor_picker_top_right(milton.gui, size);
    if ( !gpu_init(r, view, high_precision ? NULL : &milton.gui->picker, high_precision)
         || (high_precision && r->color_format != GL_RGBA16) ) {
        fprintf(stderr, "Cannot initialize blur test renderer\n");
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    gpu_resize(r, view);
    glViewport(0, 0, size, size);
    gpu_update_canvas(r, milton.canvas, view);
    if ( benchmark ) {
        fprintf(stdout, "Blur benchmark (%s precision)\n", high_precision ? "high" : "standard");
        bool passed = test_blur_performance(&milton, compare_spectral);
        gpu_free_strokes(r, milton.canvas);
        gpu_release_data(r);
        arena_free(&milton.root_arena);
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return passed;
    }
    const bool banding = test_blur_banding(&milton, window);
    const bool spectral = test_spectral_blur_gpu(&milton);
    Layer* layer = milton.canvas->working_layer;
    v2l line[] = {raster_to_canvas(view, v2l{100, 160}), raster_to_canvas(view, v2l{220, 160})};
    f32 pressure[] = {1, 1};
    auto add = [&](u32 flags, f32 alpha, v2l* points, f32* pressures,
                   v3f color = v3f{0.25f, 0.5f, 0.75f}, f32 hardness = k_max_hardness,
                   i32 shape = BrushShape_ROUND) {
        Stroke stroke = {};
        stroke.id = milton.canvas->stroke_id_count++;
        stroke.layer_id = layer->id;
        stroke.flags = flags;
        stroke.points = points;
        stroke.pressures = pressures;
        stroke.num_points = 2;
        stroke.brush = default_brush();
        stroke.brush.radius = 16 * view->scale;
        stroke.brush.alpha = alpha;
        stroke.brush.pressure_opacity_min = 0.0f;
        stroke.brush.color = to_premultiplied(color, alpha);
        stroke.brush.hardness = hardness;
        stroke.brush.shape = shape;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        return layer::layer_push_stroke(layer, stroke);
    };
    u8 pixel[4] = {};
    auto alpha_at_center = [&](float background = 0.0f, int offset_y = 0) {
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                    &milton.working_stroke, 0, 0, size, size);
        gpu_render_canvas(r, 0, 0, size, size, background);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(size / 2, size / 2 - offset_y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        return (int)pixel[3];
    };
    {
        auto sample = [&](int offset_y) {
            return alpha_at_center(0.0f, offset_y);
        };
        auto add_blur = [&](float strength, u32 flags = 0, f32* pressures = nullptr) {
            Stroke* stroke = add(StrokeFlag_BLUR | flags, strength, line, pressures ? pressures : pressure);
            stroke->brush.radius = 64 * view->scale;
            stroke->brush.pressure_size = 0;
            stroke->bounding_rect = bounding_box_for_stroke(stroke);
        };
        add(0, 1.0f, line, pressure, v3f{1, 0, 0});
        int outside = sample(20);
        int center = sample(0);
        add_blur(0.0f);
        bool passed = sample(20) == outside && sample(0) == center;
        pop(&layer->strokes);
        f32 low_pressure[] = {0.5f, 0.5f};
        add_blur(1.0f, StrokeFlag_PRESSURE_TO_OPACITY, low_pressure);
        int weak = sample(20);
        pop(&layer->strokes);
        add_blur(1.0f);
        int full = sample(20);
        passed = passed && outside == 0 && weak > outside && full > weak
                 && abs(pixel[0] - pixel[3]) <= 1 && pixel[1] == 0 && pixel[2] == 0
                 && sample(0) < center && sample(80) == 0;
        Stroke undone = pop(&layer->strokes);
        passed = passed && sample(20) == outside;
        milton.current_mode = MiltonMode::BLUR;
        milton.brushes[BrushEnum_BLUR].alpha = 0.75f;
        Brush ramped = milton_get_brush(&milton);
        add_blur(ramped.alpha);
        int at_75_percent = sample(20);
        passed = passed && abs(at_75_percent - full) <= 2;
        pop(&layer->strokes);
        fprintf(passed ? stdout : stderr, "Blur strength: new 75%% / legacy 100%% edge alpha %d / %d\n",
                at_75_percent, full);
        push(&layer->strokes, undone);
        passed = passed && sample(20) == full;
        add_blur(1.0f);
        int repeated = sample(20);
        passed = passed && repeated > full;
        pop(&layer->strokes);
        i64 original_scale = view->scale;
        view->scale /= 2;
        gpu_update_canvas(r, milton.canvas, view);
        int zoomed = sample(40);
        passed = passed && abs(zoomed - full) <= 8;
        view->scale = (i32)original_scale;
        gpu_update_canvas(r, milton.canvas, view);

        milton.persist->mlt_file_path = TO_PATH_STR("TEST_blur.mlt");
        milton_save(&milton);
        milton_load(&milton);
        layer = milton.canvas->working_layer;
        gpu_update_canvas(r, milton.canvas, view);
        passed = passed && sample(20) == full
                 && (get(&layer->strokes, layer->strokes.count - 1)->flags & StrokeFlag_BLUR);

        // Preserve opacity caps layer alpha at max(existing, stroke); colors still mix normally.
        gpu_free_strokes(r, milton.canvas);
        gpu_release_data(r);
        reset(&layer->strokes);
        v2l left[] = {raster_to_canvas(view, v2l{40, 160}), raster_to_canvas(view, v2l{110, 160})};
        v2l right[] = {raster_to_canvas(view, v2l{210, 160}), raster_to_canvas(view, v2l{280, 160})};
        u8 rgba[4] = {};
        auto read = [&](int x, int y) {
            gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                        &milton.working_stroke, 0, 0, size, size);
            gpu_render_canvas(r, 0, 0, size, size, 0.0f);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            glReadPixels(x, size - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
            return (int)rgba[3];
        };
        auto close_to = [](int a, int b) { return abs(a - b) <= 2; };
        add(0, 0.5f, left, pressure);
        add(0, 0.5f, right, pressure);
        int half = read(80, 160);
        add(StrokeFlag_PRESERVE_OPACITY, 0.5f, line, pressure);
        bool preserved = close_to(read(80, 160), half) && close_to(read(105, 160), half)
                         && close_to(read(160, 160), half) && close_to(read(215, 160), half);
        pop(&layer->strokes);
        add(StrokeFlag_PRESERVE_OPACITY, 0.25f, line, pressure);
        preserved = preserved && close_to(read(105, 160), half) && close_to(read(160, 160), 64);
        pop(&layer->strokes);
        add(StrokeFlag_PRESERVE_OPACITY, 0.8f, line, pressure);
        preserved = preserved && close_to(read(105, 160), 204) && close_to(read(160, 160), 204);
        pop(&layer->strokes);
        add(0, 0.5f, line, pressure);
        preserved = preserved && read(105, 160) > half + 40;
        pop(&layer->strokes);
        // Red at 50% over the 50% blue-green stroke keeps 50% alpha with the normal over-blend color.
        add(StrokeFlag_PRESERVE_OPACITY, 0.5f, line, pressure, v3f{1, 0, 0});
        preserved = preserved && close_to(read(105, 160), half)
                    && rgba[0] >= 92 && rgba[0] <= 100 && rgba[1] >= 18 && rgba[1] <= 25 && rgba[2] >= 28 && rgba[2] <= 36;
        // A soft stroke retraced with the same settings keeps its feathered profile.
        reset(&layer->strokes);
        add(StrokeFlag_DISTANCE_TO_OPACITY, 0.5f, line, pressure, v3f{0.25f, 0.5f, 0.75f}, 3.0f);
        int soft_center = read(160, 160), soft_edge = read(160, 170);
        add(StrokeFlag_DISTANCE_TO_OPACITY | StrokeFlag_PRESERVE_OPACITY, 0.5f, line, pressure, v3f{0.25f, 0.5f, 0.75f}, 3.0f);
        preserved = preserved && soft_edge < soft_center && close_to(read(160, 160), soft_center) && close_to(read(160, 170), soft_edge);
        milton.persist->mlt_file_path = TO_PATH_STR("TEST_preserve_opacity.mlt");
        milton_save(&milton);
        milton_load(&milton);
        layer = milton.canvas->working_layer;
        gpu_update_canvas(r, milton.canvas, view);
        preserved = preserved && close_to(read(160, 170), soft_edge)
                    && (get(&layer->strokes, 1)->flags & StrokeFlag_PRESERVE_OPACITY);
        // Opacity smoothing uses the dominant local alpha and leaves the original strokes intact.
        reset(&layer->strokes);
        v2l overlap_left[] = {raster_to_canvas(view, v2l{40, 160}),
                              raster_to_canvas(view, v2l{190, 160})};
        v2l overlap_right[] = {raster_to_canvas(view, v2l{130, 160}),
                               raster_to_canvas(view, v2l{280, 160})};
        add(0, 0.25f, overlap_left, pressure);
        add(0, 0.25f, overlap_right, pressure);
        int single_alpha = read(100, 160);
        int overlap_alpha = read(160, 160);
        Stroke* smooth = add(StrokeFlag_OPACITY_SMOOTH, 1.0f, line, pressure);
        smooth->brush.radius = 64 * view->scale;
        smooth->bounding_rect = bounding_box_for_stroke(smooth);
        int smoothed_alpha = read(160, 160);
        preserved = preserved && overlap_alpha > single_alpha
                 && smoothed_alpha < overlap_alpha && smoothed_alpha >= single_alpha - 3
                 && layer->strokes.count == 3;
        milton.persist->mlt_file_path = TO_PATH_STR("TEST_opacity_smoothing.mlt");
        milton_save(&milton);
        milton_load(&milton);
        layer = milton.canvas->working_layer;
        gpu_update_canvas(r, milton.canvas, view);
        preserved = preserved && close_to(read(160, 160), smoothed_alpha)
                 && (get(&layer->strokes, 2)->flags & StrokeFlag_OPACITY_SMOOTH);
        if ( !preserved ) { fprintf(stderr, "Preserve opacity rendering failed\n"); }
        passed = passed && preserved;
        // A blur on an empty upper layer must not sample the paint below.
        int lower_edge = sample(20);
        milton_new_layer(&milton);
        layer = milton.canvas->working_layer;
        add_blur(1.0f);
        passed = passed && sample(20) == lower_edge;
        GLenum error = glGetError();
        passed = passed && error == GL_NO_ERROR;
        fprintf(passed ? stdout : stderr,
                "Blur: base/half/full/repeated edge alpha %d/%d/%d/%d; replay, pressure, transparent red, layers, preserve opacity: %s (GL 0x%x)\n",
                outside, weak, full, repeated, passed ? "passed" : "FAILED", error);
        gpu_free_strokes(r, milton.canvas);
        gpu_release_data(r);
        arena_free(&milton.root_arena);
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return passed && banding && spectral;
    }
}

static bool
test_blur_continuous()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 320;
    SDL_Window* window = SDL_CreateWindow("Continuous blur test", 0, 0, size, size, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize continuous blur test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    CanvasView* view = milton.view;
    RenderBackend* r = milton.renderer;
    bool passed = gpu_init(r, view, &milton.gui->picker);
    if ( passed ) {
        gpu_resize(r, view);
        gpu_update_canvas(r, milton.canvas, view);
        gpu_update_brush_outline(r, -100, -100, -1);
        glViewport(0, 0, size, size);
        passed = gpu_start_canvas_worker(r, window);
        Layer* layer = milton.canvas->working_layer;
        // Continuous blur: lingering commits repeat dabs that undo and redo with their stroke.
        PlatformState platform = {};
        platform.window = window;
        platform.width = platform.height = size;
        platform.is_pointer_down = true;
        milton.platform = &platform;
        milton.flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
        milton.mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = false;
        milton.current_mode = MiltonMode::BLUR;
        milton.settings->blur_spectral_mixing = 1;
        milton.settings->blur_continuous = 1;
        milton.settings->blur_continuous_rate = 10.0f;
        milton_update_brushes(&milton);
        auto frame = [&](v2l point, int flags, bool sample_point) {
            MiltonInput input = {};
            input.mode_to_set = MiltonMode::MODE_COUNT;
            input.flags = flags | MiltonInputFlags_IMGUI_GRABBED_INPUT;
            input.input_count = sample_point ? 1 : 0;
            input.points[0] = point;
            input.pressures[0] = NO_PRESSURE_INFO;
            if ( sample_point ) { platform.pointer = {(i32)point.x, (i32)point.y}; }
            milton_update_and_render(&milton, &input);
        };
        i64 strokes_before = layer->strokes.count;
        i64 history_before = milton.canvas->history.count;
        frame({160, 160}, 0, true);
        frame({160, 160}, 0, true);
        u32 due = milton.blur_repeat_due_ms;
        bool held = milton.working_stroke.num_points > 0 && due != 0 && platform.wake_after_ms > 0
                 && (milton.working_stroke.flags & StrokeFlag_SPECTRAL_BLUR);
        blur_continuous_tick(&milton, due);
        blur_continuous_tick(&milton, due + 100);
        held = held && layer->strokes.count == strokes_before + 2
               && milton.canvas->history[history_before].type == HistoryElement_STROKE_ADD
               && milton.canvas->history[history_before + 1].type == HistoryElement_STROKE_ADD_JOINED;
        Stroke* ws = &milton.working_stroke;
        ws->points[ws->num_points - 1] = raster_to_canvas(view, v2l{260, 160});
        blur_continuous_tick(&milton, due + 200);
        bool moving_skipped = layer->strokes.count == strokes_before + 2;
        platform.is_pointer_down = false;
        frame({}, MiltonInputFlags_END_STROKE, false);
        held = held && moving_skipped && layer->strokes.count == strokes_before + 3
               && peek(&milton.canvas->history)->type == HistoryElement_STROKE_ADD_JOINED
               && milton.blur_repeat_count == 0 && milton.working_stroke.num_points == 0;
        frame({}, MiltonInputFlags_UNDO, false);
        held = held && layer->strokes.count == strokes_before && milton.canvas->history.count == history_before;
        frame({}, MiltonInputFlags_REDO, false);
        held = held && layer->strokes.count == strokes_before + 3
               && milton.canvas->history.count == history_before + 3 && milton.canvas->redo_stack.count == 0;
        for ( i64 i = strokes_before; i < layer->strokes.count; ++i ) {
            held = held && (get(&layer->strokes, i)->flags & StrokeFlag_SPECTRAL_BLUR);
        }
        milton.settings->blur_continuous = 0;
        milton.platform = NULL;
        if ( !held ) { fprintf(stderr, "Continuous blur repeats/undo FAILED\n"); }
        passed = passed && held;
    }
    fprintf(passed ? stdout : stderr, "Continuous blur repeats and grouped undo: %s\n", passed ? "passed" : "FAILED");
    gpu_stop_canvas_worker(r);
    gpu_free_strokes(r, milton.canvas);
    canvas_worker_release_renderer(r);
    arena_free(&milton.root_arena);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

static bool
test_tilt_stroke()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 320;
    SDL_Window* window = SDL_CreateWindow("Tilt test", 0, 0, size, size, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize tilt test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    CanvasView* view = milton.view;
    RenderBackend* r = milton.renderer;
    if ( !gpu_init(r, view, &milton.gui->picker) ) {
        fprintf(stderr, "Cannot initialize tilt test renderer\n");
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    gpu_resize(r, view);
    glViewport(0, 0, size, size);
    gpu_update_canvas(r, milton.canvas, view);
    Brush* brush = &milton.brushes[BrushEnum_PEN];
    brush->shape = BrushShape_RECTANGLE;
    brush->shape_aspect = 0.2f;
    brush->tilt_angle = 1;
    brush->shape_angle = 0;
    brush->radius = 18 * view->scale;
    brush->pressure_size = 0;
    brush->alpha = 1;
    brush->color = to_premultiplied(v3f{1, 0, 0}, 1);
    milton.flags &= ~MiltonStateFlags_BRUSH_SMOOTHING;

    // Synthetic tablet packets exercise the same path as live tilt input.
    milton.settings->tilt_smoothing_percent = 100;
    auto sample = [&](int x, f32 angle, bool valid = true) {
        MiltonInput packet = {};
        packet.input_count = 1;
        packet.points[0] = {x, 64};
        packet.pressures[0] = 1;
        packet.tilt_valid[0] = valid;
        packet.tilt_angles[0] = angle - 90.0f;
        milton_stroke_input(&milton, &packet);
        const Stroke& stroke = milton.working_stroke;
        return stroke.angles[stroke.num_points - 1];
    };
    sample(20, 0, false);
    const f32 initial = sample(21, 20);
    const f32 unchanged = sample(22, 0, false);
    f32 jitter = 0;
    for ( int i = 0; i < 16; ++i ) {
        jitter = max(jitter, fabsf(sample(23 + i, 20 + (i % 2 ? -2 : 2)) - initial));
    }
    f32 angle = sample(39, 80);
    const f32 target = brush_canvas_angle(view, 80);
    bool smoothing_passed = initial == brush_canvas_angle(view, 20) && unchanged == initial
                            && jitter < 0.005f && angle > initial && angle < initial + 0.1f;
    for ( int i = 0; i < 180; ++i ) {
        const f32 next = sample(40 + i, 80);
        smoothing_passed &= next >= angle && next <= target;
        angle = next;
    }
    smoothing_passed &= target - angle < 0.02f;
    reset_working_stroke(&milton);
    smoothing_passed &= sample(20, -60) == brush_canvas_angle(view, -60);
    milton.settings->tilt_smoothing_percent = 0;
    smoothing_passed &= sample(21, 55) == brush_canvas_angle(view, 55);
    reset_working_stroke(&milton);

    constexpr f32 radians = 3.14159265f / 180.0f;
    const f32 bitmap_wrap = smooth_tilt_angle(179 * radians, -179 * radians, 1, true);
    const f32 rect_wrap = smooth_tilt_angle(89 * radians, -89 * radians, 1, false);
    smoothing_passed &= bitmap_wrap > 179 * radians && bitmap_wrap < 180 * radians
                        && rect_wrap > 89 * radians && rect_wrap < 90 * radians;
    fprintf(smoothing_passed ? stdout : stderr, "Tilt smoothing jitter, turns, wrapping, and reset: %s\n",
            smoothing_passed ? "passed" : "FAILED");

    MiltonInput input = {};
    input.input_count = 3;
    for ( int i = 0; i < 3; ++i ) {
        input.points[i] = v2l{80 + 80 * i, 160};
        input.pressures[i] = 1;
        input.tilt_valid[i] = true;
        input.tilt_angles[i] = -90.0f + 45.0f * i;
    }
    milton_stroke_input(&milton, &input);
    Stroke* working = &milton.working_stroke;
    bool passed = smoothing_passed && working->num_points == 3 && working->angles
                  && fabsf(working->angles[0]) < 0.01f
                  && fabsf(working->angles[1] - 0.785398f) < 0.01f
                  && fabsf(working->angles[2] - 1.570796f) < 0.01f;
    CanvasSnapshotStroke* snapshot = canvas_snapshot_stroke(working, 0, NULL, true);
    working->angles[1] += 0.1f;
    passed = passed && !canvas_snapshot_stroke_matches(snapshot, working, 0, true)
             && fabsf(snapshot->data.angles[1] - 0.785398f) < 0.01f;
    working->angles[1] -= 0.1f;
    canvas_snapshot_stroke_release(snapshot);

    Stroke committed = {};
    copy_stroke(&milton.canvas->arena, view, working, &committed);
    committed.id = milton.canvas->stroke_id_count++;
    committed.bounding_rect = bounding_box_for_stroke(&committed);
    Layer* layer = milton.canvas->working_layer;
    layer::layer_push_stroke(layer, committed);
    reset_working_stroke(&milton);
    gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                working, 0, 0, size, size);
    gpu_render_canvas(r, 0, 0, size, size, 0.0f);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
    auto alpha = [&](int x, int y) {
        u8 pixel[4] = {};
        glReadPixels(x, size - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        return pixel[3];
    };
    int start = alpha(80, 172), middle = alpha(160, 169), end = alpha(240, 172);
    passed = passed && start < 20 && middle > 200 && end > 200 && glGetError() == GL_NO_ERROR;

    Stroke* drawn = get(&layer->strokes, 0);
    auto render = [&](float background = 0.0f) {
        gpu_free_strokes(drawn, 1, r);
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                    working, 0, 0, size, size);
        gpu_render_canvas(r, 0, 0, size, size, background);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
    };
    size_t bytes = size * size * 4;
    u8* reference = (u8*)malloc(bytes);
    u8* equivalent = (u8*)malloc(bytes);
    if ( !reference || !equivalent ) { milton_die_gracefully("Cannot allocate tilt test images."); }
    drawn->angles[0] = drawn->angles[1] = drawn->angles[2] = 0;
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, reference);
    drawn->angles[1] = 3.14159265f;
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, equivalent);
    for ( size_t i = 0; i < bytes; ++i ) {
        if ( abs((int)reference[i] - (int)equivalent[i]) > 2 ) { passed = false; break; }
    }
    free(reference);
    free(equivalent);
    drawn->angles[0] = 0;
    drawn->angles[1] = 0.785398f;
    drawn->angles[2] = 1.570796f;
    gpu_free_strokes(drawn, 1, r);
    Stroke original = *drawn;
    drawn->angles = NULL;
    drawn->brush.shape = BrushShape_ROUND;
    drawn->brush.radius = 36 * view->scale;
    drawn->bounding_rect = bounding_box_for_stroke(drawn);
    Stroke eraser = original;
    eraser.id = milton.canvas->stroke_id_count++;
    eraser.flags = StrokeFlag_ERASER;
    eraser.render_handle = 0;
    Stroke* erased = layer::layer_push_stroke(layer, eraser);
    render(0.0f);
    passed = passed && alpha(80, 172) > 200 && alpha(160, 169) < 20 && alpha(240, 172) < 20;
    gpu_free_strokes(erased, 1, r);
    erased->brush.alpha = 0.5f;
    render(0.0f);
    int partial_alpha = alpha(160, 169);
    passed = passed && partial_alpha >= 120 && partial_alpha <= 135;
    gpu_free_strokes(erased, 1, r);
    erased->brush.alpha = 1.0f;
    render(1.0f);
    auto green = [&](int x, int y) {
        u8 pixel[4] = {};
        glReadPixels(x, size - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        return pixel[1];
    };
    int erase_start = green(80, 172), erase_middle = green(160, 169), erase_end = green(240, 172);
    const int background_green = (int)roundf(255.0f * view->background_color.g);
    passed = passed && erase_start < 20 && abs(erase_middle - background_green) <= 2
             && abs(erase_end - background_green) <= 2;
    gpu_free_strokes(erased, 1, r);
    pop(&layer->strokes);
    gpu_free_strokes(drawn, 1, r);
    *drawn = original;

    Selection* selection = milton.selection;
    selection->active = true;
    selection->layer_id = layer->id;
    selection->n = 1;
    selection->items = (SelItem*)calloc(1, sizeof(SelItem));
    sel_snapshot(&milton);
    selection->theta = 1.57079632679;
    sel_apply(&milton);
    sel_commit_xform(&milton);
    Stroke* transformed = get(&layer->strokes, 0);
    passed = passed && fabsf(transformed->angles[0] - 1.570796f) < 0.01f;
    passed = passed && selection_undo_op(&milton) && fabsf(transformed->angles[0]) < 0.01f;
    passed = passed && selection_redo_op(&milton) && fabsf(transformed->angles[0] - 1.570796f) < 0.01f;
    passed = passed && selection_undo_op(&milton);
    Stroke cutter = {};
    v2l cut_point = raster_to_canvas(view, v2l{160, 160});
    f32 cut_pressure = 1;
    cutter.points = &cut_point;
    cutter.pressures = &cut_pressure;
    cutter.num_points = 1;
    cutter.brush = default_brush();
    cutter.brush.radius = 5 * view->scale;
    cutter.brush.pressure_size = 0;
    selection_cut(&milton, &cutter);
    passed = passed && layer->strokes.count == 2;
    if ( layer->strokes.count == 2 ) {
        Stroke* first = get(&layer->strokes, 0);
        Stroke* last = get(&layer->strokes, 1);
        passed = passed && first->angles && last->angles
                 && fabsf(first->angles[0]) < 0.01f
                 && first->angles[first->num_points - 1] > 0
                 && last->angles[0] < 1.570796f
                 && fabsf(last->angles[last->num_points - 1] - 1.570796f) < 0.01f;
    }
    passed = passed && selection_undo_op(&milton) && layer->strokes.count == 1
             && selection_redo_op(&milton) && layer->strokes.count == 2;
    passed = passed && selection_undo_op(&milton);
    v2l a = raster_to_canvas(view, v2l{120, 120});
    v2l b = raster_to_canvas(view, v2l{200, 200});
    push(&selection->lasso, v2l{a.x, a.y});
    push(&selection->lasso, v2l{b.x, a.y});
    push(&selection->lasso, v2l{b.x, b.y});
    push(&selection->lasso, v2l{a.x, b.y});
    i32 picked_count = 0;
    LassoGeometry lasso_geometry = sel_lasso_geometry(&selection->lasso);
    i32* picked = sel_lasso_split(&milton, layer, &picked_count, lasso_geometry);
    passed = passed && layer->strokes.count == 3 && picked_count == 1;
    if ( layer->strokes.count == 3 ) {
        Stroke* first = get(&layer->strokes, 0);
        Stroke* last = get(&layer->strokes, 2);
        passed = passed && first->angles && last->angles
                 && fabsf(first->angles[first->num_points - 1] - 0.392699f) < 0.01f
                 && fabsf(last->angles[0] - 1.178097f) < 0.01f;
    }
    free(picked);
    passed = passed && selection_undo_op(&milton) && layer->strokes.count == 1
             && selection_redo_op(&milton) && layer->strokes.count == 3;
    fprintf(passed ? stdout : stderr, "Tilt samples, snapshots, render (%d/%d/%d), eraser (%d/%d/%d), edits and undo/redo: %s\n",
            start, middle, end, erase_start, erase_middle, erase_end, passed ? "passed" : "FAILED");
    selection_reset(&milton);
    release(&selection->lasso);
    gpu_free_strokes(r, milton.canvas);
    gpu_release_data(r);
    arena_free(&milton.root_arena);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

