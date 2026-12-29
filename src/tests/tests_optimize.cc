static bool
test_optimize()
{
    if ( !SDL_Init(SDL_INIT_VIDEO) ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 320;
    SDL_Window* window = SDL_CreateWindow("Optimize test", size, size, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize optimize test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DestroyContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    CanvasView* view = milton.view;
    RenderBackend* renderer = milton.renderer;
    bool passed = gpu_init(renderer, view, &milton.gui->picker);
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Optimize FAILED: %s\n", message); passed = false; }
    };
    auto setup_view = [&]() {
        // Fixtures are sized for the legacy zoom-out limit; the proofs scale with the document resolution.
        milton.persist->coordinate_resolution = MLT_RESOLUTION_LEGACY;
        view->screen_size = {size, size};
        view->zoom_center = {0, 0};
        view->pan_center = {0, 0};
        view->scale = 16001;
        view->angle = 0;
        view->flipped = 0;
        gpu_resize(renderer, view);
        gpu_update_canvas(renderer, milton.canvas, view);
        glViewport(0, 0, size, size);
    };
    setup_view();
    auto reset_canvas = [&]() {
        milton_reset_canvas_and_set_default(&milton);
        setup_view();
    };
    auto add = [&](Layer* layer, u32 flags, v3f color, float alpha, int radius,
                   v2l a, v2l b, bool tilted = false) {
        Stroke s = {};
        s.id = milton.canvas->stroke_id_count++;
        s.layer_id = layer->id;
        s.flags = flags;
        s.brush = default_brush();
        s.brush.radius = radius * view->scale;
        s.brush.pressure_size = 0;
        s.brush.alpha = alpha;
        s.brush.color = to_premultiplied(color, alpha);
        s.num_points = 2;
        s.points = arena_alloc_array(&milton.canvas->arena, 2, v2l);
        s.pressures = arena_alloc_array(&milton.canvas->arena, 2, f32);
        s.points[0] = raster_to_canvas(view, a);
        s.points[1] = raster_to_canvas(view, b);
        s.pressures[0] = 0.25f; s.pressures[1] = 0.75f;
        if ( tilted ) {
            s.brush.shape = BrushShape_RECTANGLE;
            s.brush.shape_aspect = 0.4f;
            s.angles = arena_alloc_array(&milton.canvas->arena, 2, f32);
            s.angles[0] = 0; s.angles[1] = 1;
        }
        s.bounding_rect = bounding_box_for_stroke(&s);
        layer::layer_push_stroke(layer, s);
    };
    auto render = [&]() {
        gpu_update_canvas(renderer, milton.canvas, view);
        gpu_clip_strokes_and_update(&milton.root_arena, renderer, view, view->scale, milton.canvas->root_layer,
                                    &milton.working_stroke, 0, 0, size, size, ClipFlags_JUST_CLIP);
        renderer->replay_valid = false;
        gpu_render_canvas(renderer, 0, 0, size, size, 0.0f);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, renderer->canvas_texture, 0);
    };
    auto pixel = [&](int x, int y, u8* out) {
        glReadPixels(x, size - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, out);
    };
    auto begin = [&](int scope) {
        optimize_request(&milton);
        g_opt.scope = scope;
        g_opt.min_pct = 5;
        g_opt.phase = 2;
        g_opt.stage = 0;
    };
    auto finish = [&]() {
        int steps = 0;
        while ( g_opt.phase == 2 && steps++ < 10000 ) { opt_step(&milton); }
        check(g_opt.phase == 3, "optimization completes");
    };

    {
        auto* target=milton.canvas->working_layer;
        add(target,0,{1,0,0},1,15,{30,30},{90,30});
        add(target,0,{1,0,0},1,15,{30,30},{90,30});
        v2l a[]={{0,0},{500000,0},{500000,600000},{0,600000}};
        v2l b[]={{600000,0},{900000,0},{900000,600000},{600000,600000}};
        auto* left=stroke_mask_create(a,4);
        auto* right=stroke_mask_create(b,4);
        auto* empty=stroke_mask_chain(right,false,left);
        for(auto* mask:{left,right,empty}) push(&milton.canvas->masks,mask);
        get(&target->strokes,0)->mask=left;
        get(&target->strokes,1)->mask=empty;
        begin(OptScope_LAYER);
        g_opt.review=true;
        g_opt.masks_only=true;
        while (g_opt.phase==2) opt_step(&milton);
        check(g_opt.phase==4 && g_opt.after_bytes<g_opt.before_bytes && target->strokes.count==2,
              "mask-only review estimates savings without applying edits");
        opt_free(&g_opt);
        begin(OptScope_LAYER);
        finish();
        check(target->strokes.count==1 && get(&target->strokes,0)->mask==left,
              "optimize removes only the copy with mutually disjoint masks");
        opt_free(&g_opt);
        reset_canvas();
    }

    // Export through the normal compositor with a nonrectangular selection over three layers.
    view->scale = 256;
    add(milton.canvas->working_layer, 0, {1, 0, 0}, 1, 6, {40, 50}, {90, 50});
    milton_new_layer(&milton);
    add(milton.canvas->working_layer, 0, {0, 1, 0}, 1, 6, {40, 65}, {90, 65});
    milton_new_layer(&milton);
    add(milton.canvas->working_layer, 0, {0, 0, 1}, 1, 6, {40, 50}, {90, 50});
    milton.canvas->working_layer->flags &= ~LayerFlags_VISIBLE;
    v2l export_outline[] = {raster_to_canvas(view, {32, 32}), raster_to_canvas(view, {96, 32}),
                             raster_to_canvas(view, {32, 96})};
    StrokeMask* export_mask = stroke_mask_create(export_outline, array_count(export_outline));
    Rect export_bounds = rect_from_xywh(32, 32, 64, 64);
    const int export_size = 128;
    u8 exported[export_size * export_size * 4] = {};
    check(export_mask && gpu_render_image_to_buffer(&milton, exported, export_bounds, {export_size, export_size}, 0.0f, export_mask),
          "render a selected area at 2x");
    auto export_pixel = [&](int x, int y) { return exported + (y * export_size + x) * 4; };
    check(export_pixel(36, 36)[0] > 240 && export_pixel(36, 36)[2] < 10,
          "selected area includes the lower visible layer and excludes the hidden layer");
    check(export_pixel(36, 66)[1] > 240, "selected area includes the upper visible layer");
    check(export_pixel(100, 36)[3] == 0, "selected area clears visible paint outside its outline");
    gpu_update_background(renderer, {0.2f, 0.4f, 0.6f});
    check(export_mask && gpu_render_image_to_buffer(&milton, exported, export_bounds, {export_size, export_size}, 1.0f, export_mask),
          "render a selected area over the canvas background");
    const u8 expected_background[] = {51, 102, 153, 255};
    check(memcmp(export_pixel(100, 36), expected_background, sizeof(expected_background)) == 0,
          "canvas background covers paint outside the selection");
    check(memcmp(export_pixel(8, 8), expected_background, sizeof(expected_background)) == 0,
          "canvas background fills blank pixels inside the selection");
    check(export_pixel(36, 36)[0] > 240 && export_pixel(36, 36)[3] == 255,
          "canvas background preserves selected paint");
    check(test_export_tiles(&milton),"OpenGL tiled lasso export");
    const int custom_size = 93;
    u8 custom[custom_size * custom_size * 4] = {};
    check(gpu_render_image_to_buffer(&milton, custom, export_bounds, {custom_size, custom_size}, 1.0f, export_mask),
          "render at a resolution between integer zoom levels");
    auto custom_pixel = [&](int x, int y) { return custom + (y * custom_size + x) * 4; };
    check(custom_pixel(26, 26)[0] > 240 && custom_pixel(26, 47)[1] > 240,
          "custom resolution preserves artwork positions");
    check(memcmp(custom_pixel(73, 26), expected_background, sizeof(expected_background)) == 0,
          "custom resolution preserves the selection outline and opaque background");
    u8 small_crop[6 * 4 * 4] = {};
    check(gpu_render_image_to_buffer(&milton, small_crop, rect_from_xywh(40, 44, 24, 16), {6, 4}, 1.0f, NULL)
          && small_crop[(1 * 6 + 3) * 4] > 240,
          "rectangular export supports downscaling");
    gpu_update_background(renderer, view->background_color);
    stroke_mask_free(export_mask);
    reset_canvas();

    Layer* large_layer = milton.canvas->working_layer;
    view->scale = 256;
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {32768, 0};
    add(large_layer, 0, {1, 0, 0}, 1, 1, {0, 0}, {1, 0});
    Stroke* large = get(&large_layer->strokes, 0);
    large->brush.radius = 32768;
    large->points[0] = {0, 0};
    large->points[1] = {65536, 0};
    large->bounding_rect = bounding_box_for_stroke(large);
    render();
    u8 large_pixel[4] = {};
    pixel(size / 2, size / 2, large_pixel);
    check(large_pixel[0] > 240 && large_pixel[3] > 240,
          "large visible strokes are not culled by bounding-box area overflow");
    reset_canvas();

    view->scale = 256;
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {0, 0};
    add(milton.canvas->working_layer, 0, {1, 0, 0}, 1, 4, {10, size / 2}, {size - 10, size / 2});
    add(milton.canvas->working_layer, 0, {1, 0, 0}, 1, 4, {size * 3 / 4, size / 4}, {size - 10, size / 4});
    v2l mask_corners[] = {raster_to_canvas(view, {0, size / 2 - 20}), raster_to_canvas(view, {size / 2, size / 2 - 20}),
                          raster_to_canvas(view, {size / 2, size / 2 + 20}), raster_to_canvas(view, {0, size / 2 + 20})};
    StrokeMask* clip = stroke_mask_create(mask_corners, 4);
    push(&milton.canvas->masks, clip);
    get(&milton.canvas->working_layer->strokes, 0)->mask = clip;
    get(&milton.canvas->working_layer->strokes, 1)->mask = clip;
    render();
    u8 masked_in[4] = {}, masked_out[4] = {}, masked_away[4] = {};
    pixel(size / 4, size / 2, masked_in);
    pixel(size * 3 / 4, size / 2, masked_out);
    pixel(size * 7 / 8, size / 4, masked_away);
    check(masked_in[0] > 240 && masked_in[3] > 240 && masked_out[3] == 0 && masked_away[3] == 0,
          "selection masks clip strokes at their edge and hide strokes drawn outside them");
    // Inverted and nested clips, as produced when slicing at a selection edge.
    v2l band_corners[] = {raster_to_canvas(view, {size * 3 / 16, 0}), raster_to_canvas(view, {size * 5 / 16, 0}),
                          raster_to_canvas(view, {size * 5 / 16, size}), raster_to_canvas(view, {size * 3 / 16, size})};
    StrokeMask* band = stroke_mask_create(band_corners, 4);
    push(&milton.canvas->masks, band);
    StrokeMask* outside_band = stroke_mask_chain(band, true, NULL);
    push(&milton.canvas->masks, outside_band);
    StrokeMask* chains[3] = {stroke_mask_chain(clip, true, NULL), stroke_mask_chain(clip, false, band),
                             stroke_mask_chain(clip, false, outside_band)};
    // Expected visibility at x = size/16 (in clip, off band), size/4 (in clip and band), 3/4 (off clip).
    const b32 expected[3][3] = {{false, false, true}, {false, true, false}, {true, false, false}};
    const int sample_x[3] = {size / 16, size / 4, size * 3 / 4};
    for ( int c = 0; c < 3; ++c ) {
        push(&milton.canvas->masks, chains[c]);
        Stroke* line = get(&milton.canvas->working_layer->strokes, 0);
        line->mask = chains[c];
        if (c==2) for (int k=0;k<10;++k) {
            line->mask=stroke_mask_chain(clip,false,line->mask);
            push(&milton.canvas->masks,line->mask);
        }
        if (c==2) {
            // Put a real diagonal of the fan across the GPU page break.
            std::vector<v2l> large(RenderMask::page_size-1,clip->points[0]);
            large.insert(large.end(),clip->points+1,clip->points+clip->count);
            auto* head=stroke_mask_create(large.data(),(i32)large.size());
            head->parent=line->mask;
            head->depth=head->parent->depth+1;
            push(&milton.canvas->masks,head);
            line->mask=head;
        }
        gpu_free_strokes(line, 1, renderer);
        render();
        for ( int p = 0; p < 3; ++p ) {
            u8 sample[4] = {};
            pixel(sample_x[p], size / 2, sample);
            check(expected[c][p] ? (sample[0] > 240 && sample[3] > 240) : sample[3] == 0,
                  "inverted and chained selection masks clip strokes to the intersection of their levels");
        }
    }
    reset_canvas();

    view->scale = 65536;
    view->zoom_center = {size / 2, size / 2};
    add(milton.canvas->working_layer, 0, {1, 0, 0}, 1, 1, {size / 2 - 1, size / 2}, {size / 2 + 1, size / 2});
    Stroke* wide = get(&milton.canvas->working_layer->strokes, 0);
    wide->brush.radius = (i64)INT32_MAX + 65537;
    wide->bounding_rect = bounding_box_for_stroke(wide);
    for ( int shape = BrushShape_ROUND; shape <= BrushShape_RECTANGLE; ++shape ) {
        for ( int soft = 0; soft <= 1; ++soft ) {
            wide->brush.shape = shape;
            wide->flags = soft ? StrokeFlag_DISTANCE_TO_OPACITY : 0;
            gpu_free_strokes(wide, 1, renderer);
            render();
            u8 result[4] = {};
            pixel(size / 2, size / 2, result);
            check(result[0] > 240 && result[3] > 240,
                  "64-bit brush radii render without signed 32-bit truncation");
        }
    }
    wide->points[1] = wide->points[0];
    wide->brush.shape = BrushShape_RECTANGLE;
    wide->flags = 0;
    wide->bounding_rect = bounding_box_for_stroke(wide);
    gpu_free_strokes(wide, 1, renderer);
    render();
    u8 wide_dot[4] = {};
    pixel(size / 2, size / 2, wide_dot);
    check(wide_dot[0] > 240 && wide_dot[3] > 240, "wide single-point rectangle renders");
    add(milton.canvas->working_layer, StrokeFlag_ERASER, {0, 0, 0}, 1, 1,
        {size / 2 - 1, size / 2}, {size / 2 + 1, size / 2});
    Stroke* wide_eraser = get(&milton.canvas->working_layer->strokes, 1);
    wide_eraser->brush.radius = wide->brush.radius;
    wide_eraser->bounding_rect = bounding_box_for_stroke(wide_eraser);
    render();
    u8 erased[4] = {};
    pixel(size / 2, size / 2, erased);
    check(erased[3] == 0, "64-bit eraser radii remove paint");
    reset_canvas();

    u8* radius_reference = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Wide radius reference");
    u8* radius_result = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Wide radius result");
    auto render_radius_edge = [&](i64 scale, u8* image) {
        reset_canvas();
        view->scale = scale;
        view->zoom_center = {size / 2, size / 2};
        view->pan_center = {32689 * scale, 0};
        Stroke s = {};
        s.id = milton.canvas->stroke_id_count++;
        s.layer_id = milton.canvas->working_layer->id;
        s.brush = default_brush();
        s.brush.radius = 32769 * scale;
        s.brush.pressure_size = 0;
        s.brush.color = {1, 0, 0, 1};
        s.num_points = 2;
        s.points = arena_alloc_array(&milton.canvas->arena, 2, v2l);
        s.pressures = arena_alloc_array(&milton.canvas->arena, 2, f32);
        s.points[0] = {-scale, 0};
        s.points[1] = {scale, 0};
        s.pressures[0] = s.pressures[1] = 1;
        s.bounding_rect = bounding_box_for_stroke(&s);
        layer::layer_push_stroke(milton.canvas->working_layer, s);
        render();
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, image);
    };
    render_radius_edge(32768, radius_reference);
    render_radius_edge(65536, radius_result);
    check(radius_reference[((size_t)(size / 2) * size + size / 2) * 4 + 3] > 240
          && radius_reference[((size_t)(size / 2) * size + size - 1) * 4 + 3] == 0,
          "wide radius edge reference contains paint and empty space");
    int radius_worst = 0;
    for ( size_t i = 0; i < (size_t)size * size * 4; ++i ) {
        radius_worst = max(radius_worst, abs((int)radius_reference[i] - (int)radius_result[i]));
    }
    if ( radius_worst > 2 ) { fprintf(stderr, "Wide radius edge worst difference: %d LSB\n", radius_worst); }
    check(radius_worst <= 2, "64-bit radius preserves the equivalent 32-bit brush edge");
    free(radius_reference);
    free(radius_result);
    reset_canvas();

    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    add(milton.canvas->working_layer, 0, {1, 0, 0}, 1, 1, {-96, size / 2}, {416, size / 2});
    Stroke* zoomed_stroke = get(&milton.canvas->working_layer->strokes, 0);
    render();
    view->scale = 64;
    render();
    u8* zoom_warm_image = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Cached zoom image");
    u8* zoom_cold_image = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Fresh zoom image");
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, zoom_warm_image);
    gpu_free_strokes(zoomed_stroke, 1, renderer, false);
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, zoom_cold_image);
    u8 cold_zoom[4] = {};
    pixel(size / 2, size / 2, cold_zoom);
    int zoom_worst = 0;
    for ( size_t i = 0; i < (size_t)size * size * 4; ++i ) {
        zoom_worst = max(zoom_worst, abs((int)zoom_warm_image[i] - (int)zoom_cold_image[i]));
    }
    check(cold_zoom[3] > 0, "zoomed-out thin stroke contributes antialiasing");
    check(zoom_worst <= 1, "zoomed-out cached geometry retains its antialiasing");
    free(zoom_warm_image);
    free(zoom_cold_image);
    u64 revision = get_render_element(zoomed_stroke->render_handle)->revision;
    u64 content_revision = zoomed_stroke->content_revision;
    view->scale = 65;
    render();
    u64 larger_revision = get_render_element(zoomed_stroke->render_handle)->revision;
    check(larger_revision != revision, "crossing the padding scale rebuilds geometry");
    check(zoomed_stroke->content_revision == content_revision,
          "zoom-dependent geometry rebuilding does not change stroke content");
    view->scale = 96;
    render();
    check(get_render_element(zoomed_stroke->render_handle)->revision == larger_revision,
          "zoom changes within the padding scale reuse geometry");
    view->scale = 32;
    render();
    check(get_render_element(zoomed_stroke->render_handle)->revision == larger_revision,
          "zooming in reuses sufficiently padded geometry");
    reset_canvas();

    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    Stroke distant = {};
    distant.id = milton.canvas->stroke_id_count++;
    distant.layer_id = milton.canvas->working_layer->id;
    distant.brush = default_brush();
    distant.brush.radius = 24;
    distant.brush.pressure_size = 0;
    distant.brush.color = {1, 0, 0, 1};
    distant.num_points = 4;
    distant.points = arena_alloc_array(&milton.canvas->arena, 4, v2l);
    distant.pressures = arena_alloc_array(&milton.canvas->arena, 4, f32);
    distant.points[0] = {-5000000000LL, -5000000000LL};
    distant.points[1] = {4294967296LL, 0};
    distant.points[2] = {4294967696LL, 0};
    distant.points[3] = {5000000000LL, -5000000000LL};
    for ( int i = 0; i < distant.num_points; ++i ) { distant.pressures[i] = 1; }
    distant.bounding_rect = bounding_box_for_stroke(&distant);
    layer::layer_push_stroke(milton.canvas->working_layer, distant);
    render();
    u8* phantom = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Distant stroke image");
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, phantom);
    bool phantom_visible = false;
    for ( size_t i = 3; i < (size_t)size * size * 4; i += 4 ) { phantom_visible |= phantom[i] != 0; }
    check(!phantom_visible, "distant stroke endpoints do not wrap into the visible viewport");
    free(phantom);
    reset_canvas();

    u8* origin_image = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Render origin reference");
    u8* translated_image = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Render origin result");
    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    view->angle = 0.17288072407245636f;
    add(milton.canvas->working_layer, StrokeFlag_DISTANCE_TO_OPACITY, {1, 0, 0}, 1, 6, {80, 160}, {240, 160});
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, origin_image);
    check(origin_image[((size_t)(size / 2) * size + size / 2) * 4 + 3] > 100,
          "render-origin reference contains visible paint");
    reset_canvas();
    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {17823855, -41081297};
    view->angle = 0.17288072407245636f;
    add(milton.canvas->working_layer, StrokeFlag_DISTANCE_TO_OPACITY, {1, 0, 0}, 1, 6, {80, 160}, {240, 160});
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, translated_image);
    int origin_worst = 0;
    for ( size_t i = 0; i < (size_t)size * size * 4; ++i ) {
        origin_worst = max(origin_worst, abs((int)origin_image[i] - (int)translated_image[i]));
    }
    if ( origin_worst > 2 ) { fprintf(stderr, "Translated render worst difference: %d LSB\n", origin_worst); }
    check(origin_worst <= 2, "render precision is preserved away from the canvas origin");
    reset_canvas();
    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {6000000012345LL, -5000000067890LL};
    view->angle = 0.17288072407245636f;
    add(milton.canvas->working_layer, StrokeFlag_DISTANCE_TO_OPACITY, {1, 0, 0}, 1, 6, {80, 160}, {240, 160});
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, translated_image);
    origin_worst = 0;
    for ( size_t i = 0; i < (size_t)size * size * 4; ++i ) {
        origin_worst = max(origin_worst, abs((int)origin_image[i] - (int)translated_image[i]));
    }
    if ( origin_worst > 2 ) { fprintf(stderr, "Distant render worst difference: %d LSB\n", origin_worst); }
    check(origin_worst <= 2, "render origins support large 64-bit canvas positions");
    reset_canvas();
    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {16380, 0};
    add(milton.canvas->working_layer, StrokeFlag_DISTANCE_TO_OPACITY, {1, 0, 0}, 1, 6, {80, 160}, {240, 160});
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, origin_image);
    view->pan_center.x += 8;
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, translated_image);
    origin_worst = 0;
    for ( int y = 0; y < size; ++y ) {
        for ( int x = 0; x < size - 2; ++x ) {
            for ( int c = 0; c < 4; ++c ) {
                size_t at = ((size_t)y * size + x) * 4 + c;
                origin_worst = max(origin_worst, abs((int)origin_image[at + 8] - (int)translated_image[at]));
            }
        }
    }
    if ( origin_worst > 2 ) { fprintf(stderr, "Rebased pan worst difference: %d LSB\n", origin_worst); }
    check(origin_worst <= 2, "crossing a render-origin boundary recooks cached geometry");
    free(origin_image);
    free(translated_image);
    reset_canvas();

    Layer* lower = milton.canvas->working_layer;
    add(lower, 0, {0, 0, 1}, 1, 12, {40, 100}, {280, 100});
    milton_new_layer(&milton);
    Layer* upper = milton.canvas->working_layer;
    add(upper, 0, {1, 0, 0}, 1, 12, {40, 100}, {280, 100});
    add(upper, StrokeFlag_ERASER, {}, 1, 20, {80, 100}, {240, 100});
    render();
    u8 p[4] = {};
    pixel(160, 100, p);
    if ( !(p[2] > 240 && p[0] < 15 && p[3] > 240) ) { fprintf(stderr, "Hard eraser pixel: %u %u %u %u\n", p[0], p[1], p[2], p[3]); }
    check(p[2] > 240 && p[0] < 15 && p[3] > 240, "opaque eraser reveals the lower layer on transparent output");
    Stroke* eraser = get(&upper->strokes, 1);
    gpu_free_strokes(eraser, 1, renderer);
    eraser->brush.alpha = 0.5f;
    render();
    pixel(160, 100, p);
    if ( !(p[0] >= 120 && p[0] <= 135 && p[2] >= 120 && p[2] <= 135 && p[3] > 240) ) {
        fprintf(stderr, "Partial eraser pixel: %u %u %u %u\n", p[0], p[1], p[2], p[3]);
    }
    check(p[0] >= 120 && p[0] <= 135 && p[2] >= 120 && p[2] <= 135 && p[3] > 240,
          "partial eraser composites the lower layer correctly");

    reset_canvas();
    Layer* layer = milton.canvas->working_layer;
    add(layer, 0, {1, 0, 0}, 0.02f, 4, {30, 45}, {90, 45});
    add(layer, 0, {1, 0, 0}, 1, 4, {40, 90}, {120, 90});
    add(layer, StrokeFlag_ERASER, {}, 1, 20, {30, 90}, {130, 90});
    add(layer, 0, {1, 0, 0}, 0.02f, 4, {30, 200}, {290, 200}, true);
    add(layer, 0, {0, 1, 0}, 1, 4, {180, 200}, {290, 200});
    add(layer, 0, {1, 0, 0}, 1, 4, {40, 260}, {120, 260});
    add(layer, 0, {0, 0, 1}, 1, 20, {30, 260}, {130, 260});
    const size_t image_bytes = (size_t)size * size * 4;
    u8* before = (u8*)mlt_calloc(image_bytes, 1, "Optimize test image");
    u8* after = (u8*)mlt_calloc(image_bytes, 1, "Optimize test image");
    u8* zoomed = (u8*)mlt_calloc(image_bytes * 2, 1, "Optimize zoomed test images");
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, before);
    for ( int z = 0; z < 2; ++z ) {
        view->scale = z == 0 ? 32002 : 65536;
        render();
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, zoomed + z * image_bytes);
    }
    view->scale = 16001;
    render();
    push(&milton.canvas->history, HistoryElement{});
    begin(OptScope_LAYER);
    opt_step(&milton);
    opt_step(&milton);
    check(layer->strokes.count == 7 && milton.canvas->history.count == 1, "staging does not change canvas or history");
    opt_free(&g_opt);
    check(layer->strokes.count == 7 && !(milton.flags & MiltonStateFlags_AUTOSAVE_BLOCKED), "cancellation leaves canvas unchanged");
    i32 next_id = milton.canvas->stroke_id_count;
    milton.canvas->stroke_id_count = INT_MAX;
    begin(OptScope_LAYER);
    finish();
    check(g_opt.too_many_strokes && layer->strokes.count == 7 && milton.canvas->history.count == 1
          && !(milton.flags & MiltonStateFlags_AUTOSAVE_BLOCKED), "identifier overflow rejects the complete operation");
    opt_free(&g_opt);
    milton.canvas->stroke_id_count = next_id;
    begin(OptScope_LAYER);
    finish();
    check(g_opt.removed_strokes == 3 && g_opt.removed_erasers == 1 && g_opt.cut_strokes == 1,
          "removes faint, erased and covered paint, prunes eraser, and trims partially obscured paint");
    check(layer->strokes.count == 3 && milton.canvas->history.count == 0
          && (milton.flags & MiltonStateFlags_AUTOSAVE_BLOCKED), "apply clears history and pauses autosave");
    Stroke* piece = get(&layer->strokes, 0);
    check(piece->angles && piece->num_points >= 2 && piece->pressures[0] > 0.25f && piece->angles[0] > 0.0f
          && piece->pressures[piece->num_points - 1] == 0.75f && fabsf(piece->angles[piece->num_points - 1] - 1.0f) < 0.001f,
          "trimmed vector piece preserves interpolated pressure and tilt");
    opt_free(&g_opt);
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, after);
    int worst = 0;
    for ( size_t i = 0; i < image_bytes; ++i ) { worst = max(worst, abs((int)before[i] - (int)after[i])); }
    check(worst <= 13, "transparent image changes by no more than the chosen 5% threshold");
    for ( int z = 0; z < 2; ++z ) {
        view->scale = z == 0 ? 32002 : 65536;
        render();
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, before);
        int zoom_worst = 0;
        for ( size_t i = 0; i < image_bytes; ++i ) { zoom_worst = max(zoom_worst, abs((int)zoomed[z * image_bytes + i] - (int)before[i])); }
        fprintf(stdout, "Optimizer zoom scale %lld: worst difference %d LSB\n", (long long)view->scale, zoom_worst);
        check(zoom_worst <= 13, "optimized canvas remains within threshold when zoomed out");
    }
    view->scale = 16001;
    render();
    free(zoomed);
#if defined(_WIN32)
    PATH_CHAR temp_dir[MAX_PATH] = {}, temp_file[MAX_PATH] = {};
    bool have_temp = GetTempPathW(MAX_PATH, temp_dir) > 0 && GetTempFileNameW(temp_dir, L"mlo", 0, temp_file) != 0;
    check(have_temp, "create a unique temporary file for save/load");
    if ( have_temp ) {
        PATH_CHAR* saved_path = milton.persist->mlt_file_path;
        milton.persist->mlt_file_path = temp_file;
        bool saved = milton_save(&milton) > 0 && !(milton.flags & MiltonStateFlags_LAST_SAVE_FAILED);
        check(saved, "save optimized strokes");
        if ( saved ) {
            milton_load(&milton, false, false);
            layer = milton.canvas->working_layer;
            Stroke* loaded = layer->strokes.count ? get(&layer->strokes, 0) : NULL;
            check(loaded && loaded->angles && loaded->num_points >= 2 && loaded->pressures[0] > 0.25f
                  && loaded->angles[0] > 0.0f, "reload trimmed pressure and tilt samples");
            render();
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, before);
            check(memcmp(before, after, image_bytes) == 0, "save/load preserves optimized pixels");
        }
        milton.persist->mlt_file_path = saved_path;
        check(DeleteFileW(temp_file) != 0, "remove temporary save/load fixture");
    }
#endif
    free(before);
    free(after);
    pixel(50, 45, p);
    check(p[3] == 0, "faint region removed from transparent output");
    pixel(250, 200, p);
    if ( !(p[1] > 240 && p[3] > 240) ) { fprintf(stderr, "Overlapping paint pixel: %u %u %u %u\n", p[0], p[1], p[2], p[3]); }
    check(p[1] > 240 && p[3] > 240, "visible overlapping paint remains");

    reset_canvas();
    layer = milton.canvas->working_layer;
    add(layer, 0, {1, 0, 0}, 0.2f, 4, {40, 100}, {120, 100});
    add(layer, StrokeFlag_ERASER, {}, 0.8f, 20, {30, 100}, {130, 100});
    add(layer, StrokeFlag_ERASER, {}, 0.8f, 20, {30, 100}, {130, 100});
    begin(OptScope_LAYER);
    finish();
    check(layer->strokes.count == 0 && g_opt.removed_strokes == 1 && g_opt.removed_erasers == 2,
          "repeated soft erasers can reduce opacity below the threshold");
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    add(layer, 0, {1, 0, 0}, 0.0f, 4, {40, 100}, {120, 100});
    add(layer, 0, {1, 0, 0}, 0.01f, 4, {40, 220}, {120, 220});
    begin(OptScope_LAYER);
    g_opt.min_pct = 0.0f;
    finish();
    check(layer->strokes.count == 1 && get(&layer->strokes, 0)->brush.color.a > 0.0f,
          "zero threshold removes only proved-invisible paint");
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    view->scale = 1024;
    add(layer, 0, {1, 0, 0}, 1, 4, {30, 55}, {130, 55});
    add(layer, StrokeFlag_ERASER, {}, 1, 20, {30, 55}, {130, 55});
    view->scale = 65536;
    render();
    u8 coarse_before[4] = {};
    pixel(0, 0, coarse_before);
    check(coarse_before[3] > 13, "zoomed-out fixture actually exposes erased paint");
    view->scale = 1024;
    begin(OptScope_LAYER);
    finish();
    opt_free(&g_opt);
    view->scale = 65536;
    render();
    u8 coarse_after[4] = {};
    pixel(0, 0, coarse_after);
    check(abs((int)coarse_before[3] - (int)coarse_after[3]) <= 13,
          "an apparently erased stroke that reappears when zoomed out is retained");
    view->scale = 1024;

    reset_canvas();
    layer = milton.canvas->working_layer;
    add(layer, 0, {1, 0, 0}, 0.02f, 4, {20, 150}, {300, 150}, true);
    add(layer, 0, {0, 1, 0}, 1, 4, {20, 150}, {95, 150});
    add(layer, 0, {0, 1, 0}, 1, 4, {225, 150}, {300, 150});
    begin(OptScope_LAYER);
    finish();
    check(g_opt.cut_strokes == 1 && layer->strokes.count == 4, "a faint middle section splits a vector stroke");
    if ( layer->strokes.count == 4 ) {
        Stroke* left = get(&layer->strokes, 0);
        Stroke* right = get(&layer->strokes, 1);
        check(left->angles && right->angles && left->pressures[left->num_points - 1] < right->pressures[0]
              && left->angles[left->num_points - 1] < right->angles[0], "both surviving pieces retain tilt and pressure");
    }
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    layer->alpha = 0.5f;
    add(layer, 0, {1, 0, 0}, 0.08f, 5, {40, 100}, {280, 100});
    begin(OptScope_LAYER);
    g_opt.min_pct = 1.0f;
    finish();
    check(layer->strokes.count == 1, "content above a lower threshold is retained");
    opt_free(&g_opt);
    begin(OptScope_LAYER);
    finish();
    check(layer->strokes.count == 0, "layer opacity participates in the selected-layer threshold");
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    view->angle = 0.55f;
    view->flipped = 1;
    add(layer, 0, {1, 0, 0}, 0.02f, 4, {-100, 100}, {200, 100});
    begin(OptScope_VIEW);
    finish();
    check(g_opt.cut_strokes == 1 && layer->strokes.count == 1
          && canvas_to_raster(view, get(&layer->strokes, 0)->points[0]).x < 0,
          "rotated and flipped view scope retains offscreen parts of a faint stroke");
    opt_free(&g_opt);

    reset_canvas();
    lower = milton.canvas->working_layer;
    add(lower, 0, {1, 0, 0}, 0.03f, 8, {40, 100}, {280, 100});
    add(lower, 0, {1, 0, 0}, 0.02f, 4, {40, 180}, {280, 180});
    milton_new_layer(&milton);
    upper = milton.canvas->working_layer;
    add(upper, 0, {0, 0, 1}, 0.03f, 8, {40, 100}, {280, 100});
    begin(OptScope_CANVAS);
    finish();
    check(lower->strokes.count == 1 && upper->strokes.count == 1,
          "canvas scope retains overlapping faint layers whose combined opacity exceeds the threshold");
    opt_free(&g_opt);

    reset_canvas();
    lower = milton.canvas->working_layer;
    add(lower, 0, {1, 0, 0}, 0.01f, 5, {40, 100}, {280, 100});
    lower->flags &= ~LayerFlags_VISIBLE;
    milton_new_layer(&milton);
    upper = milton.canvas->working_layer;
    add(upper, StrokeFlag_BLUR, {}, 1, 5, {40, 100}, {280, 100});
    begin(OptScope_CANVAS);
    finish();
    check(g_opt.skipped_layers == 2 && lower->strokes.count == 1 && upper->strokes.count == 1,
          "hidden layers and blur dependencies are retained");
    opt_free(&g_opt);

    reset_canvas();
    lower = milton.canvas->working_layer;
    add(lower, 0, {1, 0, 0}, 0.01f, 5, {40, 100}, {280, 100});
    milton_new_layer(&milton);
    upper = milton.canvas->working_layer;
    add(upper, StrokeFlag_ERASER, {}, 1, 10, {40, 100}, {280, 100});
    check(layer_merge_down(&milton), "create grouped layer");
    begin(OptScope_LAYER);
    finish();
    check(g_opt.skipped_layers == 1 && lower->strokes.count == 1 && lower->groups
          && g_opt.removed_erasers == 1,
          "an eraser cannot affect paint in a sibling merged group");
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    LayerGroup sibling = {}, parent = {}, child = {};
    sibling.id = 1; sibling.alpha = 1; sibling.next = &child;
    parent.id = 3; parent.alpha = 1; parent.span = 1; child.next = &parent;
    child.id = 2; child.alpha = 1;
    layer->groups = &sibling;
    auto add_group = [&](int group, u32 flags, int y) {
        add(layer, flags, {1, 0, 0}, 1, 4, {40, y}, {280, y});
        get(&layer->strokes, layer->strokes.count - 1)->group_id = group;
    };
    add_group(1, StrokeFlag_DISTANCE_TO_OPACITY, 80);
    add_group(3, StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, 80);
    add_group(3, StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, 160);
    add_group(3, StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, 240);
    add_group(3, StrokeFlag_BLUR | StrokeFlag_DISTANCE_TO_OPACITY, 240);
    add_group(3, StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, 240);
    add_group(2, StrokeFlag_DISTANCE_TO_OPACITY, 160);
    u8* group_before = (u8*)mlt_calloc(image_bytes * 3, 1, "Optimize group reference");
    u8* group_after = (u8*)mlt_calloc(image_bytes, 1, "Optimize group result");
    for ( int z = 0; z < 3; ++z ) {
        view->scale = z == 0 ? 16001 : z == 1 ? 32002 : 65536;
        render();
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, group_before + z * image_bytes);
    }
    view->scale = 16001;
    begin(OptScope_LAYER);
    finish();
    check(g_opt.removed_erasers == 2 && layer->strokes.count == 5,
          "group erasers respect siblings, descendants and the order of blur strokes");
    opt_free(&g_opt);
    for ( int z = 0; z < 3; ++z ) {
        view->scale = z == 0 ? 16001 : z == 1 ? 32002 : 65536;
        render();
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, group_after);
        check(memcmp(group_before + z * image_bytes, group_after, image_bytes) == 0,
              "removing unused grouped erasers preserves pixels at multiple zoom levels");
    }
    free(group_before);
    free(group_after);
    view->scale = 16001;

    reset_canvas();
    layer = milton.canvas->working_layer;
    LayerGroup geometry_group = {};
    geometry_group.id = 1; geometry_group.alpha = 1;
    layer->groups = &geometry_group;
    add(layer, StrokeFlag_DISTANCE_TO_OPACITY, {1, 0, 0}, 1, 4, {30, 30}, {250, 250});
    get(&layer->strokes, 0)->group_id = 1;
    add(layer, StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, {}, 1, 4, {30, 60}, {250, 280});
    get(&layer->strokes, 1)->group_id = 1;
    begin(OptScope_LAYER);
    while ( g_opt.phase == 2 && g_opt.stage < 3 ) { opt_step(&milton); }
    check(g_opt.removed_erasers == 1 && layer->strokes.count == 2,
          "disjoint feathered paths are detected despite overlapping bounds");
    opt_free(&g_opt);
    check(layer->strokes.count == 2, "cancelling grouped eraser pruning leaves strokes intact");
    get(&layer->strokes, 0)->flags = 0;
    get(&layer->strokes, 1)->flags = StrokeFlag_ERASER;
    begin(OptScope_LAYER);
    finish();
    check(g_opt.removed_erasers == 0 && layer->strokes.count == 2,
          "hard strokes retain the maximum-zoom antialiasing margin");
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    LayerGroup effect_parent = {}, effect_child = {};
    LayerEffect effect = {};
    effect_parent.id = 2; effect_parent.alpha = 1; effect_parent.span = 1; effect_child.next = &effect_parent;
    effect_child.id = 1; effect_child.alpha = 1; effect_child.effects = &effect;
    layer->groups = &effect_child;
    add_group(1, 0, 80);
    add_group(2, StrokeFlag_ERASER, 240);
    begin(OptScope_LAYER);
    finish();
    check(g_opt.removed_erasers == 0 && layer->strokes.count == 2,
          "descendant effects prevent unsafe eraser pruning");
    opt_free(&g_opt);
    layer->groups = NULL;

    fprintf(passed ? stdout : stderr, "Optimizer scopes, conservative trimming, cancellation and eraser compositing: %s\n", passed ? "passed" : "FAILED");
    gpu_free_strokes(renderer, milton.canvas);
    gpu_release_data(renderer);
    arena_free(&milton.root_arena);
    passed=passed && test_mask_fill(window);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

extern "C" int
main(int argc, char** argv)
{
    if ((argc==2 || argc==3) && !strcmp(argv[1],"--deep-transform"))
        return test_deep_transform(argc==3 ? argv[2] : nullptr) ? 0 : 1;
    if (argc==2 && !strcmp(argv[1],"--compact")) return test_compact() ? 0 : 1;
    if (argc==4 && (!strcmp(argv[1],"--compact-copy") || !strcmp(argv[1],"--clean-copy")))
        return test_compact_copy(argv[2],argv[3],!strcmp(argv[1],"--clean-copy")) ? 0 : 1;
    if (argc==2 && !strcmp(argv[1],"--generate-extended-benchmarks")) return generate_benchmark_canvases(true) ? 0 : 1;
    if (argc==2 && !strcmp(argv[1],"--generate-benchmarks")) return generate_benchmark_canvases() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1],"--vulkan-only") == 0) {
        return test_vulkan_presenter(false) ? 0 : 1;
    }
    if (argc == 2 && strcmp(argv[1],"--vulkan") == 0) {
        return test_vulkan_presenter() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--framework") == 0 ) {
        bool ok = test_framework();
        printf("Framework, MLTA, pen and localization %s\n", ok ? "passed" : "FAILED");
        return ok ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--shortcuts") == 0 ) {
        return test_input_priority() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--bristle") == 0 ) {
        return test_bristle() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--long-segment-precision") == 0 ) {
        return test_long_segment_precision() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--long-segment-tools") == 0 ) {
        return test_long_segment_tools() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--large-layer-blur") == 0 ) {
        return test_large_layer_blur() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--liquefy") == 0 ) {
        return test_liquefy() && test_liquefy_preview() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--selection-wide-transform") == 0 ) {
        return test_selection_wide_transform() ? 0 : 1;
    }
    if ( argc == 2 && (strcmp(argv[1], "--membrane") == 0 || strcmp(argv[1], "--magic-wand") == 0) ) {
        return test_membrane() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--export-resolution") == 0 ) {
        return test_export_resolution() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--lasso-precision") == 0 ) {
        return test_lasso_precision() && test_selection_mask_region() && test_selection_export_mask() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--legacy-resolution-migration") == 0 ) {
        return test_legacy_resolution_migration() && test_deep_zoom_documents() ? 0 : 1;
    }
    if (argc==2 && !strcmp(argv[1],"--infinite-canvas")) return test_infinite_document() ? 0 : 1;
    if ( argc == 2 && strcmp(argv[1], "--deep-zoom-documents") == 0 ) {
        return test_deep_zoom_documents() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--canvas-precision") == 0 ) {
        return test_canvas_precision() && test_five_point_strokes() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--optimize") == 0 ) {
        return test_optimize() ? 0 : 1;
    }
    if (argc==2 && !strcmp(argv[1],"--backend-switch")) return test_backend_switch() ? 0 : 1;
    if ( argc == 2 && strcmp(argv[1], "--flight-path") == 0 ) {
        return test_flight_path() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--panel-docking") == 0 ) {
        return test_panel_docking() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--background-picker") == 0 ) {
        return test_background_picker_deferred() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--merge-down") == 0 ) {
        return test_merge_down() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--merge-down-v14") == 0 ) {
        return test_merge_down(true) ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--navigation-drawing") == 0 ) {
        return test_navigation_drawing() ? 0 : 1;
    }
    if ( argc == 3 && strcmp(argv[1], "--merge-canvas") == 0 ) {
        return test_profile_canvas(argv[2], true) ? 0 : 1;
    }
    if ( argc == 3 && strcmp(argv[1], "--migration-canvas") == 0 ) {
        return test_profile_canvas(argv[2], false, true) ? 0 : 1;
    }
    if ( argc == 4 && strcmp(argv[1], "--profile-open-preview") == 0 ) {
        return test_profile_canvas(argv[2], false, false, false, false, nullptr, 0, false, argv[3]) ? 0 : 1;
    }
    if (argc==4 && (!strcmp(argv[1],"--profile-live-left") || !strcmp(argv[1],"--profile-live-right")
                    || !strcmp(argv[1],"--profile-fast-drag") || !strcmp(argv[1],"--profile-force-refresh")
                    || !strcmp(argv[1],"--profile-edits") || !strcmp(argv[1],"--profile-geometry")))
        return test_profile_canvas(argv[3],false,false,false,false,nullptr,0,false,nullptr,argv[2],false,argv[1]) ? 0 : 1;
    if (argc==6 && !strcmp(argv[1],"--capture-parity"))
        return test_profile_canvas(argv[3],false,false,false,false,nullptr,0,false,nullptr,argv[2],false,argv[4],argv[5]) ? 0 : 1;
    if (argc==4 && (!strcmp(argv[1],"--profile-pen") || !strcmp(argv[1],"--profile-infinite") || !strcmp(argv[1],"--profile-bookmarks")))
        return test_profile_canvas(argv[3],false,false,false,false,nullptr,0,false,nullptr,argv[2],true,argv[1]) ? 0 : 1;
    if (argc==4 && !strcmp(argv[1],"--profile-navigation"))
        return test_profile_canvas(argv[3],false,false,false,false,nullptr,0,false,nullptr,argv[2],true) ? 0 : 1;
    if (argc==4 && !strcmp(argv[1],"--profile-blur-zoom"))
        return test_profile_canvas(argv[3],false,false,false,false,nullptr,0,false,nullptr,argv[2]) ? 0 : 1;
    if ( argc == 3 && strcmp(argv[1], "--profile-canvas") == 0 ) {
        return test_profile_canvas(argv[2]) ? 0 : 1;
    }
    if ( argc == 3 && strcmp(argv[1], "--profile-bristles") == 0 ) {
        return test_profile_canvas(argv[2], false, false, true) ? 0 : 1;
    }
    if ( argc == 3 && strcmp(argv[1], "--profile-bristle-zoom") == 0 ) {
        return test_profile_canvas(argv[2], false, false, false, false, nullptr, 0, true) ? 0 : 1;
    }
    if ( argc == 3 && strcmp(argv[1], "--profile-bristle-latency") == 0 ) {
        return test_profile_canvas(argv[2], false, false, false, true) ? 0 : 1;
    }
    if ( argc == 5 && strcmp(argv[1], "--compare-bristle-samples") == 0 ) {
        char* end = nullptr;
        double pixels = strtod(argv[4], &end);
        if ( *end || !(pixels > 0 && pixels <= 1) ) {
            fprintf(stderr, "Expected a positive pixel tolerance up to 1\n");
            return 1;
        }
        return test_profile_canvas(argv[2], false, false, false, false, argv[3], pixels) ? 0 : 1;
    }
    if ( argc == 4 && strcmp(argv[1], "--compare-bristle-subpixel") == 0 ) {
        return test_profile_canvas(argv[2], false, false, false, false, argv[3]) ? 0 : 1;
    }
#if MILTON_HARDWARE_BRUSH_CURSOR
    if ( argc == 2 && strcmp(argv[1], "--brush-cursor") == 0 ) {
        return test_brush_cursor() ? 0 : 1;
    }
#endif
    if ( argc == 2 && strcmp(argv[1], "--tile-cache") == 0 ) {
        return test_tile_cache() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--eyedropper-preview") == 0 ) {
#if defined(_WIN32)
        if ( !test_windows_ink() ) { return 1; }
#endif
        return test_eyedropper_preview() ? 0 : 1;
    }
#if defined(_WIN32)
    if ( argc == 2 && strcmp(argv[1], "--tablet-focus") == 0 ) {
        return test_windows_ink() && test_native_pen_history() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--vram-stats") == 0 ) {
        return test_vram_stats() ? 0 : 1;
    }
#endif
    if ( argc == 2 && strcmp(argv[1], "--spectral-blur-performance") == 0 ) {
        return test_blur(true, false, true) && test_blur(true, true, true) ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--blur-performance") == 0 ) {
        return test_navigation_preview() && test_input_priority() && test_brush_resize_priority()
               && test_blur(true) && test_blur(true, true) ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--blur") == 0 ) {
        bool ui = test_blur_tool_ui();
        bool gpu = test_blur();
        bool continuous = test_blur_continuous();
        return ui && gpu && continuous ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--bitmap-brush") == 0 ) {
        return test_bitmap_brush() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--brush-library") == 0 ) {
        return test_brush_library() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--preset-preview") == 0 ) {
        return test_preset_preview() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--tool-pressure") == 0 ) {
        return test_tool_pressure_persistence() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--tilt-smoothing") == 0 ) {
        return test_tilt_stroke() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--tilt") == 0 ) {
#if defined(_WIN32)
        if ( !test_windows_ink() ) { return 1; }
#endif
        return test_tilt_stroke() && test_tool_pressure_persistence() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--preserve-opacity-settings") == 0 ) {
        bool compatibility = test_preserve_opacity_settings();
        bool persistence = test_settings_startup_persistence();
        return compatibility && persistence ? 0 : 1;
    }
#if defined(_WIN32)
    if ( !test_windows_ink() || !test_native_pen_history() ) { return 1; }
#endif
    if ( !test_picker_slider_input() ) { return 1; }
    if ( !test_hud_picker() ) { return 1; }
    if ( !test_brush_resize_by_distance() ) { return 1; }
    if ( !test_flight_path() ) { return 1; }
    return test_save_load() ? 0 : 1;
}
