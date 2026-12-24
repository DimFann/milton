static bool
test_bristle()
{
    bool passed = true;
    auto check = [&](bool result, const char* message) {
        if ( !result ) { fprintf(stderr, "Bristle FAILED: %s\n", message); }
        passed &= result;
    };
    for ( GLuint id : {100000u, ~(GLuint)0} ) {
        DEBUG_gl_mark_buffer(id);
        DEBUG_gl_validate_buffer(id);
        DEBUG_gl_unmark_buffer(id);
    }
    SpeckleMap circles = {}, imported = {};
    check(speckle_map_load(TO_PATH_STR("patterns/four-circles.spkl"), &circles)
          && speckle_map_equal(circles, DEFAULT_BRISTLES), "SPKL 1 circles");
    check(speckle_map_load(TO_PATH_STR("patterns/bristle.spkl"), &imported)
          && imported.count == MAX_BRISTLES && imported.tips[0].minor > 0, "SPKL 2 64 ellipses");
    SpeckleMap invalid = circles;
    invalid.count = MAX_BRISTLES + 1;
    check(!speckle_map_valid(invalid), "65 tips rejected");
    invalid = circles;
    invalid.tips[0] = {0, 0, 100, 101, 45};
    check(!speckle_map_valid(invalid), "invalid ellipse rejected");
    invalid.tips[0] = {950, 0, 100, 50, 0};
    check(!speckle_map_valid(invalid), "tips must fit inside the master radius");

    {
        SpeckleMap map = {1, {{0, 0, 500, 250, 0}}};
        v2l points[] = {{-10000, 0}, {10000, 0}};
        f32 pressures[] = {1, 1};
        Stroke stroke = {};
        stroke.brush = default_brush();
        stroke.brush.radius = 10;
        stroke.bristles = &map;
        stroke.num_points = 2;
        stroke.points = points;
        stroke.pressures = pressures;
        RenderBackend backend = {};
        backend.scale = 100;
        backend.precision_view_extent = 100;
        RenderElement child = {};
        child.vbo_stroke = 1;
        child.padding_scale = 128;
        child.precision_tested_extent = 200;
        child.precision_tested_scale = 100;
        RenderElement root = {};
        root.bristle_elements = &child;
        root.bristle_count = 1;
        check(!gpu_stroke_needs_cook(&root, &backend, &stroke),
              "view-extent changes alone must not recook nearby bristles");
        child.padding_scale = 8192;
        check(gpu_stroke_needs_cook(&root, &backend, &stroke),
              "CPU bristles must shed oversized preview padding when zooming in");
        child.padding_scale = 128;
        child.precision_uncut_max_distance = 10000;
        check(gpu_stroke_needs_cook(&root, &backend, &stroke),
              "a newly required precision clip must recook bristles");
        child.precision_uncut_max_distance = 0;
        child.precision_clip_extent = 50;
        check(gpu_stroke_needs_cook(&root, &backend, &stroke),
              "expanding beyond a previously clipped extent must recook bristles");
    }

    BrushLibrary library;
    library.bristles = imported;
    library.presets.emplace_back();
    NamedBrushPreset& preset = library.presets.back();
    preset.kind = BrushEnum_PEN;
    preset.shape = BrushShape_BRISTLE;
    preset.bristles = circles;
    FILE* file = tmpfile();
    if ( !file ) { return false; }
    check(brush_library_write(file, library), "write bristle preset");
    rewind(file);
    BrushLibrary restored;
    check(brush_library_read(file, &restored) && restored.presets.size() == 1
          && speckle_map_equal(restored.bristles, imported)
          && speckle_map_equal(restored.presets[0].bristles, circles), "active map and preset independently persist");
    check(restored.presets.size() == 1 && !restored.bristle_overlap && !restored.presets[0].bristle_overlap, "older libraries default to isolated strokes");
    fclose(file);
    preset.bristle_overlap = true;
    file = tmpfile();
    if ( !file ) { return false; }
    check(brush_library_write(file, library), "write overlap preset");
    rewind(file);
    BrushLibrary overlap;
    check(brush_library_read(file, &overlap) && !overlap.bristle_overlap && overlap.presets.size() == 1
          && overlap.presets[0].bristle_overlap, "overlap preset and active setting are independent");
    fclose(file);
    library.bristles = circles;
    PATH_CHAR invalid_path[MAX_PATH] = TO_PATH_STR("invalid_bristle_test.spkl");
    platform_fname_at_config(invalid_path, MAX_PATH);
    file = platform_fopen(invalid_path, TO_PATH_STR("wb"));
    if ( file ) {
        fputs("SPKL 2\n", file);
        for ( i32 i = 0; i < 65; ++i ) { fputs("circle 0 0 100\n", file); }
        fclose(file);
        SpeckleMap unchanged = circles;
        check(!speckle_map_load(invalid_path, &unchanged) && speckle_map_equal(unchanged, circles),
              "SPKL import rejects 65 tips without changing the map");
    } else { check(false, "temporary import test file"); }
    platform_delete_file_at_config(TO_PATH_STR("invalid_bristle_test.spkl"), DeleteErrorTolerance_OK_NOT_EXIST);

    if ( !SDL_Init(SDL_INIT_VIDEO) ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const i32 size = 320;
    SDL_Window* window = SDL_CreateWindow("Master bristle test", size, size, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : nullptr;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize bristle test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DestroyContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton m = {};
    milton_init(&m, size, size, 1, nullptr, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&m);
    m.brush_library = &library;
    m.flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
    m.flags &= ~MiltonStateFlags_BRUSH_SMOOTHING;
    m.mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = false;
    m.settings->pressure_smoothing = 1;
    CanvasView* view = m.view;
    view->scale = 1024;
    RenderBackend* r = m.renderer;
    if ( !gpu_init(r, view, &m.gui->picker) ) { return false; }
    gpu_resize(r, view);
    gpu_update_canvas(r, m.canvas, view);
    glViewport(0, 0, size, size);
    PlatformState platform = {};
    platform.window = window;
    platform.width = platform.height = size;
    m.platform = &platform;
    Brush& brush = m.brushes[BrushEnum_PEN];
    brush.shape = BrushShape_BRISTLE;
    brush.shape_aspect = 1;
    brush.shape_angle = 0;
    brush.pressure_size = 0;
    m.brush_sizes[BrushEnum_PEN] = 60;
    milton_update_brushes(&m);
    Stroke* ws = &m.working_stroke;
    auto input_path = [&] {
        MiltonInput input = {};
        input.input_count = 2;
        input.points[0] = {80, 160};
        input.points[1] = {240, 160};
        input.pressures[0] = input.pressures[1] = 1;
        milton_stroke_input(&m, &input);
        ws->bounding_rect = bounding_box_for_stroke(ws);
    };
    auto draw = [&](std::vector<u8>* pixels = nullptr) {
        gpu_clip_strokes_and_update(&m.root_arena, r, view, view->scale, m.canvas->root_layer, ws, 0, 0, size, size);
        gpu_render_canvas(r, 0, 0, size, size, 0);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        if ( pixels ) {
            pixels->resize(size * size * 4);
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, pixels->data());
        }
    };
    auto alpha = [&](i32 x, i32 y) {
        u8 pixel[4] = {};
        glReadPixels(x, size - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        return pixel[3];
    };
    auto frame = [&](i32 flags) {
        MiltonInput input = {};
        input.mode_to_set = MiltonMode::MODE_COUNT;
        input.flags = flags | MiltonInputFlags_IMGUI_GRABBED_INPUT;
        milton_update_and_render(&m, &input);
    };
    {
        Stroke saved_working = *ws;
        v2l points[2] = {};
        f32 pressures[] = {1, 1};
        SpeckleMap map = {1, {{0, 0, 1000, 0, 0}}};
        *ws = {};
        ws->layer_id = m.canvas->working_layer->id;
        ws->points = points;
        ws->pressures = pressures;
        ws->num_points = 2;
        ws->bristles = &map;
        ws->brush = default_brush();
        ws->brush.color = {1, 0, 0, 1};
        ws->brush.alpha = 1;
        ws->brush.hardness = 10;
        ws->brush.pressure_size = 0;
        ws->brush.shape_axis_x = 1;
        ws->brush.shape_axis_y = 0;
        const int flags[] = {0, StrokeFlag_PRESSURE_TO_OPACITY, StrokeFlag_DISTANCE_TO_OPACITY,
                             StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY,
                             StrokeFlag_PRESERVE_OPACITY | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY};
        f32 angles[] = {0, 0};
        for ( int diagonal = 0; diagonal < 2; ++diagonal ) {
            for ( int ellipse = 0; ellipse < 2; ++ellipse ) {
                map.tips[0].minor = ellipse ? 250 : 0;
                map.tips[0].angle = ellipse && diagonal ? 45 : 0;
                ws->angles = ellipse && diagonal ? angles : nullptr;
                ws->brush.radius = ellipse ? view->scale / 2 : view->scale / 8;
                for ( int flag : flags ) {
                    ws->flags = flag;
                    for ( int phase = 0; phase < 4; ++phase ) {
                        points[0] = raster_to_canvas(view, {80, diagonal ? 80 : 160});
                        points[1] = raster_to_canvas(view, {240, diagonal ? 240 : 160});
                        points[0].y += phase * view->scale / 4;
                        points[1].y += phase * view->scale / 4;
                        ws->bounding_rect = bounding_box_for_stroke(ws);
                        draw();
                        int sum = alpha(160, 159) + alpha(160, 160) + alpha(160, 161);
                        if ( sum < (diagonal ? 55 : 45) || sum > (diagonal ? 125 : 82) ) {
                            fprintf(stderr, "Bristle antialias coverage: diagonal %d ellipse %d flags %d phase %d sum %d\n",
                                    diagonal, ellipse, flag, phase, sum);
                            check(false, "quarter-pixel tips must retain fractional coverage at every pixel phase");
                        }
                    }
                }
            }
        }
        gpu_free_strokes(ws, 1, r);
        *ws = saved_working;
    }
    {
        Stroke saved_working = *ws;
        v2l points[] = {raster_to_canvas(view, {80, 160}), raster_to_canvas(view, {240, 160})};
        f32 pressures[] = {1, 1};
        SpeckleMap map = {3, {{0, 0, 499, 0, 0}, {0, 0, 500, 250, 45}, {0, 0, 501, 0, 0}}};
        *ws = {};
        ws->layer_id = m.canvas->working_layer->id;
        ws->points = points;
        ws->pressures = pressures;
        ws->num_points = 2;
        ws->bristles = &map;
        ws->brush = default_brush();
        ws->brush.radius = view->scale;
        ws->brush.color = {1, 0, 0, 1};
        ws->brush.alpha = 1;
        ws->brush.shape_axis_x = 1;
        ws->brush.shape_axis_y = 0;
        ws->bounding_rect = bounding_box_for_stroke(ws);
        auto visible_tips = [&](i64 scale) {
            gpu_clip_strokes_and_update(&m.root_arena, r, view, scale, m.canvas->root_layer, ws,
                                        0, 0, size, size);
            int count = 0;
            for ( const RenderElement& element : r->clip_array ) {
                if ( element.flags & RenderElementFlags_BRISTLE ) { ++count; }
            }
            return count;
        };
        for ( i64 scale : {512, 1024, 2048, 4096, 1024} ) {
            check(visible_tips(scale) == map.count, "zooming keeps all working tips across the one-pixel boundary");
        }
        gpu_free_strokes(ws, 1, r);
        // Compare even and odd runs against resolving every tip back to the layer.
        ws->flags = StrokeFlag_PRESERVE_OPACITY;
        ws->brush.color = {0.5f, 0, 0, 0.5f};
        for ( int tips : {2, 3} ) {
            map.count = tips;
            ws->brush.radius = tips == 2 ? view->scale : view->scale * 8;
            ws->bounding_rect = bounding_box_for_stroke(ws);
            std::vector<u8> grouped, separate(size * size * 4);
            draw(&grouped);
            // Simulate geometry cached by a distant navigation preview.
            // Pixel comparisons alone cannot detect excessive overdraw.
            for ( RenderElement& element : r->clip_array ) {
                if ( element.tip.w ) { element.padding_scale = 64 * view->scale; }
            }
            r->replay_valid = false;
            gpu_render_canvas(r, 0, 0, size, size, 0);
            using ReadUniform = void (*)(GLuint, GLint, GLfloat*);
            auto read_uniform = (ReadUniform)SDL_GL_GetProcAddress("glGetUniformfv");
            GLuint program = r->batch_program ? r->batch_program : r->stroke_info_program;
            GLfloat padding = 0;
            if ( read_uniform ) { read_uniform(program, glGetUniformLocation(program, "u_tip_padding"), &padding); }
            check(padding == gpu_stroke_padding_scale(r->scale), "cached tips use current zoom padding");
            int continued = 0;
            for ( RenderElement& element : r->clip_array ) {
                if ( element.flags & RenderElementFlags_MORE_TIPS ) { ++continued; }
                element.flags &= ~RenderElementFlags_MORE_TIPS;
            }
            r->replay_valid = false;
            gpu_render_canvas(r, 0, 0, size, size, 0);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, separate.data());
            check(continued == tips - 1 && grouped == separate && alpha(160, 160) > 0,
                  "preserve opacity resolves each visible tip in order");

            // Hardware conversion to a normalized texture can round a half-step
            // differently from the shader. Compare against the original fill pass.
            r->separate_bristle_fill = true;
            r->replay_valid = false;
            draw(&separate);
            r->separate_bristle_fill = false;
            int worst_delta = 0;
            for ( size_t j = 0; j < separate.size(); ++j ) {
                worst_delta = max(worst_delta, abs((int)grouped[j] - separate[j]));
            }
            if ( tips == 3 ) {
                check(worst_delta <= 1, "resolved tips match the separate opacity fill within one level");
            } else {
                size_t center = 4 * ((size - 1 - 160) * size + 160) + 3;
                check(grouped[center] > separate[center] && grouped[center] <= 128,
                      "fine tips recover coverage without exceeding half-opacity paint");
            }
        }
        gpu_free_strokes(ws, 1, r);
        // Two full batches and a single trailing tip. The left cap extends
        // outside the view and the mask cuts through every tip.
        points[0] = raster_to_canvas(view, {-5, 160});
        points[1] = raster_to_canvas(view, {48, 160});
        v2l box[] = {raster_to_canvas(view, {20, 120}), raster_to_canvas(view, {70, 120}),
                     raster_to_canvas(view, {70, 200}), raster_to_canvas(view, {20, 200})};
        ws->mask = stroke_mask_create(box, 4);
        map.count = 33;
        for ( int i = 3; i < map.count; ++i ) { map.tips[i] = map.tips[i % 3]; }
        ws->bounding_rect = bounding_box_for_stroke(ws);
        std::vector<u8> batched, individual;
        int capacity = r->batch_capacity;
        r->batch_capacity = 16;
        draw(&batched);
        r->batch_capacity = capacity;
        GLuint program = r->batch_program;
        check(!program || r->opacity_stroke_runs == 3, "33 tips fit two batches and one single draw");
        check(alpha(10, 160) == 0 && alpha(30, 160) > 0, "batch composite respects the stroke mask");
        r->batch_program = 0;
        draw(&individual);
        r->batch_program = program;
        check(r->opacity_stroke_runs == 33 && batched == individual, "masked batches match single tip fallback");
        ws->flags = StrokeFlag_BRISTLE_ISOLATED;
        r->batch_capacity = 16;
        draw(&individual);
        r->batch_capacity = capacity;
        check(batched == individual, "isolated masked stroke matches preserve on an empty layer across three batches");
        ws->flags = StrokeFlag_PRESERVE_OPACITY;
        gpu_free_strokes(ws, 1, r);
        points[1] = raster_to_canvas(view, {30, 160});
        ws->brush.radius = view->scale;
        map.count = MAX_BRISTLES;
        for ( int i = 3; i < map.count; ++i ) { map.tips[i] = map.tips[i % 3]; }
        ws->bounding_rect = bounding_box_for_stroke(ws);
        draw(&batched);
        check(!program || r->opacity_stroke_runs == MAX_BRISTLES / capacity,
              "small projected strokes use the full supported batch size");
        r->batch_program = 0;
        draw(&individual);
        r->batch_program = program;
        check(batched == individual && alpha(26, 160) > 0, "wide batches retain masked subpixel coverage");
        gpu_free_strokes(ws, 1, r);
        stroke_mask_free(ws->mask);
        ws->mask = nullptr;
        points[0] = raster_to_canvas(view, {80, 160});
        points[1] = raster_to_canvas(view, {240, 160});
        // A dense bundle of quarter-pixel strands should approach the
        // pressure ceiling without accumulating opaque paint.
        SpeckleMap dense = {};
        dense.count = MAX_BRISTLES;
        for ( int i = 0; i < dense.count; ++i ) {
            dense.tips[i] = {0, (i % 8) * 250 - 875, 125, 0, 0};
        }
        ws->bristles = &dense;
        ws->flags = StrokeFlag_PRESERVE_OPACITY | StrokeFlag_PRESSURE_TO_OPACITY;
        ws->brush.pressure_opacity_min = 0;
        pressures[0] = pressures[1] = 0.5f;
        ws->bounding_rect = bounding_box_for_stroke(ws);
        draw();
        check(alpha(160, 160) >= 55 && alpha(160, 160) <= 65,
              "dense subpixel coverage respects both pressure and brush opacity");
        gpu_free_strokes(ws, 1, r);
        pressures[0] = pressures[1] = 1;
        ws->bristles = &map;
        ws->flags = 0;
        ws->brush.color = {1, 0, 0, 1};
        ws->brush.radius = view->scale;
        ws->bounding_rect = bounding_box_for_stroke(ws);
        map.count = 1;
        std::vector<u8> output((size_t)size * size * 4 * 4);
        check(gpu_render_to_buffer(&m, output.data(), 1, 0, 0, size, size, 0)
              && output[4 * (160 * size + 160) + 3] > 0,
              "export retains a tip smaller than one output pixel");
        check(gpu_render_to_buffer(&m, output.data(), 2, 0, 0, size, size, 0)
              && output[4 * (320 * size * 2 + 320) + 3] > 0,
              "higher-resolution export retains the same tip");
        gpu_free_strokes(ws, 1, r);
        *ws = saved_working;
    }
    {
        Stroke saved = *ws;
        v2l points[] = {raster_to_canvas(view, {48, 130}), raster_to_canvas(view, {160, 175}),
                        raster_to_canvas(view, {259, 151})};
        float pressures[] = {0.3f, 0.9f, 0.55f};
        float angles[] = {2.8f, -3.0f, -2.85f};
        SpeckleMap tips = {3, {{-400, 0, 160, 80, 35}, {200, 400, 120, 60, -45}, {340, -200, 100}}};
        *ws = {};
        ws->layer_id = m.canvas->working_layer->id;
        ws->points = points;
        ws->pressures = pressures;
        ws->bristles = &tips;
        ws->brush = default_brush();
        ws->brush.radius = 26 * view->scale;
        ws->brush.color = {0.6f, 0.3f, 0.1f, 0.7f};
        ws->brush.shape_axis_x = 0.8f;
        ws->brush.shape_axis_y = 0.6f;
        ws->brush.shape_aspect = 0.75f;
        ws->brush.pressure_size = 1;
        ws->brush.pressure_size_min = 0.2f;
        for ( int n : {1, 3} ) {
            ws->num_points = n;
            ws->angles = n == 3 ? angles : nullptr;
            ws->flags = n == 3 ? StrokeFlag_PRESERVE_OPACITY | StrokeFlag_PRESSURE_TO_OPACITY : 0;
            ws->bounding_rect = bounding_box_for_stroke(ws);
            std::vector<u8> gpu, cpu;
            draw(&gpu);
            RenderElement* root = get_render_element(ws->render_handle);
            RenderElement* children = root->bristle_elements;
            check(children[0].tip.w && children[2].vbo_stroke == children[0].vbo_stroke
                  && children[2].tip.w != children[0].tip.w, "tips share master geometry with distinct depths");
            i32 scale = r->scale;
            r->scale = 1;
            check(gpu_stroke_needs_cook(root, r, ws), "deep zoom invalidates compact geometry");
            r->scale = scale;
            r->cpu_bristles = true;
            draw(&cpu);
            r->cpu_bristles = false;
            int worst = 0, ink = 0;
            for ( size_t j = 0; j < gpu.size(); ++j ) {
                worst = max(worst, abs((int)gpu[j] - cpu[j]));
                ink += gpu[j] != 0;
            }
            fprintf(stdout, "Master geometry (%d points): worst difference %d LSB\n", n, worst);
            check(ink && !children[0].tip.w && worst <= 2, "vertex expansion matches CPU bristle strands");
        }
        gpu_free_strokes(ws, 1, r);
        *ws = saved;
    }
    {
        Stroke saved = *ws;
        Layer* layer = m.canvas->working_layer;
        v2l crossing[] = {raster_to_canvas(view, {80, 160}), raster_to_canvas(view, {240, 160}),
                          raster_to_canvas(view, {160, 80}), raster_to_canvas(view, {160, 240})};
        float pressure[] = {1, 1, 1, 1};
        SpeckleMap tips = {2, {{0, -500, 200}, {0, 500, 200}}};
        *ws = {};
        ws->points = crossing;
        ws->pressures = pressure;
        ws->layer_id = layer->id;
        ws->num_points = 4;
        ws->bristles = &tips;
        ws->brush = default_brush();
        ws->brush.radius = 12 * view->scale;
        ws->brush.shape_aspect = 1;
        ws->brush.shape_axis_x = 1;
        ws->brush.shape_axis_y = 0;
        ws->brush.alpha = 0.5f;
        ws->brush.color = {0.5f, 0, 0, 0.5f};
        ws->bounding_rect = bounding_box_for_stroke(ws);
        auto half = [&](int value) { return abs(value - 128) <= 2; };
        auto built_up = [&](int value) { return abs(value - 192) <= 2; };
        draw();
        check(half(alpha(110, 154)) && built_up(alpha(160, 154)), "overlap on retains tip buildup at a self-crossing");
        ws->flags = StrokeFlag_BRISTLE_ISOLATED;
        draw();
        check(half(alpha(110, 154)) && half(alpha(160, 154)), "self-crossing stays at brush opacity");
        Stroke earlier = *ws;
        earlier.render_handle = 0;
        earlier.num_points = 2;
        push(&layer->strokes, earlier);
        list_refresh_bounds(layer);
        draw();
        check(built_up(alpha(160, 154)), "separate isolated strokes still build up");
        ws->flags |= StrokeFlag_PRESERVE_OPACITY;
        draw();
        check(half(alpha(160, 154)), "preserve opacity takes precedence across strokes");
        gpu_free_strokes(get(&layer->strokes, 0), 1, r);
        pop(&layer->strokes);
        list_refresh_bounds(layer);
        gpu_free_strokes(ws, 1, r);
        *ws = saved;
    }
    input_path();
    check(ws->flags & StrokeFlag_BRISTLE_ISOLATED, "new bristle strokes default to isolated opacity");
    {
        SDL_AtomicInt generation = {};
        SDL_SetAtomicInt(&generation, 1);
        r->cancel_generation = &generation;
        r->request_generation = 1;
        static glBufferDataProc* original_buffer_data;
        static SDL_AtomicInt* cancel;
        static int uploads;
        original_buffer_data = glBufferData;
        cancel = &generation;
        uploads = 0;
        glBufferData = [](GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
            original_buffer_data(target, size, data, usage);
            if ( ++uploads == 4 ) { SDL_SetAtomicInt(cancel, 2); }
        };
        gpu_cook_stroke(&m.root_arena, r, ws, CookStroke_UPDATE_WORKING_STROKE);
        glBufferData = original_buffer_data;
        RenderElement* element = get_render_element(ws->render_handle);
        check(gpu_render_cancelled(r) && element && gpu_stroke_needs_cook(element, r, ws),
              "cancelled bristle cooking must discard incomplete geometry");
        r->request_generation = 2;
        std::vector<u8> before, after;
        draw(&before);
        static glDrawElementsProc* original_draw;
        static int draws;
        original_draw = glDrawElements;
        draws = 0;
        glDrawElements = [](GLenum mode, GLsizei count, GLenum type, const void* indices) {
            original_draw(mode, count, type, indices);
            if ( ++draws == 1 ) { SDL_SetAtomicInt(cancel, 3); }
        };
        // Force single draws so the hook can interrupt between tips.
        GLuint batch_program = r->batch_program;
        r->batch_program = 0;
        gpu_render_canvas(r, 0, 0, size, size, 0);
        r->batch_program = batch_program;
        glDrawElements = original_draw;
        check(gpu_render_cancelled(r) && draws == 1,
              "cancelled replay must stop before drawing every bristle tip");
        r->request_generation = 3;
        draw(&after);
        check(before == after, "rendering after cancellation must preserve bristle pixels");
        r->cancel_generation = NULL;
    }
    check(gpu_start_canvas_worker(r, window), "start canvas worker");
    if ( r->canvas_worker ) {
        SDL_SetAtomicInt(&r->canvas_worker->hold, 1);
        gpu_clip_strokes_and_update(&m.root_arena, r, view, view->scale, m.canvas->root_layer, ws,
                                    0, 0, size, size, ClipFlags_TILE_SCENE);
        canvas_worker_render(r);
        check(r->clip_array.count == 0 && !r->tiles->capture_ready,
              "a cold bristle view must not replay on the input thread while the worker is blocked");
        SDL_SetAtomicInt(&r->canvas_worker->hold, 0);
    }
    check(ws->bristles && ws->bristles != &library.bristles, "pen-down freezes the map");
    const SpeckleMap* frozen = ws->bristles;
    library.bristles = imported;
    check(speckle_map_equal(*frozen, circles), "imports do not alter an in-progress stroke");
    std::vector<u8> live, committed;
    draw(&live);
    check(alpha(160, 160) == 0 && alpha(160, 128) > 240 && alpha(160, 195) > 240,
          "live rendering preserves gaps and offset strands");
    auto* snapshot = canvas_snapshot_stroke(ws, 0, nullptr, true);
    check(snapshot->data.bristles != ws->bristles && speckle_map_equal(*snapshot->data.bristles, circles),
          "worker snapshot owns its immutable map");
    canvas_snapshot_stroke_release(snapshot);
    frame(MiltonInputFlags_END_STROKE);
    Layer* layer = m.canvas->working_layer;
    check(layer->strokes.count == 1 && m.canvas->history.count == 1, "one master stroke and history entry");
    draw(&committed);
    check(live == committed, "committing keeps exactly the same pixels");
    {
        Stroke* stroke = get(&layer->strokes, 0);
        RenderElement* element = get_render_element(stroke->render_handle);
        i64 threshold = 2 * element->bristle_elements[1].radius;
        auto committed_tips = [&](i64 scale) {
            gpu_clip_strokes_and_update(&m.root_arena, r, view, scale, m.canvas->root_layer, ws,
                                        0, 0, size, size);
            int count = 0;
            for ( const RenderElement& item : r->clip_array ) {
                if ( item.flags & RenderElementFlags_BRISTLE ) { ++count; }
            }
            return count;
        };
        check(committed_tips(threshold) == 4 && committed_tips(threshold + 1) == 4
              && committed_tips(threshold * 4) == 4, "committed bristles retain subpixel tips");
    }
    draw();
    check(r->replay_cache_hit, "committed strand geometry reuses the replay cache");
    frame(MiltonInputFlags_UNDO);
    check(layer->strokes.count == 0, "one undo removes the master");
    frame(MiltonInputFlags_REDO);
    check(layer->strokes.count == 1 && get(&layer->strokes, 0)->bristles == frozen, "one redo restores the master");

    Selection* selection = m.selection;
    selection->active = true;
    selection->layer_id = layer->id;
    selection->n = 1;
    selection->items = (SelItem*)calloc(1, sizeof(SelItem));
    if ( !selection->items ) { milton_die_gracefully("Cannot allocate bristle selection test."); }
    sel_snapshot(&m);
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {(f32)size, (f32)size};
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    ImGui::NewFrame();
    selection_draw_overlay(&m);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImU32 accent = IM_COL32(0, 190, 255, 255);
    i32 accent_vertices = 0;
    for ( const ImDrawVert& vertex : dl->VtxBuffer ) {
        if ( vertex.col == accent ) {
            ++accent_vertices;
            check(fabsf(vertex.pos.y - 160) < 3, "selection highlights only the master centerline");
        }
    }
    check(accent_vertices > 0, "master selection highlight is visible");
    ImGui::Render();
    ImGui::DestroyContext();
    selection->cx += 10 * view->scale;
    check(sel_apply(&m), "transform master path");
    sel_deselect(&m);
    check(layer->strokes.count == 1 && get(&layer->strokes, 0)->bristles == frozen, "transform does not expand strands");
    check(selection_undo_op(&m), "undo master transform");
    check(selection_redo_op(&m), "redo master transform");
    check(selection_undo_op(&m), "restore original placement");
    selection_reset(&m);
    m.settings->lasso_whole = false;
    for ( v2l point : {v2l{145, 50}, v2l{175, 50}, v2l{175, 250}, v2l{145, 250}} ) {
        push(&selection->lasso, raster_to_canvas(view, point));
    }
    sel_set_region_from_lasso(&m);
    sel_pick_from_region(&m);
    check(layer->strokes.count == 2 && selection->n == 1
          && get(&layer->strokes, 0)->bristles == frozen && get(&layer->strokes, 1)->bristles == frozen,
          "partial selection creates two clipped masters, not separate tips");
    draw(&live);
    check(live == committed, "partial selection masks preserve all strand pixels");
    sel_deselect(&m);
    check(selection_undo_op(&m) && layer->strokes.count == 1, "undo partial master selection");
    selection_reset(&m);
    // Selection tests manipulate their own undo stack, so discard that test history before saving.
    reset(&m.canvas->history);
    push(&m.canvas->history, HistoryElement{HistoryElement_STROKE_ADD, layer->id});

    library.bristles = {1, {{0, 0, 400, 100, 90}}};
    library.bristle_overlap = true;
    input_path();
    check(!(ws->flags & StrokeFlag_BRISTLE_ISOLATED), "overlap on selects the original tip renderer");
    library.bristle_overlap = false;
    draw();
    frame(MiltonInputFlags_END_STROKE);
    check(layer->strokes.count == 2, "ellipse layout is also one stroke");
    // A one-point master exercises the ellipse's rotated end cap without a swept segment.
    Stroke* ellipse = get(&layer->strokes, 1);
    ellipse->num_points = 1;
    ellipse->points[0] = raster_to_canvas(view, {270, 75});
    ellipse->bounding_rect = bounding_box_for_stroke(ellipse);
    gpu_free_strokes(ellipse, 1, r);
    list_refresh_bounds(layer);
    draw();
    check(alpha(270, 93) > 240 && alpha(288, 75) == 0, "vertical ellipse has the expected major/minor axes");

    library.bristles = imported;
    m.brush_sizes[BrushEnum_PEN] = 20;
    milton_update_brushes(&m);
    MiltonInput dense_input = {};
    dense_input.input_count = 2;
    dense_input.points[0] = {35, 275};
    dense_input.points[1] = {115, 275};
    dense_input.pressures[0] = dense_input.pressures[1] = 1;
    milton_stroke_input(&m, &dense_input);
    ws->bounding_rect = bounding_box_for_stroke(ws);
    draw(&live);
    frame(MiltonInputFlags_END_STROKE);
    draw(&committed);
    check(layer->strokes.count == 3 && live == committed, "64 ellipse tips commit as one master without changing pixels");
    gpu_clip_strokes_and_update(&m.root_arena, r, view, view->scale, layer, ws, 0, 0, size, size, ClipFlags_TILE_SCENE);
    r->tile_cache_unlimited = true;
    check(gpu_render_tile_cache(r, 0, 0, size, size), "tiled rendering of multiple embedded layouts");

    PATH_CHAR path[MAX_PATH] = TO_PATH_STR("master_bristle_test.mlt");
    platform_fname_at_config(path, MAX_PATH);
    m.persist->mlt_file_path = path;
    draw(&committed);
    check(milton_save(&m) > 0 && !(m.flags & MiltonStateFlags_LAST_SAVE_FAILED), "save embedded maps");
    library.bristles = imported;
    m.brush_library = nullptr;
    milton_load(&m, false, false);
    layer = m.canvas->working_layer;
    check(m.persist->mlt_binary_version == MLT_VERSION_SPECKLE_MAPS && layer->strokes.count == 3
          && m.canvas->speckle_maps.count == 3, "version 19 reload keeps master strokes and distinct maps");
    check((get(&layer->strokes, 0)->flags & StrokeFlag_BRISTLE_ISOLATED)
          && !(get(&layer->strokes, 1)->flags & StrokeFlag_BRISTLE_ISOLATED)
          && (get(&layer->strokes, 2)->flags & StrokeFlag_BRISTLE_ISOLATED), "reload preserves each overlap choice");
    check(get(&layer->strokes, 0)->bristles && speckle_map_equal(*get(&layer->strokes, 0)->bristles, circles)
          && get(&layer->strokes, 1)->bristles && get(&layer->strokes, 1)->bristles->tips[0].minor == 100,
          "reloaded maps do not depend on the user library or source SPKL file");
    gpu_update_canvas(r, m.canvas, view);
    draw(&live);
    check(live == committed, "embedded maps reproduce the saved pixels exactly");
    std::vector<u8> exported(size * size * 4);
    check(gpu_render_to_buffer(&m, exported.data(), 1, 0, 0, size, size, 0), "export embedded bristles");
    check(exported[4 * (93 * size + 270) + 3] > 240 && exported[4 * (75 * size + 288) + 3] == 0,
          "export retains ellipse geometry");
    gpu_update_hud_picker(r, &m.gui->picker);
    gpu_render_hud_picker(r);
    gpu_update_hud_picker(r, nullptr);
    check(glIsEnabled(GL_SCISSOR_TEST), "HUD picker restores canvas clipping");
    std::vector<u8> after_picker(exported.size());
    check(gpu_render_image_to_buffer(&m, after_picker.data(), rect_from_xywh(0, 0, size, size),
                                     {size, size}, 0, nullptr) && after_picker == exported,
          "image export after using the HUD picker preserves bristle pixels");
    optimize_request(&m);
    g_opt.scope = OptScope_LAYER;
    g_opt.min_pct = 5;
    g_opt.phase = 2;
    g_opt.stage = 0;
    i32 steps = 0;
    while ( g_opt.phase == 2 && steps++ < 10000 ) { opt_step(&m); }
    check(g_opt.phase == 3 && !g_opt.skipped_layers && layer->strokes.count == 3,
          "bristle layers can be optimized without trimming master paths");
    opt_free(&g_opt);
    draw(&live);
    check(live == committed, "optimization preserves embedded bristle pixels");

    // Truncated and duplicate references must fail, rather than producing round fallback strokes.
    file = tmpfile();
    if ( file ) {
        check(write_speckle_maps_footer(m.canvas, file), "write standalone map footer");
        rewind(file);
        u32 magic = 0;
        fread(&magic, sizeof(magic), 1, file);
        check(!read_speckle_maps_footer(m.canvas, file), "duplicate map references rejected");
        fclose(file);
    } else { check(false, "temporary footer test file"); }
    file = tmpfile();
    if ( file ) {
        const u32 count = 1;
        fwrite(&count, sizeof(count), 1, file);
        rewind(file);
        check(!read_speckle_maps_footer(m.canvas, file), "truncated embedded map rejected");
        fclose(file);
    } else { check(false, "temporary truncated-map test file"); }
    file = tmpfile();
    if ( file ) {
        check(write_speckle_maps_footer(m.canvas, file), "write footer for brush validation");
        rewind(file);
        u32 magic = 0;
        check(fread(&magic, sizeof(magic), 1, file) == 1, "read footer magic");
        Stroke* malformed = get(&layer->strokes, 0);
        const SpeckleMap* map = malformed->bristles;
        const f32 minimum = malformed->brush.pressure_size_min;
        malformed->bristles = nullptr;
        malformed->brush.pressure_size_min = NAN;
        check(!read_speckle_maps_footer(m.canvas, file), "non-finite bristle brush controls rejected");
        malformed->bristles = map;
        malformed->brush.pressure_size_min = minimum;
        fclose(file);
    } else { check(false, "temporary brush-validation test file"); }
    m.brush_library = &library;
    library.bristles = circles;
    view->flipped = true;
    m.brush_sizes[BrushEnum_PEN] = 60;
    milton_update_brushes(&m);
    gpu_update_canvas(r, m.canvas, view);
    input_path();
    check(ws->bristles && ws->bristles->tips[0].y == -circles.tips[0].y,
          "a flipped view freezes the reflected asymmetric layout");
    draw();
    check(alpha(160, 128) > 240 && alpha(160, 195) > 240, "flipped painting matches the screen-space tip layout");
    reset_working_stroke(&m);
    brush.pressure_size = 1;
    brush.pressure_size_min = 0.1f;
    brush.tilt_angle = 1;
    m.settings->tilt_smoothing_percent = 0;
    MiltonInput tilted = {};
    tilted.input_count = 2;
    tilted.points[0] = {35, 40};
    tilted.points[1] = {115, 40};
    tilted.pressures[0] = 0.2f;
    tilted.pressures[1] = 1;
    tilted.tilt_valid[0] = tilted.tilt_valid[1] = true;
    tilted.tilt_angles[0] = -60;
    tilted.tilt_angles[1] = 30;
    milton_stroke_input(&m, &tilted);
    ws->bounding_rect = bounding_box_for_stroke(ws);
    check(ws->angles && fabsf(ws->angles[1] - ws->angles[0]) > 1
          && ws->pressures[0] < ws->pressures[1], "the master retains per-sample pressure and tilt");
    draw();
    reset_working_stroke(&m);
    CanvasView group_view = *view;
    view->pan_center = {INT64_MAX - 100, 0};
    MiltonInput edge = {};
    edge.input_count = 1;
    edge.points[0] = VEC2L(view->zoom_center);
    edge.pressures[0] = 1;
    milton_stroke_input(&m, &edge);
    check(ws->num_points == 0 && (m.flags & MiltonStateFlags_STROKE_INPUT_ERROR),
          "a brush footprint beyond the coordinate limit cancels before rendering");
    check(glGetError() == GL_NO_ERROR, "OpenGL state");
    gpu_stop_canvas_worker(r);
    {
        *view = group_view;
        gpu_update_canvas(r, m.canvas, view);
        std::vector<u8> before, after;
        draw(&before);
        DArray<RenderElement> saved_clip = r->clip_array;
        r->clip_array = {};
        RenderElement begin = {}, resume = {};
        begin.flags = RenderElementFlags_GROUP_BEGIN;
        resume.flags = RenderElementFlags_GROUP_RESUME;
        push(&r->clip_array, begin);
        push(&r->clip_array, begin);
        for ( i64 i = 0; i < saved_clip.count; ++i ) { push(&r->clip_array, saved_clip[i]); }
        push(&r->clip_array, resume);
        push(&r->clip_array, resume);
        GLuint canvas_texture = r->canvas_texture, eraser_texture = r->eraser_texture;
        SDL_AtomicInt generation = {};
        SDL_SetAtomicInt(&generation, 1);
        r->cancel_generation = &generation;
        r->request_generation = 1;
        static glDrawElementsProc* original_draw;
        static SDL_AtomicInt* cancel;
        static int draws;
        original_draw = glDrawElements;
        cancel = &generation;
        draws = 0;
        glDrawElements = [](GLenum mode, GLsizei count, GLenum type, const void* indices) {
            original_draw(mode, count, type, indices);
            if ( ++draws == 1 ) { SDL_SetAtomicInt(cancel, 2); }
        };
        gpu_render_canvas(r, 0, 0, size, size, 0);
        glDrawElements = original_draw;
        release(&r->clip_array);
        r->clip_array = saved_clip;
        check(gpu_render_cancelled(r) && draws > 0 && draws <= 3,
              "cancelled grouped replay must stop without drawing subsequent strokes");
        check(r->canvas_texture == canvas_texture && r->eraser_texture == eraser_texture,
              "cancelled grouped replay must restore nested group textures");
        r->cancel_generation = NULL;
        draw(&after);
        check(before == after, "replay after grouped cancellation must preserve pixels");
    }
    gpu_free_strokes(r, m.canvas);
    gpu_free_strokes(ws, 1, r);
    canvas_worker_release_renderer(r);
    platform_delete_file_at_config(TO_PATH_STR("master_bristle_test.mlt"), DeleteErrorTolerance_OK_NOT_EXIST);
    release(&m.canvas->speckle_maps);
    arena_free(&m.canvas->arena);
    arena_free(&m.root_arena);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    printf("Master bristles: %s\n", passed ? "passed" : "FAILED");
    return passed;
}
