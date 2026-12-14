static bool
test_bitmap_brush()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) {
        fprintf(stderr, "Cannot initialize bitmap test video: %s\n", SDL_GetError());
        return false;
    }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 160;
    SDL_Window* window = SDL_CreateWindow("Bitmap brush test", 0, 0, size, size,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : nullptr;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize bitmap test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }

    bool passed = true;
    auto check = [&](bool result, const char* test) {
        if ( !result ) { fprintf(stderr, "Bitmap brush: %s failed\n", test); }
        passed &= result;
    };
    Milton milton = {};
    milton_init(&milton, size, size, 1, nullptr, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    CanvasView* view = milton.view;
    view->scale = 1024;
    RenderBackend* renderer = milton.renderer;
    if ( !gpu_init(renderer, view, nullptr, false) ) {
        fprintf(stderr, "Cannot initialize bitmap test renderer.\n");
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    gpu_resize(renderer, view);
    glViewport(0, 0, size, size);
    gpu_update_canvas(renderer, milton.canvas, view);

    BrushLibrary library;
    BrushPattern pattern = {};
    pattern.width = pattern.height = 16;
    pattern.coverage.resize(256);
    memset(pattern.coverage.data(), 255, 128);
    brush_library_add_pattern(&library, std::move(pattern));
    library.bitmap_patterns[BrushEnum_PEN] = 1;
    library.bitmap_spacing[BrushEnum_PEN] = 1.0f;
    milton.brush_library = &library;
    milton.flags &= ~MiltonStateFlags_BRUSH_SMOOTHING;
    milton.brushes[BrushEnum_PEN].radius = 24 * view->scale;
    milton.brushes[BrushEnum_PEN].pressure_size = 0;
    milton.brushes[BrushEnum_PEN].shape_angle = 0;
    milton.brushes[BrushEnum_PEN].alpha = 0.5f;
    milton.brushes[BrushEnum_PEN].color = {0.5f, 0.0f, 0.0f, 0.5f};

    auto render = [&] {
        gpu_clip_strokes_and_update(&milton.root_arena, renderer, view, view->scale, milton.canvas->root_layer,
                                    &milton.working_stroke, 0, 0, size, size);
        gpu_render_canvas(renderer, 0, 0, size, size, 0.0f);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                  renderer->canvas_texture, 0);
    };
    auto alpha = [&](int x, int y) {
        u8 pixel[4] = {};
        glReadPixels(x, size - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        return (int)pixel[3];
    };

    MiltonInput input = {};
    input.input_count = 1;
    input.points[0] = {30, 80};
    input.pressures[0] = 1.0f;
    milton_stroke_input(&milton, &input);
    Stroke* working = &milton.working_stroke;
    check(!milton.settings->enable_bitmap_brushes && !get_outline_bitmap(&milton)
          && !working->brush.bitmap && working->num_points == 1,
          "bitmap brushes are off by default even with a remembered tip");
    reset_working_stroke(&milton);
    milton.settings->enable_bitmap_brushes = 1;
    milton_stroke_input(&milton, &input);
    check(get_outline_bitmap(&milton) && working->brush.bitmap && working->num_points == 1,
          "enabling bitmap brushes restores the selected tip on pen-down");
    working->bounding_rect = bounding_box_for_stroke(working);
    render();
    check(abs(alpha(30, 72) - 128) <= 2 && alpha(30, 88) == 0, "asymmetric single dab");

    input.points[0] = {110, 80};
    milton_stroke_input(&milton, &input);
    working->bounding_rect = bounding_box_for_stroke(working);
    render();
    check(abs(alpha(70, 72) - 128) <= 2 && abs(alpha(90, 72) - 128) <= 2
          && alpha(70, 88) == 0, "spacing and peak coverage in a live stroke");

    Stroke committed = {};
    copy_stroke(&milton.canvas->arena, view, working, &committed);
    committed.id = milton.canvas->stroke_id_count++;
    layer::layer_push_stroke(milton.canvas->working_layer, committed);
    reset_working_stroke(&milton);
    const BitmapTip* tip = committed.brush.bitmap;
    const bool interned = canvas_bitmap_tip(milton.canvas, 16, 16, library.patterns[0].coverage.data()) == tip;
    check(interned, "canvas tip deduplication");

    library.bitmap_spacing[BrushEnum_PEN] = 150.0f;
    milton.brushes[BrushEnum_PEN].tilt_angle = 1;
    milton.settings->tilt_smoothing_percent = 0; // Expect the full 180-degree turn in one packet.
    input.input_count = 2;
    input.points[0] = {30, 40};
    input.points[1] = {110, 40};
    input.pressures[1] = 1.0f;
    input.tilt_valid[0] = input.tilt_valid[1] = true;
    input.tilt_angles[0] = -90.0f;
    input.tilt_angles[1] = 90.0f;
    milton_stroke_input(&milton, &input);
    working->bounding_rect = bounding_box_for_stroke(working);
    check(working->brush.bitmap_spacing == 150.0f && working->angles && working->num_points == 2
          && fabsf(working->angles[0]) < 0.01f && fabsf(fabsf(working->angles[1]) - 3.14159265f) < 0.01f,
          "capturing bitmap spacing and tablet tilt");
    render();
    check(abs(alpha(30, 32) - 128) <= 2 && alpha(30, 48) == 0
          && alpha(62, 32) == 0 && alpha(102, 32) == 0 && abs(alpha(102, 48) - 128) <= 2,
          "widely spaced stamps rotate with tilt");

    Stroke tilted = {};
    copy_stroke(&milton.canvas->arena, view, working, &tilted);
    tilted.id = milton.canvas->stroke_id_count++;
    layer::layer_push_stroke(milton.canvas->working_layer, tilted);
    reset_working_stroke(&milton);

    auto draw_cursor = [&](bool flipped, BrushOutlineEnum fill = BrushOutline_NO_FILL) {
        i32 shape = 0;
        f32 aspect = 1.0f, angle = 0.0f;
        get_outline_shape(&milton, &shape, &aspect, &angle);
        gpu_update_brush_outline(renderer, 80, 80, 24, fill, {0.5f, 0.0f, 0.0f, 0.5f}, shape, aspect, angle,
                                 get_outline_bitmap(&milton), flipped);
        glBindFramebufferEXT(GL_FRAMEBUFFER, renderer->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, renderer->canvas_texture, 0);
        glScissor(0, 0, size, size);
        glClearColor(0.5f, 0.5f, 0.5f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        gpu_draw_brush_outline(renderer);
    };
    auto cursor_value = [&](int x, int y) {
        u8 pixel[4] = {};
        glReadPixels(x, size - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        return (int)pixel[0];
    };

    EasyTabInfo tablet = {};
    EasyTabInfo* previous_tablet = EasyTab;
    EasyTab = &tablet;
    tablet.PenInProximity = tablet.TiltValid = true;
    tablet.TiltAngleDeg = -90.0f;
    draw_cursor(false);
    check(cursor_value(80, 79) < 45 && cursor_value(80, 81) > 210
          && abs(cursor_value(80, 70) - 128) <= 2,
          "bitmap cursor shows black and white edges and a transparent interior");
    draw_cursor(false, BrushOutline_FILL);
    check(abs(cursor_value(80, 70) - 191) <= 2
          && abs(cursor_value(105, 100) - 128) <= 2
          && abs(cursor_value(80, 90) - 128) <= 2,
          "bitmap resize preview blends the paint and preserves the background outside the tip");
    tablet.TiltAngleDeg = 0.0f;
    draw_cursor(false);
    check(cursor_value(80, 89) < 45 && cursor_value(78, 89) > 210,
          "bitmap cursor rotates with tablet tilt");
    tablet.TiltAngleDeg = -90.0f;
    draw_cursor(true);
    check(cursor_value(80, 78) > 210 && cursor_value(80, 80) < 45,
          "bitmap cursor follows the flipped canvas");
    EasyTab = previous_tablet;
    gpu_update_brush_outline(renderer, 0, 0, -1);

    milton.settings->enable_bitmap_brushes = 0;
    check(!get_outline_bitmap(&milton), "disabling bitmap brushes hides the bitmap cursor");
    render();
    check(abs(alpha(70, 72) - 128) <= 2 && alpha(70, 88) == 0,
          "existing bitmap strokes still render with bitmap brushes disabled");
    library.patterns.clear();
    library.bitmap_patterns[BrushEnum_PEN] = -1;
    render();
    check(abs(alpha(70, 72) - 128) <= 2 && alpha(70, 88) == 0, "committed stroke after library deletion");

    Stroke eraser = committed;
    eraser.id = milton.canvas->stroke_id_count++;
    eraser.flags = StrokeFlag_ERASER | StrokeFlag_PRESSURE_TO_OPACITY;
    eraser.brush.alpha = 1.0f;
    std::vector<f32> reduced_pressure(eraser.num_points, 0.5f);
    eraser.pressures = reduced_pressure.data();
    layer::layer_push_stroke(milton.canvas->working_layer, eraser);
    render();
    check(abs(alpha(70, 72) - 64) <= 2, "bitmap eraser pressure");

    const u8 unused_tip[] = {50};
    canvas_bitmap_tip(milton.canvas, 1, 1, unused_tip);
    PATH_CHAR file[MAX_PATH] = TO_PATH_STR("bitmap_brush_test.mlt");
    platform_fname_at_config(file, MAX_PATH);
    milton.persist->mlt_file_path = file;
    const i64 draw_scale = view->scale;
    view->scale /= 2;
    check(milton_save(&milton) > 0 && !(milton.flags & MiltonStateFlags_LAST_SAVE_FAILED), "save");
    milton_load(&milton, false, false);
    check(view->scale == draw_scale / 2, "reopened at the saved zoom");
    view->scale = draw_scale;
    Layer* layer = milton.canvas->working_layer;
    check(milton.persist->mlt_binary_version == MLT_VERSION_BITMAP_DRAW_SCALE
          && layer && layer->strokes.count == 3 && milton.canvas->bitmap_tips.count == 1
          && get(&layer->strokes, 0)->brush.bitmap == get(&layer->strokes, 1)->brush.bitmap
          && get(&layer->strokes, 0)->brush.bitmap_spacing == 1.0f
          && get(&layer->strokes, 1)->brush.bitmap_spacing == 150.0f
          && get(&layer->strokes, 0)->brush.bitmap_draw_scale == draw_scale
          && get(&layer->strokes, 1)->angles,
          "version 17 round trip preserves the drawing scale and only saves used tips");
    gpu_update_canvas(renderer, milton.canvas, view);
    render();
    check(abs(alpha(70, 72) - 64) <= 2 && alpha(70, 88) == 0
          && alpha(62, 32) == 0 && abs(alpha(102, 48) - 128) <= 2, "reopened canvas appearance");

    std::vector<u8> pixels(size * size * 4);
    check(gpu_render_to_buffer(&milton, pixels.data(), 1, 0, 0, size, size, 0.0f)
          && abs((int)pixels[4 * (72 * size + 70) + 3] - 64) <= 4,
          "transparent export of the reopened canvas");

    // Cached tiles use a separate rendering backend and may split the stroke at tile boundaries.
    gpu_clip_strokes_and_update(&milton.root_arena, renderer, view, view->scale, milton.canvas->root_layer,
                                &milton.working_stroke, 0, 0, size, size, ClipFlags_JUST_CLIP);
    renderer->replay_valid = false;
    gpu_render_canvas(renderer, 0, 0, size, size, 1.0f);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                              renderer->canvas_texture, 0);
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    gpu_clip_strokes_and_update(&milton.root_arena, renderer, view, view->scale, milton.canvas->root_layer,
                                &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
    const bool tiled = gpu_render_tile_cache(renderer, 0, 0, size, size);
    check(tiled, "tile renderer");
    if ( tiled ) {
        std::vector<u8> tiles(pixels.size());
        glBindFramebufferEXT(GL_FRAMEBUFFER, renderer->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                  renderer->canvas_texture, 0);
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, tiles.data());
        size_t worst_at = 0;
        for (size_t i = 0; i < pixels.size(); ++i) {
            if ( abs((int)pixels[i] - tiles[i]) > abs((int)pixels[worst_at] - tiles[worst_at]) ) { worst_at = i; }
        }
        const int worst = abs((int)pixels[worst_at] - tiles[worst_at]);
        if ( worst > 2 ) {
            fprintf(stderr, "Direct/tile difference %d at (%zu, %zu), channel %zu: %u vs %u\n",
                    worst, worst_at / 4 % size, worst_at / 4 / size, worst_at % 4,
                    (unsigned)pixels[worst_at], (unsigned)tiles[worst_at]);
        }
        check(worst <= 2, "direct and tiled bitmap coverage");
    }

    const int mip_center = 2 * (4 * 8 + 4);
    u8 mip[8 * 8 * 2] = {};
    mip[mip_center] = 200;
    mip[mip_center + 1] = 255;
    std::vector<u8> feathered;
    const u8* result = bitmap_mip_with_edge_bleed(mip, 8, 8, &feathered);
    check(result[mip_center] == 200 && result[mip_center + 2] == 60
          && result[mip_center + 3] > result[mip_center + 2]
          && result[mip_center + 18] == 0 && result[0] == 0,
          "mip bleed feathers adjacent texels without filling corners");
    check(bitmap_mip_with_edge_bleed(mip, 2, 2, &feathered) == mip
          && bitmap_mip_with_edge_bleed(mip, 1, 1, &feathered) == mip,
          "coarsest bitmap mips keep their original coverage");

    // A checkerboard tip averages to half opacity per dab. Along an overlapping
    // stroke, some of the holes in one dab are filled by its neighbors.
    u8 checker[16 * 16];
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) { checker[y * 16 + x] = ((x + y) & 1) ? 255 : 0; }
    }
    Stroke minified = {};
    minified.layer_id = milton.canvas->working_layer->id;
    minified.brush = default_brush();
    minified.brush.bitmap = canvas_bitmap_tip(milton.canvas, 16, 16, checker);
    minified.brush.bitmap_spacing = 1.0f;
    minified.brush.bitmap_draw_scale = view->scale;
    minified.brush.radius = 3 * view->scale;
    minified.brush.color = {0.5f, 0.0f, 0.0f, 0.5f};
    v2l point = raster_to_canvas(view, v2l{20, 130});
    v2l line[] = {raster_to_canvas(view, v2l{50, 130}), raster_to_canvas(view, v2l{120, 130})};
    f32 full_pressure[] = {1.0f, 1.0f};
    minified.pressures = full_pressure;
    minified.id = milton.canvas->stroke_id_count++;
    minified.points = &point;
    minified.num_points = 1;
    minified.bounding_rect = bounding_box_for_stroke(&minified);
    layer::layer_push_stroke(milton.canvas->working_layer, minified);
    minified.id = milton.canvas->stroke_id_count++;
    minified.points = line;
    minified.num_points = 2;
    minified.bounding_rect = bounding_box_for_stroke(&minified);
    layer::layer_push_stroke(milton.canvas->working_layer, minified);
    render();
    const int isolated = alpha(20, 129);
    const int overlapping = alpha(85, 129);
    check(abs(isolated - 64) <= 2 && overlapping >= 80 && overlapping <= 96,
          "minified bitmap overlap retains coverage while a single dab is still averaged");

    render();
    check(renderer->replay_cache_hit && alpha(20, 129) == isolated && alpha(85, 129) == overlapping,
          "cached replay preserves bitmap coverage");

    // At deep zoom, this thin bristle requires examining well over 102 dabs
    // before reaching the part of the tip that can cover the test pixels.
    u8 bristle[128 * 128] = {};
    bristle[63 * 128 + 72] = bristle[64 * 128 + 72] = 255;
    Stroke strand = minified;
    strand.brush.bitmap = canvas_bitmap_tip(milton.canvas, 128, 128, bristle);
    strand.brush.radius = 250 * view->scale;
    v2l tight_path[] = {raster_to_canvas(view, v2l{35, 105}), raster_to_canvas(view, v2l{125, 105})};
    v2l wide_path[] = {raster_to_canvas(view, v2l{35, 115}), raster_to_canvas(view, v2l{125, 115})};
    auto add_strand = [&](v2l* path, f32 spacing) {
        strand.id = milton.canvas->stroke_id_count++;
        strand.points = path;
        strand.brush.bitmap_spacing = spacing;
        strand.bounding_rect = bounding_box_for_stroke(&strand);
        return layer::layer_push_stroke(milton.canvas->working_layer, strand);
    };
    Stroke* tight = add_strand(tight_path, 1.0f);
    Stroke* wide = add_strand(wide_path, 4.0f);
    render();
    int tight_min = 255, wide_min = 255, wide_max = 0;
    for (int x = 70; x < 110; ++x) {
        tight_min = min(tight_min, alpha(x, 104));
        const int wide_alpha = alpha(x, 114);
        wide_min = min(wide_min, wide_alpha);
        wide_max = max(wide_max, wide_alpha);
    }
    check(tight_min >= 100 && alpha(81, 110) == 0,
          "one-pixel spacing closes visible gaps without stretching the tip");
    check(wide_min == 0 && wide_max >= 100, "wider spacing keeps distinct stamps");

    const f32 wide_spacing = get_render_element(wide->render_handle)->bitmap_spacing;
    const f32 tight_spacing = get_render_element(tight->render_handle)->bitmap_spacing;
    check(tight_spacing == view->scale, "1 percent cooks at one drawing pixel when the tip is large");
    view->scale /= 2;
    gpu_update_canvas(renderer, milton.canvas, view);
    gpu_cook_stroke(&milton.root_arena, renderer, tight);
    gpu_cook_stroke(&milton.root_arena, renderer, wide);
    check(get_render_element(tight->render_handle)->bitmap_spacing == tight_spacing
          && tight_spacing == 2 * view->scale
          && get_render_element(wide->render_handle)->bitmap_spacing == wide_spacing,
          "zooming in preserves canvas spacing and allows stamps to move apart on screen");

    milton_reset_canvas(&milton);
    gpu_release_data(renderer);
    arena_free(&milton.canvas->arena);
    arena_free(&milton.root_arena);
    platform_delete_file_at_config(TO_PATH_STR("bitmap_brush_test.mlt"), DeleteErrorTolerance_OK_NOT_EXIST);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    printf("Bitmap brush rendering and persistence: %s\n", passed ? "passed" : "FAILED");
    return passed;
}
