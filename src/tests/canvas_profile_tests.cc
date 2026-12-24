// Vector content and view that must survive a save/reload unchanged.
static u64
deep_zoom_canvas_hash(Milton* milton)
{
    u64 h = 1469598103934665603ull;
    auto mix = [&](const void* data, size_t size) {
        for ( size_t i = 0; i < size; ++i ) { h = (h ^ ((const u8*)data)[i]) * 1099511628211ull; }
    };
    CanvasView* view = milton->view;
    mix(&view->scale, sizeof(view->scale));
    mix(&view->pan_center, sizeof(view->pan_center));
    mix(&view->angle, sizeof(view->angle));
    mix(&view->flipped, sizeof(view->flipped));
    for ( Layer* layer = milton->canvas->root_layer; layer; layer = layer->next ) {
        mix(&layer->id, sizeof(layer->id));
        mix(&layer->strokes.count, sizeof(layer->strokes.count));
        StrokeIterator iterator = {};
        for ( Stroke* s = stroke_iter_init(&layer->strokes, &iterator); s; s = stroke_iter_next(&iterator) ) {
            mix(&s->brush.radius, sizeof(s->brush.radius));
            mix(&s->brush.color, sizeof(s->brush.color));
            mix(&s->brush.hardness, sizeof(s->brush.hardness));
            mix(&s->brush.shape, sizeof(s->brush.shape));
            mix(&s->flags, sizeof(s->flags));
            mix(&s->num_points, sizeof(s->num_points));
            mix(s->points, sizeof(v2l) * (size_t)s->num_points);
            mix(s->pressures, sizeof(f32) * (size_t)s->num_points);
            if ( s->angles ) { mix(s->angles, sizeof(f32) * (size_t)s->num_points); }
            mix(&s->layer_id, sizeof(s->layer_id));
            mix(&s->group_id, sizeof(s->group_id));
        }
    }
    return h;
}

// Zooms an upgraded canvas to the deep limit with real input, draws there, then saves and reloads it.
template <typename Clip, typename Read>
static bool
deep_zoom_drawing_round_trip(Milton* milton, SDL_Window* window, PATH_CHAR* filename, CanvasView legacy_view,
                             Clip clip, Read read, u8* actual, size_t pixel_bytes)
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Deep zoom FAILED: %s\n", message); passed = false; }
    };
    RenderBackend* r = milton->renderer;
    CanvasView* view = milton->view;
    i32 width = view->screen_size.w, height = view->screen_size.h;
    PlatformState platform = {};
    platform.window = window;
    platform.width = width;
    platform.height = height;
    PlatformState* saved_platform = milton->platform;
    milton->platform = &platform;
    milton->mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = false;
    if ( milton_brush_smoothing_enabled(milton) ) { milton_toggle_brush_smoothing(milton); }
    auto frame = [&](v2l point, int flags, bool sample, int scale = 0) {
        MiltonInput input = {};
        input.mode_to_set = MiltonMode::MODE_COUNT;
        input.flags = flags | MiltonInputFlags_IMGUI_GRABBED_INPUT;
        input.input_count = sample ? 1 : 0;
        input.scale = scale;
        input.points[0] = point;
        input.pressures[0] = NO_PRESSURE_INFO;
        if ( sample ) { platform.pointer = {(i32)point.x, (i32)point.y}; }
        milton_update_and_render(milton, &input);
    };
    auto render = [&](u8* pixels) {
        gpu_update_canvas(r, milton->canvas, view);
        clip(ClipFlags_JUST_CLIP);
        gpu_render_canvas(r, 0, 0, width, height, 1, false);
        read(pixels);
    };
    auto worst_difference = [&](u8* a, u8* b) {
        int worst = 0;
        for ( size_t i = 0; i < pixel_bytes; ++i ) { worst = max(worst, abs((int)a[i] - (int)b[i])); }
        return worst;
    };

    *view = legacy_view;
    view->scale *= LEGACY_RESOLUTION_FACTOR;
    view->pan_center.x *= LEGACY_RESOLUTION_FACTOR;
    view->pan_center.y *= LEGACY_RESOLUTION_FACTOR;
    gpu_update_canvas(r, milton->canvas, view);
    frame({}, 0, false);
    frame({}, 0, false);

    // The closest legacy zoom, expressed in deep canvas units.
    const i64 legacy_closest = (i64)MINIMUM_SCALE * LEGACY_RESOLUTION_FACTOR;
    v2l center = {width / 2, height / 2};
    platform.pointer = {(i32)center.x, (i32)center.y};
    int steps = 0;
    bool passed_legacy_limit = false;
    while ( view->scale > milton_min_scale(milton) && steps < 400 ) {
        frame(center, 0, false, 1);
        passed_legacy_limit |= view->scale < legacy_closest;
        ++steps;
    }
    frame(center, 0, false, 1);
    check(view->scale == MINIMUM_SCALE && passed_legacy_limit && milton_max_scale(milton) == (i64)VIEW_SCALE_LIMIT * 256,
          "wheel zoom must reach the deep limit, past the legacy closest zoom, and stop there");
    fprintf(stdout, "Deep zoom: %d wheel steps to scale %lld (%lldx closer than the legacy limit)\n",
            steps, (long long)view->scale, (long long)(legacy_closest / view->scale));
    frame({}, 0, false);

    u8* empty = (u8*)calloc(pixel_bytes, 1);
    u8* drawn = (u8*)calloc(pixel_bytes, 1);
    u8* tiled = (u8*)calloc(pixel_bytes, 1);
    if ( !empty || !drawn || !tiled ) { milton_die_gracefully("Cannot allocate deep zoom comparison."); }
    render(empty);

    const MiltonMode tools[] = {MiltonMode::PEN, MiltonMode::ERASER, MiltonMode::BLUR};
    Layer* layer = milton->canvas->working_layer;
    i64 initial = layer->strokes.count;
    for ( int t = 0; t < 3; ++t ) {
        milton->current_mode = tools[t];
        i64 before = layer->strokes.count;
        platform.is_pointer_down = true;
        for ( int i = 0; i < 6; ++i ) {
            frame({width / 3 + i * 9, height / 3 + t * 40 + i * 2}, 0, true);
        }
        platform.is_pointer_down = false;
        frame({width / 3 + 5 * 9, height / 3 + t * 40 + 10}, MiltonInputFlags_END_STROKE, false);
        frame({}, 0, false);
        check(layer->strokes.count == before + 1, "each tool must commit one stroke at the deep limit");
        if ( layer->strokes.count != before + 1 ) { continue; }
        Stroke* s = peek(&layer->strokes);
        check(s->brush.radius == (i64)milton->brush_sizes[milton_get_brush_enum(milton)] * MINIMUM_SCALE,
              "brush radius must follow the screen size at the deep scale");
        for ( i32 p = 0; p < s->num_points; ++p ) {
            v2l raster = canvas_to_raster(view, s->points[p]);
            v2l expected = {width / 3 + p * 9, height / 3 + t * 40 + p * 2};
            check(abs(raster.x - expected.x) <= 1 && abs(raster.y - expected.y) <= 1,
                  "deep stroke samples must land on their pixels");
        }
    }
    milton->current_mode = MiltonMode::PEN;
    check(layer->strokes.count == initial + 3, "pen, eraser and blur strokes drawn");

    Stroke* last = layer->strokes.count ? peek(&layer->strokes) : NULL;
    frame({}, MiltonInputFlags_UNDO, false);
    check(layer->strokes.count == initial + 2, "undo removes the deep blur stroke");
    frame({}, MiltonInputFlags_REDO, false);
    check(layer->strokes.count == initial + 3 && last && peek(&layer->strokes)->points[0] == last->points[0],
          "redo restores the deep blur stroke");

    render(drawn);
    size_t ink = 0;
    for ( size_t i = 0; i < pixel_bytes; ++i ) { ink += abs((int)drawn[i] - (int)empty[i]) > 8; }
    check(ink > 1000, "deep strokes must be visible");
    clip(ClipFlags_TILE_SCENE);
    if ( gpu_render_tile_cache(r, 0, 0, width, height) ) {
        read(tiled);
        int tile_worst = worst_difference(tiled, drawn);
        fprintf(stdout, "Deep zoom tiles vs direct: %d LSB/channel\n", tile_worst);
        check(tile_worst <= 2, "tiled deep rendering must match direct rendering");
    }
    gpu_clear_tile_cache(r);

    u64 hash = deep_zoom_canvas_hash(milton);
    i64 total_strokes = layer::count_strokes(milton->canvas->root_layer);
    PATH_CHAR roundtrip[MAX_PATH] = {};
    PATH_SNPRINTF(roundtrip, MAX_PATH, TO_PATH_STR("%s.deep-roundtrip.mlt"), filename);
    PATH_CHAR* original_path = milton->persist->mlt_file_path;
    milton->persist->mlt_file_path = roundtrip;
    milton->flags &= ~MiltonStateFlags_LAST_SAVE_FAILED;
    check(milton_save(milton) > 0 && !(milton->flags & MiltonStateFlags_LAST_SAVE_FAILED), "save deep canvas");
    u32 header[3] = {};
    FILE* saved = platform_fopen(roundtrip, TO_PATH_STR("rb"));
    check(saved && fread(header, sizeof(header), 1, saved) == 1 && header[0] == MILTON_MAGIC_NUMBER
          && header[1] == MLT_VERSION_WIDE_BRUSH && header[2] == MLT_RESOLUTION_DEEP,
          "saved file must be version 14 with deep resolution");
    if ( saved ) { fclose(saved); }

    milton->flags &= ~MiltonStateFlags_JUST_SAVED;
    milton_load(milton, false);
    check((milton->flags & MiltonStateFlags_JUST_SAVED) && milton->persist->coordinate_resolution == MLT_RESOLUTION_DEEP
          && view->scale == MINIMUM_SCALE && layer::count_strokes(milton->canvas->root_layer) == total_strokes,
          "reloaded deep canvas keeps its resolution, view and strokes");
    check(deep_zoom_canvas_hash(milton) == hash, "reloaded vector data must be identical");
    render(actual);
    int reload_worst = worst_difference(actual, drawn);
    fprintf(stdout, "Deep zoom save/reload: vector data %s, %d LSB/channel\n",
            deep_zoom_canvas_hash(milton) == hash ? "identical" : "DIFFERENT", reload_worst);
    check(reload_worst == 0, "reloaded deep pixels must match");

    persist_remove_file(roundtrip);
    milton->persist->mlt_file_path = original_path;
    milton->platform = saved_platform;
    free(empty);
    free(drawn);
    free(tiled);
    return passed;
}

// Read-only, hidden-window drawing benchmark for a supplied canvas.
static bool
test_profile_canvas(const char* path, bool merge = false, bool migrate = false, bool bristle_breakdown = false,
                    bool bristle_latency = false, const char* comparison_output = nullptr, double sample_error = 0,
                    bool bristle_zoom = false, const char* preview_output = nullptr)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    PATH_CHAR filename[MAX_PATH] = {};
#if defined(_WIN32)
    if ( !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, filename, MAX_PATH) ) {
        fprintf(stderr, "Cannot decode canvas path\n");
        return false;
    }
#else
    if ( strlen(path) >= sizeof(filename) ) { fprintf(stderr, "Canvas path is too long\n"); return false; }
    memcpy(filename, path, strlen(path) + 1);
#endif
    FILE* file = platform_fopen(filename, TO_PATH_STR("rb"));
    u32 header[2] = {};
    u32 resolution = MLT_RESOLUTION_LEGACY;
    CanvasView saved = {};
    bool valid = file && fread(header, sizeof(header), 1, file) == 1
                 && header[0] == MILTON_MAGIC_NUMBER && header[1] >= 9 && header[1] <= MLT_VERSION_SPECKLE_MAPS
                 && (header[1] < MLT_VERSION_WIDE_BRUSH
                     || (fread(&resolution, sizeof(resolution), 1, file) == 1
                         && (resolution == MLT_RESOLUTION_LEGACY || resolution == MLT_RESOLUTION_DEEP)))
                 && (!migrate || resolution == MLT_RESOLUTION_LEGACY)
                 && fread(&saved.size, sizeof(saved.size), 1, file) == 1
                 && saved.size >= offsetof(CanvasView, scale) && saved.size <= sizeof(saved)
                 && fread((u8*)&saved + offsetof(CanvasView, screen_size), saved.size - sizeof(u32), 1, file) == 1;
    if ( file ) { fclose(file); }
    if ( !valid || saved.screen_size.w <= 0 || saved.screen_size.h <= 0 ) {
        fprintf(stderr, "Profiling requires a readable current-version canvas with a valid saved viewport\n");
        return false;
    }
    if ( !SDL_Init(SDL_INIT_VIDEO) ) {
        fprintf(stderr, "Cannot initialize profiling video: %s\n", SDL_GetError());
        return false;
    }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    int width = saved.screen_size.w, height = saved.screen_size.h;
    SDL_Window* window = SDL_CreateWindow("Canvas profile", width, height,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize profiling OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DestroyContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton.root_arena = arena_init(8 * 1024 * 1024);
    milton_init(&milton, width, height, 1, filename, MiltonInit_FOR_TEST);
    const u64 load_started = SDL_GetPerformanceCounter();
    milton_load(&milton, false, false);
    fprintf(stdout, "Canvas load: %.2f ms\n", canvas_profile_elapsed(load_started));
    milton.flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
    RenderBackend* r = milton.renderer;
    CanvasView* view = milton.view;
    bool passed = (milton.flags & MiltonStateFlags_JUST_SAVED) != 0;
    if ( !passed ) { fprintf(stderr, "Canvas loading failed\n"); }
    const char* precision = getenv("MILTON_PROFILE_RGBA16");
    bool high_precision = precision && strcmp(precision, "1") == 0;
    if ( !gpu_init(r, view, &milton.gui->picker, high_precision) ) {
        fprintf(stderr, "Cannot initialize profiling renderer\n");
        arena_free(&milton.root_arena);
        SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    gpu_resize(r, view);
    gpu_update_background(r, view->background_color);
    gpu_update_canvas(r, milton.canvas, view);
    glViewport(0, 0, width, height);
    gpu_update_brush_outline(r, -100, -100, -1);
    r->tile_cache_unlimited = true;
    r->disable_display_transitions = true;
    i64 strokes = 0, points = 0, blur = 0, bitmaps = 0, bristles = 0, tips = 0, strand_points = 0;
    i64 masked = 0, preserve = 0;
    const Stroke* bitmap_sample = nullptr;
    const Stroke* bristle_sample = nullptr;
    for ( Layer* layer = milton.canvas->root_layer; layer; layer = layer->next ) {
        StrokeIterator iterator = {};
        for ( Stroke* s = stroke_iter_init(&layer->strokes, &iterator); s; s = stroke_iter_next(&iterator) ) {
            ++strokes; points += s->num_points;
            blur += (s->flags & StrokeFlag_BLUR) != 0;
            if ( s->brush.bitmap ) {
                ++bitmaps;
                if ( layer == milton.canvas->working_layer && !(s->flags & StrokeFlag_ERASER) ) { bitmap_sample = s; }
            }
            if ( s->bristles ) {
                ++bristles;
                masked += s->mask != nullptr;
                preserve += (s->flags & StrokeFlag_PRESERVE_OPACITY) != 0;
                tips += s->bristles->count;
                strand_points += (i64)s->num_points * s->bristles->count;
                if ( !bristle_sample || (layer == milton.canvas->working_layer
                     && s->num_points > bristle_sample->num_points) ) { bristle_sample = s; }
            }
        }
    }
    fprintf(stdout, "Canvas profile: %dx%d scale %lld angle %.3f; %lld strokes, %lld samples, %lld blur, %lld bitmap; GPU %s\n",
            width, height, (long long)view->scale, view->angle, (long long)strokes, (long long)points,
            (long long)blur, (long long)bitmaps, (const char*)glGetString(GL_RENDERER));
    fprintf(stdout, "Canvas format: %s; masked bristles %lld, preserve opacity %lld\n",
            r->color_format == GL_RGBA16 ? "RGBA16" : "RGBA8", (long long)masked, (long long)preserve);
    fprintf(stdout, "Bristles: %lld masters, %lld source tips, %lld expanded samples\n",
            (long long)bristles, (long long)tips, (long long)strand_points);
    if ( comparison_output || preview_output ) {
        passed &= preview_output ? profile_open_preview(&milton, window, preview_output)
                                 : profile_bristle_comparison(&milton, comparison_output, sample_error);
        gpu_free_strokes(r, milton.canvas);
        gpu_release_data(r);
        arena_free(&milton.root_arena);
        SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return passed;
    }
    if ( bristle_latency || bristle_zoom ) {
        passed &= bristle_zoom ? profile_bristle_zoom(&milton, window)
                               : profile_bristle_latency(&milton, window, bristle_sample);
        gpu_free_strokes(r, milton.canvas);
        gpu_release_data(r);
        arena_free(&milton.root_arena);
        SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return passed;
    }
    auto clip = [&](ClipFlags flags) {
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                    &milton.working_stroke, 0, 0, width, height, flags);
    };
    auto wait = [&](int generation) {
        u32 started = SDL_GetTicks();
        while ( SDL_GetAtomicInt(&r->canvas_worker->completed) != generation
                && SDL_GetAtomicInt(&r->canvas_worker->status) >= 0
                && (u32)(SDL_GetTicks() - started) < 60000 ) {
            SDL_PumpEvents();
            SDL_Delay(1);
        }
        bool done = SDL_GetAtomicInt(&r->canvas_worker->completed) == generation;
        if ( !done ) { fprintf(stderr, "Canvas profiling worker timed out or failed\n"); }
        return done;
    };
    const u32 flags[] = {0, StrokeFlag_ERASER, StrokeFlag_BLUR, 0, 0};
    const char* tools[] = {"pen", "eraser", "blur", "bitmap pen", "bristle pen"};
    const char* modes[] = {"direct", "tiles", "worker"};
    size_t pixel_bytes = (size_t)width * height * 4;
    u8* actual = (u8*)calloc(max(pixel_bytes, (size_t)512 * 512 * 4), 1);
    u8* reference = (u8*)calloc(pixel_bytes, 1);
    if ( !actual || !reference ) { milton_die_gracefully("Cannot allocate profiling pixels."); }
    auto read = [&](u8* pixels) {
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    r->replay_valid = false;
    u64 cold_started = SDL_GetPerformanceCounter();
    clip(ClipFlags_JUST_CLIP);
    const double cold_cook_ms = canvas_profile_elapsed(cold_started);
    gpu_render_canvas(r, 0, 0, width, height, 1, false);
    glFinish();
    double cold_replay_ms = canvas_profile_elapsed(cold_started);
    fprintf(stdout, "GPU-complete cold replay: %.2f ms; blur_filter_runs %d\n",
            cold_replay_ms, r->blur_filter_runs);
    fprintf(stdout, "Cold replay: clip/cook submission %.2f ms, render/drain %.2f ms, %lld render elements\n",
            cold_cook_ms, cold_replay_ms - cold_cook_ms, (long long)r->clip_array.count);
    if ( bristle_breakdown ) {
        fprintf(stdout, "Cold replay opacity passes: %d\n", r->opacity_stroke_runs);
        passed &= profile_bristle_costs(&milton);
    }
    if ( migrate && passed ) {
        CanvasView original_view = *view;
        CanvasView views[3] = {original_view, original_view, original_view};
        if ( original_view.scale <= 0
             || original_view.scale > INT32_MAX / (LEGACY_RESOLUTION_FACTOR * 16)
             || !legacy_resolution_fits(original_view.pan_center.x)
             || !legacy_resolution_fits(original_view.pan_center.y) ) {
            fprintf(stderr, "Canvas view is outside the migration comparison range\n");
            passed = false;
        } else {
            views[1].scale *= 2;
            views[1].angle += 0.27f;
            views[2].scale *= 16;
            views[2].flipped = !views[2].flipped;
        }
        u8* before[3] = {};
        for ( int i = 0; i < 3; ++i ) {
            before[i] = (u8*)calloc(pixel_bytes, 1);
            if ( !before[i] ) { milton_die_gracefully("Cannot allocate migration comparison."); }
            if ( passed ) {
                *view = views[i];
                gpu_update_canvas(r, milton.canvas, view);
                clip(ClipFlags_JUST_CLIP);
                gpu_render_canvas(r, 0, 0, width, height, 1, false);
                read(before[i]);
            }
        }
        if ( passed ) {
            milton.flags &= ~MiltonStateFlags_JUST_SAVED;
            milton_load(&milton, false);
            passed = (milton.flags & MiltonStateFlags_JUST_SAVED) != 0;
            if ( !passed ) { fprintf(stderr, "Cannot reload canvas for migration comparison\n"); }
        }
        if ( passed ) {
            passed = milton.persist->coordinate_resolution == MLT_RESOLUTION_DEEP
                     && milton.persist->mlt_binary_version == MLT_VERSION_WIDE_BRUSH
                     && view->scale == original_view.scale * LEGACY_RESOLUTION_FACTOR;
            if ( !passed ) { fprintf(stderr, "Loading did not upgrade the canvas to deep resolution\n"); }
        }
        for ( int i = 0; i < 3; ++i ) {
            if ( passed ) {
                *view = views[i];
                view->scale *= LEGACY_RESOLUTION_FACTOR;
                view->pan_center.x *= LEGACY_RESOLUTION_FACTOR;
                view->pan_center.y *= LEGACY_RESOLUTION_FACTOR;
                gpu_update_canvas(r, milton.canvas, view);
                clip(ClipFlags_JUST_CLIP);
                gpu_render_canvas(r, 0, 0, width, height, 1, false);
                read(actual);
                int worst = 0;
                size_t differences = 0;
                for ( size_t j = 0; j < pixel_bytes; ++j ) {
                    int delta = abs((int)actual[j] - (int)before[i][j]);
                    worst = max(worst, delta);
                    differences += delta > 2;
                }
                fprintf(stdout, "Migration view %d: %d LSB/channel, %zu channels over 2 LSB\n",
                        i, worst, differences);
                passed = worst <= 2;
            }
            free(before[i]);
        }
        if ( passed ) {
            PATH_CHAR backup[MAX_PATH] = {};
            size_t len = PATH_STRLEN(filename);
            PATH_STRNCPY(backup, filename, MAX_PATH - 1);
            if ( len > 4 && backup[len - 4] == '.' ) { backup[len - 4] = 0; }
            PATH_CHAR base[MAX_PATH] = {};
            PATH_STRNCPY(base, backup, MAX_PATH - 1);
            PATH_SNPRINTF(backup, MAX_PATH, TO_PATH_STR("%s.pre-deep-zoom.mlt"), base);
            passed = persist_files_equal(filename, backup);
            fprintf(stdout, "Deep zoom upgrade backup: %s\n", passed ? "identical to original" : "MISSING");
        }
        if ( passed ) {
            passed = deep_zoom_drawing_round_trip(&milton, window, filename, views[0], clip, read, actual, pixel_bytes);
        }
    }
    if ( merge ) {
        CanvasView original_view = *view;
        CanvasView views[3] = {original_view, original_view, original_view};
        views[1].scale = max((i64)1, original_view.scale / 2);
        views[1].angle += 0.27f;
        views[2].scale = original_view.scale * 2;
        views[2].flipped = !original_view.flipped;
        u8* before[3] = {};
        for ( int i = 0; i < 3; ++i ) {
            before[i] = (u8*)calloc(pixel_bytes, 1);
            if ( !before[i] ) { milton_die_gracefully("Cannot allocate merge comparison."); }
            *view = views[i];
            gpu_update_canvas(r, milton.canvas, view);
            clip(ClipFlags_JUST_CLIP);
            gpu_render_canvas(r, 0, 0, width, height, 1, false);
            read(before[i]);
        }
        milton_set_working_layer(&milton, layer::get_topmost(milton.canvas->root_layer));
        i32 layers_before = layer::number_of_layers(milton.canvas->root_layer);
        passed &= layer_merge_down(&milton) != 0;
        passed &= layer::number_of_layers(milton.canvas->root_layer) == layers_before - 1;
        for ( int i = 0; i < 3; ++i ) {
            *view = views[i];
            view->working_layer_id = milton.canvas->working_layer->id;
            gpu_update_canvas(r, milton.canvas, view);
            clip(ClipFlags_JUST_CLIP);
            gpu_render_canvas(r, 0, 0, width, height, 1, false);
            read(actual);
            int worst = 0;
            for ( size_t j = 0; j < pixel_bytes; ++j ) {
                worst = max(worst, abs((int)actual[j] - (int)before[i][j]));
            }
            fprintf(stdout, "Merge before/after view %d: %d LSB/channel\n", i, worst);
            passed &= worst <= 2;
            free(before[i]);
        }
        *view = original_view;
        view->working_layer_id = milton.canvas->working_layer->id;
        gpu_update_canvas(r, milton.canvas, view);
    }
    for ( int mode = 0; !migrate && !bristle_breakdown && passed && mode < 3; ++mode ) {
        gpu_clear_tile_cache(r);
        reset_working_stroke(&milton);
        if ( mode == 2 ) {
            clip(ClipFlags_TILE_SCENE);
            passed = gpu_start_canvas_worker(r, window);
            if ( !passed ) { fprintf(stderr, "Cannot start profiling worker\n"); break; }
        }
        for ( int tool = 0; passed && tool < array_count(flags); ++tool ) {
            const bool bitmap = tool == 3;
            const bool bristle = tool == 4;
            if ( bitmap && !bitmap_sample ) { continue; }
            if ( bristle && !bristle_sample ) { continue; }
            reset_working_stroke(&milton);
            double elapsed = 0, maximum = 0, submit = 0;
            CanvasWorkerProfile totals = {};
            for ( int frame = 0; passed && frame < 8; ++frame ) {
                Stroke* working = &milton.working_stroke;
                working->layer_id = milton.canvas->working_layer->id;
                working->brush = milton.brushes[BrushEnum_PEN];
                working->brush.radius = 14 * view->scale;
                if ( bitmap ) {
                    working->brush.bitmap = bitmap_sample->brush.bitmap;
                    working->brush.bitmap_spacing = bitmap_sample->brush.bitmap_spacing;
                    working->brush.bitmap_draw_scale = view->scale;
                    working->brush.radius = bitmap_sample->brush.radius;
                    working->brush.shape = BrushShape_ROUND;
                    working->brush.shape_axis_x = bitmap_sample->brush.shape_axis_x;
                    working->brush.shape_axis_y = bitmap_sample->brush.shape_axis_y;
                }
                if ( bristle ) {
                    working->brush = bristle_sample->brush;
                    working->bristles = bristle_sample->bristles;
                }
                working->flags = bristle ? bristle_sample->flags : flags[tool];
                working->num_points = 2 + frame;
                if ( bristle ) { working->num_points = min(bristle_sample->num_points, 2 + frame * 32); }
                for ( int i = 0; i < working->num_points; ++i ) {
                    working->points[i] = raster_to_canvas(view, v2l{width * 53 / 100 + i * 3, height * 40 / 100 + i * 2});
                    working->pressures[i] = 0.8f;
                    if ( bristle ) {
                        working->points[i] = bristle_sample->points[i];
                        working->pressures[i] = bristle_sample->pressures[i];
                        if ( bristle_sample->angles ) {
                            working->angles = milton.working_angles;
                            working->angles[i] = bristle_sample->angles[i];
                        }
                    }
                }
                working->bounding_rect = bounding_box_for_stroke(working);
                u64 started = SDL_GetPerformanceCounter();
                clip(mode == 0 ? ClipFlags_JUST_CLIP : ClipFlags_TILE_SCENE);
                if ( mode == 0 ) { gpu_render_canvas(r, 0, 0, width, height, 1, false); }
                if ( mode == 1 && !gpu_render_tile_cache(r, 0, 0, width, height) ) {
                    clip(ClipFlags_JUST_CLIP);
                    gpu_render_canvas(r, 0, 0, width, height, 1, false);
                }
                if ( mode == 2 ) { gpu_render(r, 0, 0, width, height); }
                double submitted = canvas_profile_elapsed(started);
                if ( mode == 2 ) {
                    passed = wait(r->canvas_worker->requested_generation);
                    SDL_LockMutex(r->canvas_worker->mutex);
                    CanvasWorkerProfile profile = r->canvas_worker->profile;
                    SDL_UnlockMutex(r->canvas_worker->mutex);
                    if ( frame >= 2 ) {
                        totals.install_ms += profile.install_ms;
                        totals.render_ms += profile.render_ms;
                        totals.publish_ms += profile.publish_ms;
                        totals.builds += profile.builds;
                        totals.composites += profile.composites;
                        totals.batches += profile.batches;
                        totals.replay_hits += profile.replay_hits;
                        totals.blur_runs += profile.blur_runs;
                    }
                    gpu_render(r, 0, 0, width, height);
                }
                glFinish();
                double ms = canvas_profile_elapsed(started);
                if ( frame >= 2 ) {
                    elapsed += ms;
                    submit += submitted;
                    maximum = max(maximum, ms);
                    if ( mode != 2 ) { totals.replay_hits += r->replay_cache_hit; }
                }
            }
            fprintf(stdout, "%s %s: update avg %.2f ms max %.2f; foreground %.2f; worker install %.2f render %.2f publish %.2f; builds %.1f composites %.1f batches %.1f replay hits %.1f blur passes %.1f\n",
                    modes[mode], tools[tool], elapsed / 6, maximum, submit / 6,
                    totals.install_ms / 6, totals.render_ms / 6, totals.publish_ms / 6,
                    totals.builds / 6.0, totals.composites / 6.0, totals.batches / 6.0,
                    totals.replay_hits / 6.0, totals.blur_runs / 6.0);
            if ( passed && mode == 2 ) {
                read(actual);
                CanvasWorker* worker = r->canvas_worker;
                CanvasTileCache* presentation = r->tiles;
                r->canvas_worker = NULL;
                r->tiles = NULL;
                r->replay_valid = false;
                if ( canvas_worker_has_bristles(milton.canvas->root_layer, &milton.working_stroke) ) {
                    clip(ClipFlags_JUST_CLIP);
                    gpu_render_canvas(r, 0, 0, width, height, 1, false);
                } else {
                    clip(ClipFlags_TILE_SCENE);
                    if ( !gpu_render_tile_cache(r, 0, 0, width, height) ) {
                        clip(ClipFlags_JUST_CLIP);
                        gpu_render_canvas(r, 0, 0, width, height, 1, false);
                    }
                }
                read(reference);
                gpu_clear_tile_cache(r);
                r->canvas_worker = worker;
                r->tiles = presentation;
                int worst = 0;
                size_t worst_at = 0, differences = 0;
                for ( size_t i = 0; i < pixel_bytes; ++i ) {
                    int difference = abs((int)actual[i] - (int)reference[i]);
                    if ( difference > worst ) { worst = difference; worst_at = i; }
                    differences += difference > 2;
                }
                fprintf(stdout, "worker %s vs synchronous pixels: %d LSB at %zu,%zu (%u/%u), %zu differing channels\n",
                        tools[tool], worst, worst_at / 4 % width, worst_at / 4 / width,
                        actual[worst_at], reference[worst_at], differences);
                passed = worst <= 2;
                if ( !passed ) { fprintf(stderr, "Profiled worker output differs from synchronous rendering\n"); }
            }
        }
        if ( passed && mode == 2 ) {
            reset_working_stroke(&milton);
            clip(ClipFlags_TILE_SCENE);
            gpu_render(r, 0, 0, width, height);
            passed = wait(r->canvas_worker->requested_generation);
            gpu_render(r, 0, 0, width, height);
            int idle_generation = r->canvas_worker->requested_generation;
            u32 idle_started = SDL_GetTicks();
            while ( SDL_GetAtomicInt(&r->canvas_worker->peripheral_completed) != idle_generation
                    && SDL_GetTicks() - idle_started < 10000 ) { SDL_Delay(1); }
            passed &= SDL_GetAtomicInt(&r->canvas_worker->peripheral_completed) == idle_generation;
            if ( !passed ) { fprintf(stderr, "Idle peripheral coverage did not complete\n"); }
            gpu_render(r, 0, 0, width, height);
            int peripheral_count = 0;
            size_t overview_ink = 0;
            for ( CanvasRasterPreview& frame : r->canvas_worker->history ) {
                peripheral_count += frame.peripheral != 0;
                if ( frame.peripheral != 2 ) { continue; }
                if ( !r->tiles->fbo ) { glGenFramebuffersEXT(1, &r->tiles->fbo); }
                glBindFramebufferEXT(GL_FRAMEBUFFER, r->tiles->fbo);
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, frame.texture, 0);
                glReadPixels(0, 0, 512, 512, GL_RGBA, GL_UNSIGNED_BYTE, actual);
                for ( size_t i = 0; i < (size_t)512 * 512 * 4; i += 4 ) {
                    overview_ink += abs((int)actual[i] - (int)(255 * view->background_color.r)) > 4
                                    || abs((int)actual[i + 1] - (int)(255 * view->background_color.g)) > 4
                                    || abs((int)actual[i + 2] - (int)(255 * view->background_color.b)) > 4;
                }
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
            }
            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            passed &= peripheral_count == 2;
            fprintf(stdout, "Idle peripheral coverage: %d cached levels, %zu whole-canvas ink pixels, %.0f ms including idle delay\n",
                    peripheral_count, overview_ink, (double)(SDL_GetTicks() - idle_started));
            CanvasView base_view = *view;
            SDL_SetAtomicInt(&r->canvas_worker->hold, 1);
            const char* controls[] = {"pan", "zoom", "rotate"};
            for ( int control = 0; passed && control < 3; ++control ) {
                for ( int raster = 0; raster < 3; ++raster ) {
                    SDL_SetAtomicInt(&r->canvas_worker->hold, raster == 2 ? 0 : 1);
                    double total = 0, maximum = 0;
                    for ( int frame = 0; frame < 32; ++frame ) {
                        *view = base_view;
                        if ( control == 0 ) { view->pan_center.x += frame * 4 * view->scale; }
                        if ( control == 1 ) { view->scale = max((i64)1, base_view.scale - frame); }
                        if ( control == 2 ) { view->angle += frame * 0.005f; }
                        u64 started = SDL_GetPerformanceCounter();
                        gpu_update_canvas(r, milton.canvas, view);
                        if ( raster ) {
                            r->flags = RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_CANVAS_TRANSFORMING;
                            clip(ClipFlags_TILE_SCENE);
                            gpu_render(r, 0, 0, width, height);
                        } else {
                            clip(ClipFlags_NAVIGATION_PREVIEW);
                            gpu_render_canvas(r, 0, 0, width, height, 1, true);
                        }
                        glFinish();
                        double elapsed = canvas_profile_elapsed(started);
                        if ( frame >= 2 ) { total += elapsed; maximum = max(maximum, elapsed); }
                        if ( raster == 2 ) { SDL_Delay(8); }
                    }
                    fprintf(stdout, "navigation %s %s: avg %.2f ms max %.2f (GPU-complete foreground)\n",
                            controls[control], raster == 2 ? "snapshot-live-coverage" : raster ? "snapshot-held-worker" : "raw",
                            total / 30, maximum);
                }
            }
        }
        gpu_stop_canvas_worker(r);
    }
    gpu_free_strokes(r, milton.canvas);
    gpu_release_data(r);
    free(reference);
    free(actual);
    arena_free(&milton.root_arena);
    if ( glGetError() != GL_NO_ERROR ) { fprintf(stderr, "Canvas profiling OpenGL error\n"); passed = false; }
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}
