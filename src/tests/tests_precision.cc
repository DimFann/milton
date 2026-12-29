static bool
test_long_segment_tools()
{
    if ( !SDL_Init(SDL_INIT_VIDEO) ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 128;
    SDL_Window* window = SDL_CreateWindow("Long segment tools", size, size,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize long segment tools OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DestroyContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    CanvasView* view = milton.view;
    view->scale = 4;
    view->pan_center = {};
    RenderBackend* r = milton.renderer;
    bool passed = gpu_init(r, view, &milton.gui->picker);
    if ( !passed ) {
        fprintf(stderr, "Cannot initialize long segment tools renderer\n");
        arena_free(&milton.root_arena);
        SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    gpu_resize(r, view);
    glViewport(0, 0, size, size);
    Layer* layer = milton.canvas->working_layer;
    {
        gpu_update_canvas(r, milton.canvas, view);
        v2l points[] = {raster_to_canvas(view, {39, 64}), raster_to_canvas(view, {88, 64})};
        f32 pressures[] = {1, 1};
        Stroke rect = {};
        rect.id = milton.canvas->stroke_id_count++;
        rect.layer_id = layer->id;
        rect.points = points;
        rect.pressures = pressures;
        rect.num_points = 2;
        rect.brush = default_brush();
        rect.brush.shape = BrushShape_RECTANGLE;
        rect.brush.shape_aspect = 0.6f;
        rect.brush.shape_axis_x = 1;
        rect.brush.shape_axis_y = 0;
        rect.brush.pressure_size = 0;
        rect.brush.radius = 20 * view->scale;
        rect.brush.color = to_premultiplied(v3f{1, 0, 0}, 1);
        rect.bounding_rect = bounding_box_for_stroke(&rect);
        Stroke* drawn = layer::layer_push_stroke(layer, rect);

        auto render_rounded_rect = [&](f32 corner, f32 hardness) {
            drawn->brush.corner_radius = corner;
            drawn->brush.hardness = hardness;
            drawn->flags = hardness < k_max_hardness ? StrokeFlag_DISTANCE_TO_OPACITY : 0;
            gpu_free_strokes(drawn, 1, r);
            gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                        &milton.working_stroke, 0, 0, size, size);
            gpu_render_canvas(r, 0, 0, size, size, 0);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        };
        auto alpha = [&](i32 x, i32 y) {
            u8 pixel[4] = {};
            glReadPixels(x, size - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
            return (int)pixel[3];
        };
        render_rounded_rect(0, k_max_hardness);
        const bool sharp = alpha(106, 74) >= 250;
        render_rounded_rect(1, k_max_hardness);
        const bool rounded = alpha(106, 74) <= 5 && alpha(106, 64) >= 250 && alpha(64, 74) >= 250;
        render_rounded_rect(0, 4);
        const int soft_side = alpha(64, 70);
        render_rounded_rect(0.7f, 4);
        bool bridges = abs(alpha(64, 70) - soft_side) <= 2 && soft_side > 0 && soft_side < 250;
        for ( i32 x = 39; x <= 88; ++x ) { bridges &= alpha(x, 64) >= 250; }

        // Read the new brush record and a legacy record from the same fixture.
        FILE* file = tmpfile();
        Brush restored[2] = {};
        bool persisted = false;
        if ( file ) {
            begin_data_tracking();
            persisted = write_brushes(&drawn->brush, 1, file, MLT_VERSION_ROUNDED_RECT)
                        && write_brushes(&drawn->brush, 1, file, MLT_VERSION_WIDE_BRUSH);
            rewind(file);
            persisted = persisted && read_brushes(&restored[0], 1, file, MLT_VERSION_ROUNDED_RECT)
                        && read_brushes(&restored[1], 1, file, MLT_VERSION_WIDE_BRUSH)
                        && restored[0].corner_radius == 0.7f && restored[1].corner_radius == 0;
            fclose(file);
        }
        if ( !sharp || !rounded || !bridges || !persisted ) {
            fprintf(stderr, "Rounded rectangle FAILED: sharp %d, corners %d, bridge %d, persisted %d.\n",
                    sharp, rounded, bridges, persisted);
            passed = false;
        }
        gpu_free_strokes(drawn, 1, r);
        pop(&layer->strokes);
        list_refresh_bounds(layer);
    }
    {
        InfiniteDabFixture fixture;
        fixture.stroke.id = milton.canvas->stroke_id_count++;
        fixture.stroke.layer_id = layer->id;
        auto* drawn = layer::layer_push_stroke(layer,fixture.stroke);
        CanvasView before = *view;
        view->scale = 1024;
        view->zoom_center = {64,64};
        gpu_update_canvas(r,milton.canvas,view);
        gpu_clip_strokes_and_update(&milton.root_arena,r,view,view->scale,layer,
                                    &milton.working_stroke,0,0,size,size);
        gpu_render_canvas(r,0,0,size,size,0);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        std::vector<u8> pixels(size*size*4);
        glReadPixels(0,0,size,size,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        passed &= InfiniteDabFixture::valid(pixels.data(),true);
        gpu_free_strokes(drawn,1,r);
        pop(&layer->strokes);
        list_refresh_bounds(layer);
        *view = before;
        gpu_update_canvas(r,milton.canvas,view);
    }
    v2l background_points[5][2] = {};
    f32 background_pressures[5][2] = {};
    for ( int i = 0; i < 5; ++i ) {
        background_points[i][0] = {(i - 2) * 80, -1000};
        background_points[i][1] = {(i - 2) * 80, 1000};
        background_pressures[i][0] = background_pressures[i][1] = 1;
        Stroke background = {};
        background.id = milton.canvas->stroke_id_count++;
        background.layer_id = layer->id;
        background.points = background_points[i];
        background.pressures = background_pressures[i];
        background.num_points = 2;
        background.brush = default_brush();
        background.brush.radius = 24;
        background.brush.pressure_size = 0;
        background.brush.color = to_premultiplied(v3f{0.15f, 0.6f, 0.8f}, 1);
        background.bounding_rect = bounding_box_for_stroke(&background);
        layer::layer_push_stroke(layer, background);
    }
    v2l points[] = {{-4096, -4093}, {4096, 4099}, {}};
    f32 pressures[] = {0.65f, 0.65f, 0.65f};
    Stroke stroke = {};
    stroke.id = milton.canvas->stroke_id_count++;
    stroke.layer_id = layer->id;
    stroke.points = points;
    stroke.pressures = pressures;
    stroke.num_points = 2;
    stroke.brush = default_brush();
    stroke.brush.radius = 28;
    stroke.brush.pressure_size = 1;
    stroke.brush.pressure_size_min = 0.3f;
    stroke.brush.hardness = 3;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    Stroke* saved = layer::layer_push_stroke(layer, stroke);
    u8 baseline[size * size * 4] = {}, reference[size * size * 4] = {}, actual[size * size * 4] = {};
    auto render = [&](u8* pixels) {
        saved->bounding_rect = bounding_box_for_stroke(saved);
        list_refresh_bounds(layer);
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                    &milton.working_stroke, 0, 0, size, size);
        r->replay_valid = false;
        gpu_render_canvas(r, 0, 0, size, size, 0);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    auto draw_tiles = [&](u8* pixels) {
        saved->bounding_rect = bounding_box_for_stroke(saved);
        list_refresh_bounds(layer);
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                    &milton.working_stroke, 0, 0, size, size);
        bool rendered = gpu_render_tile_cache(r, 0, 0, size, size);
        if ( rendered ) {
            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        }
        return rendered;
    };
    struct ToolCase { const char* name; u32 flags; f32 alpha, pressure_a, pressure_b; };
    const ToolCase cases[] = {
        {"hard eraser", StrokeFlag_ERASER, 1, 0.65f, 0.65f},
        {"soft eraser", StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, 0.65f, 0.65f, 0.65f},
        {"pressure eraser", StrokeFlag_ERASER | StrokeFlag_PRESSURE_TO_OPACITY, 0.8f, 0.65f, 0.65f},
        {"soft paint", StrokeFlag_DISTANCE_TO_OPACITY, 0.65f, 0.65f, 0.65f},
        {"pressure paint", StrokeFlag_PRESSURE_TO_OPACITY, 0.8f, 0.65f, 0.65f},
        {"soft blur", StrokeFlag_BLUR | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.65f, 0.65f},
        {"pressure blur", StrokeFlag_BLUR | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.65f, 0.65f, 0.65f},
        {"gradient paint", StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
        {"gradient eraser", StrokeFlag_ERASER | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.9f, 0.2f},
        {"gradient blur", StrokeFlag_BLUR | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
    };
    auto set_pressures = [&](const ToolCase& tool, int cap, bool long_segment) {
        double long_a = cap == 3 ? -28.0 : -5000000000.0;
        double long_b = cap == 4 ? 28.0 : 5000000000.0;
        double x_a = long_segment ? long_a : (cap == 3 ? -28.0 : -4096.0);
        double x_b = long_segment ? long_b : (cap == 4 ? 28.0 : 4096.0);
        pressures[0] = (f32)(tool.pressure_a + (tool.pressure_b - tool.pressure_a) * ((x_a - long_a) / (long_b - long_a)));
        pressures[1] = (f32)(tool.pressure_a + (tool.pressure_b - tool.pressure_a) * ((x_b - long_a) / (long_b - long_a)));
    };
    int total_worst = 0;
    r->tile_cache_unlimited = true;
    for ( const ToolCase& tool : cases ) {
        saved->flags = tool.flags;
        saved->brush.alpha = tool.alpha;
        saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
        int tool_worst = 0;
        for ( int test = 0; test < 5; ++test ) {
            view->angle = test == 1 || test == 2 ? 0.31f : 0;
            view->flipped = test == 2;
            view->pan_center = test == 1 || test == 2 ? v2l{64, -32} : v2l{0, 0};
            gpu_update_canvas(r, milton.canvas, view);
            gpu_free_strokes(saved, 1, r);
            points[0] = {4096, 4099}; points[1] = {8192, 8195};
            render(baseline);
            gpu_free_strokes(saved, 1, r);
            points[0] = {-4096, -4093}; points[1] = {4096, 4099};
            if ( test == 3 ) { points[0] = {-28, -25}; }
            if ( test == 4 ) { points[1] = {28, 31}; }
            set_pressures(tool, test, false);
            render(reference);
            gpu_free_strokes(saved, 1, r);
            points[0] = {-5000000000LL, -4999999997LL};
            points[1] = {5000000000LL, 5000000003LL};
            if ( test == 3 ) { points[0] = {-28, -25}; }
            if ( test == 4 ) { points[1] = {28, 31}; }
            set_pressures(tool, test, true);
            render(actual);
            int changed = 0;
            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                tool_worst = max(tool_worst, abs((int)actual[i] - (int)reference[i]));
                if ( abs((int)baseline[i] - (int)reference[i]) > 2 ) { ++changed; }
            }
            if ( changed < 10 ) {
                fprintf(stderr, "Long segment %s test %d did not visibly affect the background\n", tool.name, test);
                passed = false;
            }
        }
        view->angle = 0;
        view->flipped = 0;
        view->pan_center = {};
        gpu_update_canvas(r, milton.canvas, view);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-4096, -4093}; points[1] = {4096, 4099};
        set_pressures(tool, 0, false);
        bool tile_ok = draw_tiles(reference);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-5000000000LL, -4999999997LL};
        points[1] = {5000000000LL, 5000000003LL};
        set_pressures(tool, 0, true);
        tile_ok = draw_tiles(actual) && tile_ok;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            tool_worst = max(tool_worst, abs((int)actual[i] - (int)reference[i]));
        }
        if ( !tile_ok ) {
            fprintf(stderr, "Long segment %s tile render failed\n", tool.name);
            passed = false;
        }
        total_worst = max(total_worst, tool_worst);
        if ( tool_worst > 2 ) {
            fprintf(stderr, "Long segment %s mismatch: %d LSB\n", tool.name, tool_worst);
            passed = false;
        }
    }
    saved->flags = StrokeFlag_DISTANCE_TO_OPACITY;
    saved->brush.alpha = 0.65f;
    saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, 0.65f);
    pressures[0] = pressures[1] = 0.65f;
    for ( int slope = 1; slope <= 4; ++slope ) {
        view->angle = 0;
        view->flipped = 0;
        view->pan_center = {};
        view->scale = 65536;
        gpu_update_canvas(r, milton.canvas, view);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-5000000000LL, -5000000000LL / (slope + 1) + 3};
        points[1] = {5000000000LL, 5000000000LL / (slope + 1) + 3};
        render(actual);
        RenderElement* element = get_render_element(saved->render_handle);
        u64 revision = element->revision;
        bool clipped = element->precision_clip_extent > 0;
        view->scale = 32768;
        gpu_update_canvas(r, milton.canvas, view);
        render(actual);
        element = get_render_element(saved->render_handle);
        bool reused = element->revision == revision;
        view->scale = 4;
        gpu_update_canvas(r, milton.canvas, view);
        render(actual);
        element = get_render_element(saved->render_handle);
        bool recooked = element->revision != revision;
        gpu_free_strokes(saved, 1, r);
        render(reference);
        int zoom_worst = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            zoom_worst = max(zoom_worst, abs((int)actual[i] - (int)reference[i]));
        }
        total_worst = max(total_worst, zoom_worst);
        if ( !clipped || !reused || !recooked || zoom_worst > 2 ) {
            fprintf(stderr, "Long segment zoom reuse failed for slope %d: clipped %d, reused %d, recooked %d, %d LSB\n",
                    slope, clipped, reused, recooked, zoom_worst);
            passed = false;
        }
    }
    r->disable_display_transitions = true;
    bool worker_ok = gpu_start_canvas_worker(r, window);
    if ( worker_ok ) {
        SDL_SetAtomicInt(&r->canvas_worker->disable_peripheral, 1);
        for ( const ToolCase& tool : cases ) {
            saved->flags = tool.flags;
            saved->brush.alpha = tool.alpha;
            saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
            gpu_free_strokes(saved, 1, r);
            points[0] = {-4096, -4093}; points[1] = {4096, 4099};
            set_pressures(tool, 0, false);
            bool tile_ok = draw_tiles(reference);
            gpu_free_strokes(saved, 1, r);
            points[0] = {-5000000000LL, -4999999997LL};
            points[1] = {5000000000LL, 5000000003LL};
            set_pressures(tool, 0, true);
            saved->bounding_rect = bounding_box_for_stroke(saved);
            list_refresh_bounds(layer);
            gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                        &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
            gpu_render(r, 0, 0, size, size);
            int generation = r->canvas_worker->requested_generation;
            u32 started = SDL_GetTicks();
            while ( SDL_GetAtomicInt(&r->canvas_worker->completed) != generation
                    && (u32)(SDL_GetTicks() - started) < 10000 ) {
                SDL_PumpEvents();
                SDL_Delay(1);
            }
            if ( !tile_ok || SDL_GetAtomicInt(&r->canvas_worker->completed) != generation ) {
                fprintf(stderr, "Long segment %s worker did not finish\n", tool.name);
                worker_ok = false;
                break;
            }
            gpu_render(r, 0, 0, size, size);
            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, actual);
            int worker_worst = 0;
            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                worker_worst = max(worker_worst, abs((int)actual[i] - (int)reference[i]));
            }
            total_worst = max(total_worst, worker_worst);
            if ( worker_worst > 2 ) {
                fprintf(stderr, "Long segment %s worker mismatch: %d LSB\n", tool.name, worker_worst);
                worker_ok = false;
            }
        }
        gpu_stop_canvas_worker(r);
    }
    passed = passed && worker_ok;
    saved->num_points = 3;
    const ToolCase multi_cases[] = {
        {"multi paint", StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
        {"multi eraser", StrokeFlag_ERASER | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
        {"multi blur", StrokeFlag_BLUR | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
    };
    bool multi_worker_ok = gpu_start_canvas_worker(r, window);
    if ( multi_worker_ok ) { SDL_SetAtomicInt(&r->canvas_worker->disable_peripheral, 1); }
    for ( const ToolCase& tool : multi_cases ) {
        saved->flags = tool.flags;
        saved->brush.alpha = tool.alpha;
        saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
        gpu_free_strokes(saved, 1, r);
        points[0] = {4096, 4099}; points[1] = {8192, 8195}; points[2] = {12288, 12291};
        bool tile_ok = draw_tiles(actual);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-4096, -4093}; points[1] = {0, 3}; points[2] = {4096, 4099};
        pressures[0] = (f32)(0.5 + (tool.pressure_a - 0.5) * 4096.0 / 5000000000.0);
        pressures[1] = 0.5f;
        pressures[2] = (f32)(0.5 + (tool.pressure_b - 0.5) * 4096.0 / 5000000000.0);
        render(reference);
        tile_ok = draw_tiles(baseline) && tile_ok;
        int tile_changed = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            if ( abs((int)actual[i] - (int)baseline[i]) > 2 ) { ++tile_changed; }
        }
        gpu_free_strokes(saved, 1, r);
        points[0] = {-5000000000LL, -4999999997LL};
        points[2] = {5000000000LL, 5000000003LL};
        pressures[0] = tool.pressure_a;
        pressures[2] = tool.pressure_b;
        render(actual);
        int multi_worst = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            multi_worst = max(multi_worst, abs((int)actual[i] - (int)reference[i]));
        }
        int direct_worst = multi_worst;
        tile_ok = draw_tiles(actual) && tile_ok;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            multi_worst = max(multi_worst, abs((int)actual[i] - (int)baseline[i]));
        }
        int tile_worst = multi_worst;
        if ( multi_worker_ok ) {
            gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                        &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
            gpu_render(r, 0, 0, size, size);
            int generation = r->canvas_worker->requested_generation;
            u32 started = SDL_GetTicks();
            while ( SDL_GetAtomicInt(&r->canvas_worker->completed) != generation
                    && (u32)(SDL_GetTicks() - started) < 10000 ) {
                SDL_PumpEvents();
                SDL_Delay(1);
            }
            if ( SDL_GetAtomicInt(&r->canvas_worker->completed) != generation ) {
                multi_worker_ok = false;
            } else {
                gpu_render(r, 0, 0, size, size);
                glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
                glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, actual);
                for ( size_t i = 0; i < sizeof(actual); ++i ) {
                    multi_worst = max(multi_worst, abs((int)actual[i] - (int)baseline[i]));
                }
            }
        }
        total_worst = max(total_worst, multi_worst);
        if ( !tile_ok || tile_changed < 10 || !multi_worker_ok || multi_worst > 2 ) {
            fprintf(stderr, "Long segment %s failed: tile %d, changed %d, worker %d, direct %d, tile %d, overall %d LSB\n",
                    tool.name, tile_ok, tile_changed, multi_worker_ok, direct_worst, tile_worst, multi_worst);
            passed = false;
        }
    }
    if ( r->canvas_worker ) { gpu_stop_canvas_worker(r); }

    for ( int orientation = 0; orientation < 2; ++orientation ) {
        view->angle = 0.31f;
        view->flipped = orientation != 0;
        view->pan_center = {64, -32};
        gpu_update_canvas(r, milton.canvas, view);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-4096, -4093}; points[1] = {0, 3}; points[2] = {4096, 4099};
        pressures[0] = pressures[1] = pressures[2] = 0.5f;
        render(reference);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-5000000000LL, -4999999997LL};
        points[2] = {5000000000LL, 5000000003LL};
        pressures[0] = 0.2f; pressures[2] = 0.9f;
        render(actual);
        int orientation_worst = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            orientation_worst = max(orientation_worst, abs((int)actual[i] - (int)reference[i]));
        }
        total_worst = max(total_worst, orientation_worst);
        if ( orientation_worst > 2 ) {
            fprintf(stderr, "Multi-segment rotated/flip %d mismatch: %d LSB\n", orientation, orientation_worst);
            passed = false;
        }
    }
    view->angle = 0;
    view->flipped = 0;
    view->pan_center = {};
    view->scale = 1024;
    gpu_update_canvas(r, milton.canvas, view);
    gpu_free_strokes(saved, 1, r);
    points[0] = {-5000000000LL, -4999999997LL};
    points[1] = {0, 3};
    points[2] = {3000000, 3000003};
    pressures[0] = pressures[1] = pressures[2] = 0.65f;
    render(actual);
    RenderElement* mixed_element = get_render_element(saved->render_handle);
    u64 mixed_revision = mixed_element->revision;
    ClippedSegment mixed_clip;
    bool mixed_initial = gpu_clip_segment(r, saved, 0, &mixed_clip)
                         && !gpu_clip_segment(r, saved, 1, &mixed_clip)
                         && mixed_element->precision_clip_extent > 0;
    view->scale = 900;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    bool mixed_reused = get_render_element(saved->render_handle)->revision == mixed_revision;
    view->scale = 700;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    mixed_element = get_render_element(saved->render_handle);
    bool mixed_recooked = mixed_element->revision != mixed_revision
                          && gpu_clip_segment(r, saved, 1, &mixed_clip);
    mixed_revision = mixed_element->revision;
    render(actual);
    bool mixed_stable = get_render_element(saved->render_handle)->revision == mixed_revision;
    gpu_free_strokes(saved, 1, r);
    render(reference);
    int mixed_worst = 0;
    for ( size_t i = 0; i < sizeof(actual); ++i ) {
        mixed_worst = max(mixed_worst, abs((int)actual[i] - (int)reference[i]));
    }
    if ( !mixed_initial || !mixed_reused || !mixed_recooked || !mixed_stable || mixed_worst > 2 ) {
        fprintf(stderr, "Mixed segment cache failed: initial %d, reused %d, recooked %d, stable %d, %d LSB\n",
                mixed_initial, mixed_reused, mixed_recooked, mixed_stable, mixed_worst);
        passed = false;
    }
    saved->num_points = 2;
    points[0] = {3000000, 3000000};
    points[1] = {5000000, 5000000};
    RenderElement probe = {};
    probe.vbo_stroke = 1;
    probe.padding_scale = 1024;
    probe.precision_tested_scale = 1024;
    probe.precision_uncut_max_distance = 5000000;
    bool offscreen_reused = !gpu_stroke_needs_cook(&probe, r, saved)
                            && probe.precision_tested_scale == view->scale
                            && probe.precision_tested_extent == r->precision_view_extent
                            && !gpu_stroke_needs_cook(&probe, r, saved);
    if ( !offscreen_reused ) {
        fprintf(stderr, "Unclipped offscreen segment was not cached after testing\n");
        passed = false;
    }
    view->scale = 4;
    view->angle = 0;
    view->flipped = 0;
    view->pan_center = {};
    gpu_update_canvas(r, milton.canvas, view);
    saved->brush.shape = BrushShape_RECTANGLE;
    f32 rect_angles[3] = {};
    const ToolCase rect_cases[] = {
        {"hard paint", 0, 1, 0.65f, 0.65f},
        {"soft paint", StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
        {"soft eraser", StrokeFlag_ERASER | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.9f, 0.2f},
        {"soft blur", StrokeFlag_BLUR | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
    };
    bool rect_worker_ok = gpu_start_canvas_worker(r, window);
    if ( rect_worker_ok ) { SDL_SetAtomicInt(&r->canvas_worker->disable_peripheral, 1); }
    for ( const ToolCase& tool : rect_cases ) {
        saved->flags = tool.flags;
        saved->brush.alpha = tool.alpha;
        saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
        for ( int axis = 0; axis < 3; ++axis ) {
            f32 angle = axis * 0.37f;
            saved->brush.shape_aspect = axis == 0 ? 0.05f : (axis == 1 ? 0.2f : 1.0f);
            saved->brush.shape_axis_x = cosf(angle);
            saved->brush.shape_axis_y = sinf(angle);
            rect_angles[0] = rect_angles[1] = angle;
            saved->angles = axis == 1 ? rect_angles : NULL;
            for ( int cap = 0; cap <= 4; cap += 4 ) {
                bool tile_ok = true;
                if ( axis == 1 && cap == 0 ) {
                    gpu_free_strokes(saved, 1, r);
                    points[0] = {4096, 4099}; points[1] = {8192, 8195};
                    set_pressures(tool, cap, false);
                    tile_ok = draw_tiles(actual);
                }
                gpu_free_strokes(saved, 1, r);
                points[0] = {-4096, -4093}; points[1] = {4096, 4099};
                if ( cap == 4 ) { points[1] = {28, 31}; }
                set_pressures(tool, cap, false);
                render(reference);
                int tile_changed = 10;
                if ( axis == 1 && cap == 0 ) {
                    tile_ok = draw_tiles(baseline) && tile_ok;
                    tile_changed = 0;
                    for ( size_t i = 0; i < sizeof(actual); ++i ) {
                        if ( abs((int)actual[i] - (int)baseline[i]) > 2 ) { ++tile_changed; }
                    }
                }
                gpu_free_strokes(saved, 1, r);
                points[0] = {-5000000000LL, -4999999997LL};
                points[1] = {5000000000LL, 5000000003LL};
                if ( cap == 4 ) { points[1] = {28, 31}; }
                set_pressures(tool, cap, true);
                render(actual);
                int rect_worst = 0;
                for ( size_t i = 0; i < sizeof(actual); ++i ) {
                    rect_worst = max(rect_worst, abs((int)actual[i] - (int)reference[i]));
                }
                if ( axis == 1 && cap == 0 ) {
                    tile_ok = draw_tiles(actual) && tile_ok;
                    for ( size_t i = 0; i < sizeof(actual); ++i ) {
                        rect_worst = max(rect_worst, abs((int)actual[i] - (int)baseline[i]));
                    }
                    if ( rect_worker_ok ) {
                        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                                    &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
                        gpu_render(r, 0, 0, size, size);
                        int generation = r->canvas_worker->requested_generation;
                        u32 started = SDL_GetTicks();
                        while ( SDL_GetAtomicInt(&r->canvas_worker->completed) != generation
                                && (u32)(SDL_GetTicks() - started) < 10000 ) {
                            SDL_PumpEvents();
                            SDL_Delay(1);
                        }
                        if ( SDL_GetAtomicInt(&r->canvas_worker->completed) != generation ) {
                            rect_worker_ok = false;
                        } else {
                            gpu_render(r, 0, 0, size, size);
                            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
                            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
                            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, actual);
                            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                                rect_worst = max(rect_worst, abs((int)actual[i] - (int)baseline[i]));
                            }
                        }
                    }
                }
                total_worst = max(total_worst, rect_worst);
                if ( !tile_ok || tile_changed < 10 || !rect_worker_ok || rect_worst > 2 ) {
                    fprintf(stderr, "Long rectangular %s axis %d cap %d: tile %d, changed %d, worker %d, %d LSB\n",
                            tool.name, axis, cap, tile_ok, tile_changed, rect_worker_ok, rect_worst);
                    passed = false;
                }
            }
        }
    }
    if ( r->canvas_worker ) { gpu_stop_canvas_worker(r); }

    saved->angles = NULL;
    saved->brush.shape_aspect = 0.05f;
    saved->brush.shape_axis_x = cosf(0.37f);
    saved->brush.shape_axis_y = sinf(0.37f);
    for ( int direction = 0; direction < 4; ++direction ) {
        v2l short_delta = direction == 0 ? v2l{4096, 0} :
                          direction == 1 ? v2l{0, 4096} :
                          direction == 2 ? v2l{4096, 1024} : v2l{4096, -2048};
        v2l long_delta = direction == 0 ? v2l{5000000000LL, 0} :
                         direction == 1 ? v2l{0, 5000000000LL} :
                         direction == 2 ? v2l{5000000000LL, 1250000000LL} :
                                          v2l{5000000000LL, -2500000000LL};
        gpu_free_strokes(saved, 1, r);
        points[0] = {-short_delta.x, 3 - short_delta.y};
        points[1] = {short_delta.x, 3 + short_delta.y};
        pressures[0] = pressures[1] = 0.5f;
        render(reference);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-long_delta.x, 3 - long_delta.y};
        points[1] = {long_delta.x, 3 + long_delta.y};
        pressures[0] = 0.2f; pressures[1] = 0.8f;
        render(actual);
        int direction_worst = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            direction_worst = max(direction_worst, abs((int)actual[i] - (int)reference[i]));
        }
        total_worst = max(total_worst, direction_worst);
        if ( direction_worst > 2 ) {
            fprintf(stderr, "Long rectangular direction %d: %d LSB\n", direction, direction_worst);
            passed = false;
        }
    }

    saved->num_points = 3;
    saved->angles = NULL;
    saved->brush.shape_aspect = 0.2f;
    saved->brush.shape_axis_x = cosf(0.37f);
    saved->brush.shape_axis_y = sinf(0.37f);
    for ( int orientation = 0; orientation < 2; ++orientation ) {
        view->angle = 0.31f;
        view->flipped = orientation != 0;
        view->pan_center = {64, -32};
        gpu_update_canvas(r, milton.canvas, view);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-4096, -4093}; points[1] = {0, 3}; points[2] = {4096, 4099};
        pressures[0] = pressures[1] = pressures[2] = 0.5f;
        render(reference);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-5000000000LL, -4999999997LL};
        points[2] = {5000000000LL, 5000000003LL};
        pressures[0] = 0.2f; pressures[2] = 0.9f;
        render(actual);
        int rect_worst = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            rect_worst = max(rect_worst, abs((int)actual[i] - (int)reference[i]));
        }
        total_worst = max(total_worst, rect_worst);
        if ( rect_worst > 2 ) {
            fprintf(stderr, "Multi-segment rectangular rotated/flip %d: %d LSB\n", orientation, rect_worst);
            passed = false;
        }
    }
    view->angle = 0;
    view->flipped = 0;
    view->pan_center = {};
    view->scale = 1024;
    gpu_update_canvas(r, milton.canvas, view);
    gpu_free_strokes(saved, 1, r);
    points[0] = {-5000000000LL, -4999999997LL};
    points[1] = {0, 3};
    points[2] = {3000000, 3000003};
    pressures[0] = pressures[1] = pressures[2] = 0.65f;
    render(actual);
    mixed_element = get_render_element(saved->render_handle);
    mixed_revision = mixed_element->revision;
    mixed_initial = gpu_clip_segment(r, saved, 0, &mixed_clip)
                    && !gpu_clip_segment(r, saved, 1, &mixed_clip)
                    && mixed_element->precision_clip_extent > 0;
    view->scale = 700;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    mixed_element = get_render_element(saved->render_handle);
    mixed_recooked = mixed_element->revision != mixed_revision
                     && gpu_clip_segment(r, saved, 1, &mixed_clip);
    gpu_free_strokes(saved, 1, r);
    render(reference);
    mixed_worst = 0;
    for ( size_t i = 0; i < sizeof(actual); ++i ) {
        mixed_worst = max(mixed_worst, abs((int)actual[i] - (int)reference[i]));
    }
    if ( !mixed_initial || !mixed_recooked || mixed_worst > 2 ) {
        fprintf(stderr, "Mixed rectangular segment cache failed: initial %d, recooked %d, %d LSB\n",
                mixed_initial, mixed_recooked, mixed_worst);
        passed = false;
    }
    saved->num_points = 2;
    saved->angles = rect_angles;
    view->scale = 4;
    gpu_update_canvas(r, milton.canvas, view);
    struct TiltCase { i64 a, b; f32 angle_a, angle_b, reference_angle; };
    const TiltCase tilt_cases[] = {
        {-5000000000LL, 5000000000LL, 0.0f, 0.1f, 0.05f},
        {-1000000000LL, 9000000000LL, 0.0f, 1.2f, 1.2f / 14.0f},
        {-3000000000LL, 7000000000LL, 0.0f, 1.2f, 5.0f * 1.2f / 14.0f},
        {-3000000000LL, 7000000000LL, 1.4f, -1.4f, 1.4f + (3.141592654f - 2.8f) / 4.0f},
    };
    bool tilt_worker_ok = gpu_start_canvas_worker(r, window);
    if ( tilt_worker_ok ) { SDL_SetAtomicInt(&r->canvas_worker->disable_peripheral, 1); }
    for ( const ToolCase& tool : rect_cases ) {
        saved->flags = tool.flags;
        saved->brush.alpha = tool.alpha;
        saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
        for ( size_t ti = 0; ti < array_count(tilt_cases); ++ti ) {
            const TiltCase& tilt = tilt_cases[ti];
            view->angle = ti == 1 || ti == 2 ? 0.31f : 0.0f;
            view->flipped = ti == 2;
            view->pan_center = ti == 1 || ti == 2 ? v2l{64, -32} : v2l{0, 0};
            gpu_update_canvas(r, milton.canvas, view);
            bool tile_ok = true;
            if ( ti == 1 ) {
                gpu_free_strokes(saved, 1, r);
                points[0] = {4096, 4099}; points[1] = {8192, 8195};
                pressures[0] = pressures[1] = 0.5f;
                rect_angles[0] = rect_angles[1] = tilt.reference_angle;
                tile_ok = draw_tiles(actual);
            }
            gpu_free_strokes(saved, 1, r);
            points[0] = {-4096, -4093}; points[1] = {4096, 4099};
            double span = (double)tilt.b - tilt.a;
            pressures[0] = (f32)(tool.pressure_a + (tool.pressure_b - tool.pressure_a) * (-4096.0 - tilt.a) / span);
            pressures[1] = (f32)(tool.pressure_a + (tool.pressure_b - tool.pressure_a) * (4096.0 - tilt.a) / span);
            rect_angles[0] = rect_angles[1] = tilt.reference_angle;
            render(reference);
            int tile_changed = 10;
            if ( ti == 1 ) {
                tile_ok = draw_tiles(baseline) && tile_ok;
                tile_changed = 0;
                for ( size_t i = 0; i < sizeof(actual); ++i ) {
                    if ( abs((int)actual[i] - (int)baseline[i]) > 2 ) { ++tile_changed; }
                }
            }
            gpu_free_strokes(saved, 1, r);
            points[0] = {tilt.a, tilt.a + 3}; points[1] = {tilt.b, tilt.b + 3};
            pressures[0] = tool.pressure_a; pressures[1] = tool.pressure_b;
            rect_angles[0] = tilt.angle_a; rect_angles[1] = tilt.angle_b;
            render(actual);
            int tilt_worst = 0;
            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                tilt_worst = max(tilt_worst, abs((int)actual[i] - (int)reference[i]));
            }
            if ( ti == 1 ) {
                tile_ok = draw_tiles(actual) && tile_ok;
                for ( size_t i = 0; i < sizeof(actual); ++i ) {
                    tilt_worst = max(tilt_worst, abs((int)actual[i] - (int)baseline[i]));
                }
                if ( tilt_worker_ok ) {
                    gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                                &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
                    gpu_render(r, 0, 0, size, size);
                    int generation = r->canvas_worker->requested_generation;
                    u32 started = SDL_GetTicks();
                    while ( SDL_GetAtomicInt(&r->canvas_worker->completed) != generation
                            && (u32)(SDL_GetTicks() - started) < 10000 ) {
                        SDL_PumpEvents();
                        SDL_Delay(1);
                    }
                    if ( SDL_GetAtomicInt(&r->canvas_worker->completed) != generation ) {
                        tilt_worker_ok = false;
                    } else {
                        gpu_render(r, 0, 0, size, size);
                        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
                        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
                        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, actual);
                        for ( size_t i = 0; i < sizeof(actual); ++i ) {
                            tilt_worst = max(tilt_worst, abs((int)actual[i] - (int)baseline[i]));
                        }
                    }
                }
            }
            total_worst = max(total_worst, tilt_worst);
            if ( !tile_ok || tile_changed < 10 || !tilt_worker_ok || tilt_worst > 2 ) {
                fprintf(stderr, "Long rectangular varying tilt %s (%.2f to %.2f): tile %d, changed %d, worker %d, %d LSB\n",
                        tool.name, tilt.angle_a, tilt.angle_b, tile_ok, tile_changed, tilt_worker_ok, tilt_worst);
                passed = false;
            }
        }
    }
    if ( r->canvas_worker ) { gpu_stop_canvas_worker(r); }
    view->angle = 0;
    view->flipped = 0;
    view->pan_center = {};
    gpu_update_canvas(r, milton.canvas, view);
    for ( const ToolCase& tool : rect_cases ) {
        saved->flags = tool.flags;
        saved->brush.alpha = tool.alpha;
        saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
        const i64 starts[] = {-60000, -8571, -42857, -30000};
        for ( size_t ti = 0; ti < array_count(tilt_cases); ++ti ) {
            const TiltCase& tilt = tilt_cases[ti];
            i64 a = starts[ti], b = a + 120000;
            points[0] = {a, a + 3}; points[1] = {b, b + 3};
            pressures[0] = tool.pressure_a; pressures[1] = tool.pressure_b;
            rect_angles[0] = tilt.angle_a; rect_angles[1] = tilt.angle_b;
            i64 extent = r->precision_view_extent;
            r->precision_view_extent = 0;
            gpu_free_strokes(saved, 1, r);
            render(reference);
            r->precision_view_extent = extent;
            gpu_free_strokes(saved, 1, r);
            render(actual);
            bool clipped_tilt = get_render_element(saved->render_handle)->precision_clip_extent != 0;
            int original_worst = 0;
            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                original_worst = max(original_worst, abs((int)actual[i] - (int)reference[i]));
            }
            total_worst = max(total_worst, original_worst);
            if ( !clipped_tilt || original_worst > 2 ) {
                fprintf(stderr, "Varying tilt %s differs from original shader: clipped %d, %d LSB\n",
                        tool.name, clipped_tilt, original_worst);
                passed = false;
            }
        }
    }
    gpu_free_strokes(saved, 1, r);
    points[0] = {-8571, -8568}; points[1] = {111429, 111432};
    pressures[0] = 0.2f; pressures[1] = 0.9f;
    rect_angles[0] = 0.0f; rect_angles[1] = 1.2f;
    render(actual);
    mixed_element = get_render_element(saved->render_handle);
    mixed_revision = mixed_element->revision;
    bool tilt_clipped = mixed_element->precision_clip_extent != 0;
    view->scale = 64;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    mixed_element = get_render_element(saved->render_handle);
    bool tilt_recooked = mixed_element->revision != mixed_revision
                         && mixed_element->precision_clip_extent == 0;
    gpu_free_strokes(saved, 1, r);
    render(reference);
    int tilt_zoom_worst = 0;
    for ( size_t i = 0; i < sizeof(actual); ++i ) {
        tilt_zoom_worst = max(tilt_zoom_worst, abs((int)actual[i] - (int)reference[i]));
    }
    if ( !tilt_clipped || !tilt_recooked || tilt_zoom_worst > 2 ) {
        fprintf(stderr, "Varying tilt zoom recook failed: clipped %d, recooked %d, %d LSB\n",
                tilt_clipped, tilt_recooked, tilt_zoom_worst);
        passed = false;
    }
    view->scale = 4;
    gpu_update_canvas(r, milton.canvas, view);
    points[0] = {-5000000000LL, -4999999997LL};
    points[1] = {5000000000LL, 5000000003LL};
    rect_angles[0] = 0.0f; rect_angles[1] = 0.3f;
    bool tilt_guards = !gpu_clip_segment(r, saved, 0, &mixed_clip);
    rect_angles[1] = 0.1f;
    points[0] = {-28, -25};
    tilt_guards &= !gpu_clip_segment(r, saved, 0, &mixed_clip);
    points[0] = {-5000000000LL, -4999999997LL};
    points[1] = {28, 31};
    tilt_guards &= !gpu_clip_segment(r, saved, 0, &mixed_clip);
    points[1] = {5000000000LL, 5000000003LL};
    rect_angles[1] = 0.196349541f;
    tilt_guards &= !gpu_clip_segment(r, saved, 0, &mixed_clip);
    if ( !tilt_guards ) {
        fprintf(stderr, "Varying-tilt clipping accepted a cap, band boundary or ambiguous subdivision\n");
        passed = false;
    }
    saved->angles = NULL;
    passed = passed && glGetError() == GL_NO_ERROR;
    fprintf(passed ? stdout : stderr, "Long segment eraser, soft paint and blur: %s (%d LSB)\n",
            passed ? "passed" : "FAILED", total_worst);
    gpu_free_strokes(r, milton.canvas);
    gpu_release_data(r);
    arena_free(&milton.root_arena);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

static bool
test_large_layer_blur()
{
    if ( !SDL_Init(SDL_INIT_VIDEO) ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int width = 48, height = 32;
    SDL_Window* window = SDL_CreateWindow("Large layer blur test", width, height,
                                           SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize large layer blur OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DestroyContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, width, height, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    RenderBackend* r = milton.renderer;
    CanvasView* view = milton.view;
    bool passed = gpu_init(r, view, &milton.gui->picker);
    if ( !passed ) {
        fprintf(stderr, "Cannot initialize large layer blur renderer\n");
        arena_free(&milton.root_arena);
        SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    gpu_resize(r, view);
    gpu_update_canvas(r, milton.canvas, view);
    u8 source[width * height * 4] = {};
    u8 legacy[width * height * 4] = {};
    u8 actual[width * height * 4] = {};
    for ( int y = 0; y < height; ++y ) {
        for ( int x = 0; x < width; ++x ) {
            size_t i = ((size_t)y * width + x) * 4;
            source[i] = (u8)((x * 53 + y * 17) % 256);
            source[i + 1] = (u8)((x * 7 + y * 89) % 256);
            source[i + 2] = (u8)((x * 31 + y * 37) % 256);
            source[i + 3] = (u8)((x * 11 + y * 23) % 256);
        }
    }
    GLuint input = gl::new_color_texture(width, height);
    GLuint output = gl::new_color_texture(width, height);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, input);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, source);
    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, output, 0);
    glViewport(0, 0, width, height);
    glScissor(0, 0, width, height);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    auto run = [&](i64 kernel, int direction, bool large, u8* pixels) {
        glBindTexture(GL_TEXTURE_2D, input);
        box_filter_pass(r, kernel, direction, large);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Large layer blur FAILED: %s\n", message); passed = false; }
    };
    int worst = 0;
    const i64 kernels[] = {99, 100, 149, 150, 999, 1000, 9999, 10000};
    for ( int direction = 0; direction < 2; ++direction ) {
        for ( i64 kernel : kernels ) {
            run(kernel, direction, false, legacy);
            run(kernel, direction, true, actual);
            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                worst = max(worst, abs((int)actual[i] - (int)legacy[i]));
            }
        }
    }
    check(worst <= 2, "large-kernel path must match legacy edge-clamped pixels");
    LayerEffect effect = {};
    effect.blur.kernel_size = 8;
    effect.blur.original_scale = 536870912;
    check(layer_blur_kernel_size(&effect, 536870912) == 8,
          "multiplication must not overflow before scaling");
    effect.blur.kernel_size = INT32_MAX;
    effect.blur.original_scale = INT32_MAX;
    i64 huge = layer_blur_kernel_size(&effect, 4);
    check(huge == 1152921503533105152LL, "large kernel size must remain 64-bit");
    bool huge_matches = true;
    for ( int direction = 0; direction < 2; ++direction ) {
        run(huge, direction, true, actual);
        for ( int y = 0; y < height; ++y ) {
            for ( int x = 0; x < width; ++x ) {
                for ( int c = 0; c < 4; ++c ) {
                    size_t pixel = ((size_t)y * width + x) * 4 + c;
                    size_t low = direction == 0 ? (size_t)x * 4 + c : (size_t)y * width * 4 + c;
                    size_t high = direction == 0 ? ((size_t)(height - 1) * width + x) * 4 + c
                                                 : ((size_t)y * width + width - 1) * 4 + c;
                    int expected = (int)floor(sqrt((source[low] * source[low] + source[high] * source[high]) * 0.5) + 0.5);
                    if ( abs((int)actual[pixel] - expected) > 1 ) { huge_matches = false; }
                }
            }
            check(huge_matches, "huge kernels must retain the correct clamped-edge weights");
        }
    }
    Layer* layer = milton.canvas->working_layer;
    effect = {};
    effect.type = LayerEffectType_BLUR;
    effect.enabled = true;
    effect.blur.kernel_size = 8;
    view->scale = MILTON_DEFAULT_SCALE;  // Leaves room for the 2^20 rescale below within the renderer's i32 scale.
    effect.blur.original_scale = (i32)view->scale;
    layer->effects = &effect;
    v2l line[] = {raster_to_canvas(view, {12, 16}), raster_to_canvas(view, {36, 16})};
    f32 pressure[] = {1, 1};
    Stroke stroke = {};
    stroke.points = line;
    stroke.pressures = pressure;
    stroke.num_points = 2;
    stroke.layer_id = layer->id;
    stroke.brush = default_brush();
    stroke.brush.radius = 4 * view->scale;
    stroke.brush.pressure_size = 0;
    stroke.brush.color = to_premultiplied(v3f{0.8f, 0.3f, 0.2f}, 1);
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    Stroke* saved = layer::layer_push_stroke(layer, stroke);
    auto render = [&](u8* pixels) {
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                    &milton.working_stroke, 0, 0, width, height);
        gpu_render_canvas(r, 0, 0, width, height, 0);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    gpu_update_canvas(r, milton.canvas, view);
    render(legacy);
    gpu_free_strokes(saved, 1, r);
    const i64 factor = 1048576;
    for ( int i = 0; i < 2; ++i ) { line[i].x *= factor; line[i].y *= factor; }
    saved->brush.radius *= factor;
    saved->bounding_rect = bounding_box_for_stroke(saved);
    view->pan_center.x *= factor;
    view->pan_center.y *= factor;
    view->scale *= factor;
    effect.blur.original_scale *= (i32)factor;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    int scale_worst = 0;
    for ( size_t i = 0; i < sizeof(actual); ++i ) {
        scale_worst = max(scale_worst, abs((int)actual[i] - (int)legacy[i]));
    }
    check(scale_worst <= 2, "rescaled layer effects must preserve rendered pixels");
    effect.blur.kernel_size = INT32_MAX;
    render(actual);
    bool huge_pipeline_clear = true;
    for ( size_t i = 3; i < sizeof(actual); i += 4 ) {
        if ( actual[i] != 0 ) { huge_pipeline_clear = false; break; }
    }
    check(huge_pipeline_clear, "large effect must run through the layer compositor with edge-clamped output");
    layer->effects = NULL;
    check(glGetError() == GL_NO_ERROR, "OpenGL must report no errors");
    fprintf(passed ? stdout : stderr, "Wide layer blur kernels and edge-clamped pixels: %s (legacy %d, rescaled %d LSB)\n",
            passed ? "passed" : "FAILED", worst, scale_worst);
    glDeleteTextures(1, &input);
    glDeleteTextures(1, &output);
    gpu_free_strokes(r, milton.canvas);
    gpu_release_data(r);
    arena_free(&milton.root_arena);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

