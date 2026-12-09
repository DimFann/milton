static bool
test_spectral_blur_gpu(Milton* milton)
{
    CanvasView* view = milton->view;
    RenderBackend* r = milton->renderer;
    Layer* layer = milton->canvas->working_layer;
    auto add = [&](i32 y, i32 radius, v3f color, u32 flags) {
        Stroke stroke = {};
        stroke.id = milton->canvas->stroke_id_count++;
        stroke.layer_id = layer->id;
        stroke.num_points = 2;
        stroke.points = arena_alloc_array(&milton->canvas->arena, 2, v2l);
        stroke.pressures = arena_alloc_array(&milton->canvas->arena, 2, f32);
        stroke.points[0] = raster_to_canvas(view, {90, y});
        stroke.points[1] = raster_to_canvas(view, {230, y});
        stroke.pressures[0] = stroke.pressures[1] = 1;
        stroke.brush = default_brush();
        stroke.brush.radius = radius * view->scale;
        stroke.brush.alpha = 1;
        stroke.brush.color = to_premultiplied(color, 1);
        stroke.brush.hardness = k_max_hardness;
        stroke.brush.pressure_size = 0;
        stroke.flags = flags;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        return layer::layer_push_stroke(layer, stroke);
    };
    auto draw = [&]() {
        gpu_clip_strokes_and_update(&milton->root_arena, r, view, view->scale, milton->canvas->root_layer,
                                    &milton->working_stroke, 0, 0, r->width, r->height);
        gpu_render_canvas(r, 0, 0, r->width, r->height, 0);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
    };
    auto sample = [&](i32 y, u8* color) {
        glReadPixels(160, r->height - y - 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, color);
    };

    add(160, 65, {0, 0, 1}, 0);
    add(195, 35, {1, 1, 0}, 0);
    Stroke* blur = add(160, 52, {}, StrokeFlag_BLUR);
    draw();
    i32 closest_y = 160;
    int best = INT32_MAX;
    for ( int y = 149; y <= 171; ++y ) {
        u8 rgb[4];
        sample(y, rgb);
        int separation = abs((int)rgb[1] - rgb[2]);
        if ( separation < best ) {
            closest_y = y;
            best = separation;
        }
    }
    u8 rgb[4], spectral[4], blue[4];
    sample(closest_y, rgb);
    gpu_free_strokes(blur, 1, r);
    blur->flags |= StrokeFlag_SPECTRAL_BLUR;
    draw();
    sample(closest_y, spectral);
    sample(124, blue);
    bool passed = best < 20 && spectral[1] > spectral[0] + 20 && spectral[1] > spectral[2] + 10
               && spectral[3] == rgb[3] && spectral[3] == 255
               && blue[0] <= 2 && blue[1] <= 2 && blue[2] >= 253 && blue[3] == 255;

    PATH_CHAR path[MAX_PATH] = TO_PATH_STR("spectral_blur_test.mlt");
    platform_fname_at_config(path, MAX_PATH);
    PATH_CHAR* previous_path = milton->persist->mlt_file_path;
    milton->persist->mlt_file_path = path;
    milton_save(milton);
    milton_load(milton);
    milton->persist->mlt_file_path = previous_path;
    platform_delete_file_at_config(TO_PATH_STR("spectral_blur_test.mlt"), DeleteErrorTolerance_OK_NOT_EXIST);
    layer = milton->canvas->working_layer;
    gpu_update_canvas(r, milton->canvas, view);
    draw();
    u8 loaded[4];
    sample(closest_y, loaded);
    passed = passed && layer->strokes.count == 3
             && (get(&layer->strokes, 2)->flags & StrokeFlag_SPECTRAL_BLUR)
             && memcmp(loaded, spectral, sizeof(loaded)) == 0;
    gpu_free_strokes(r, milton->canvas);
    reset(&layer->strokes);
    add(160, 16, {0, 0, 1}, 0);
    blur = add(160, 52, {}, StrokeFlag_BLUR);
    draw();
    u8 rgb_edge[4];
    sample(179, rgb_edge);
    gpu_free_strokes(blur, 1, r);
    blur->flags |= StrokeFlag_SPECTRAL_BLUR;
    draw();
    u8 edge[4];
    sample(179, edge);
    passed = passed && rgb_edge[3] > 0 && rgb_edge[3] < 255 && abs((i32)edge[3] - rgb_edge[3]) <= 2
             && edge[0] <= 2 && edge[1] <= 2 && abs((i32)edge[2] - edge[3]) <= 2;
    GLenum error = glGetError();
    passed = passed && error == GL_NO_ERROR;
    fprintf(passed ? stdout : stderr,
            "Blue + yellow: RGB (%d,%d,%d), spectral (%d,%d,%d,%d); flat blue, alpha and save/load: %s (GL 0x%x)\n",
            rgb[0], rgb[1], rgb[2], spectral[0], spectral[1], spectral[2], spectral[3], passed ? "passed" : "FAILED", error);
    gpu_free_strokes(r, milton->canvas);
    reset(&layer->strokes);
    r->replay_valid = false;
    return passed;
}

static bool
test_spectral_blur_performance(Milton* milton, int width, int height)
{
    RenderBackend* r = milton->renderer;
    Layer* layer = milton->canvas->working_layer;
    printf("Spectral blur benchmark at %dx%d, %s (%s)\n", width, height,
           glGetString(GL_RENDERER), glGetString(GL_VENDOR));
    auto compare = [&](const char* label, int expected_blurs) {
        gpu_clip_strokes_and_update(&milton->root_arena, r, milton->view, milton->view->scale,
                                    milton->canvas->root_layer, &milton->working_stroke, 0, 0, width, height);
        constexpr int runs = 9;
        double times[2][runs] = {};
        bool passed = true;
        for ( int i = -1; i < runs; ++i ) {
            for ( int j = 0; j < 2; ++j ) {
                int mode = (i + 1 + j) % 2; // Alternate which implementation runs first.
                for ( RenderElement& element : r->clip_array ) {
                    if ( element.flags & RenderElementFlags_BLUR ) {
                        element.flags &= ~RenderElementFlags_SPECTRAL_BLUR;
                        if ( mode ) { element.flags |= RenderElementFlags_SPECTRAL_BLUR; }
                    }
                }
                r->replay_valid = false;
                glFinish();
                u64 start = SDL_GetPerformanceCounter();
                gpu_render_canvas(r, 0, 0, width, height, 0);
                glFinish();
                u64 end = SDL_GetPerformanceCounter();
                if ( i >= 0 ) {
                    times[mode][i] = 1000.0 * (end - start) / SDL_GetPerformanceFrequency();
                }
                passed = passed && r->blur_filter_runs == expected_blurs;
            }
        }
        for ( auto& mode : times ) { std::sort(mode, mode + runs); }
        double rgb = times[0][runs / 2];
        double spectral = times[1][runs / 2];
        printf("%s median of %d: RGB %.2f ms, spectral %.2f ms, +%.2f ms (%.2fx)\n",
               label, runs, rgb, spectral, spectral - rgb, spectral / rgb);
        return passed;
    };

    bool passed = compare("12 long blur strokes", 12);
    for ( int i = 0; i < 11; ++i ) {
        Stroke removed = pop(&layer->strokes);
        gpu_free_strokes(&removed, 1, r);
    }
    Stroke* stroke = get(&layer->strokes, layer->strokes.count - 1);
    gpu_free_strokes(stroke, 1, r);
    stroke->points[1] = raster_to_canvas(milton->view, {530, 210});
    stroke->bounding_rect = bounding_box_for_stroke(stroke);
    return compare("1 short blur stroke", 1) && passed && glGetError() == GL_NO_ERROR;
}
