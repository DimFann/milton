// Measure foreground stalls while the worker reuses geometry from a distant
// view. Finish each cursor frame so queued GPU work is included in the wait.
static bool
profile_bristle_zoom(Milton* m, SDL_Window* window)
{
    RenderBackend* r = m->renderer;
    CanvasView* view = m->view;
    if ( !gpu_start_canvas_worker(r, window) ) { return false; }
    CanvasWorker* worker = r->canvas_worker;
    auto scale = [&](int level) {
        return (i64)llround(milton_default_scale(m) * (pow((double)SCALE_FACTOR, level) - 1.0));
    };
    int x = 0;
    auto frame = [&]() {
        u64 start = SDL_GetPerformanceCounter();
        gpu_update_brush_outline(r, ++x % r->width, r->height / 2, 8);
        gpu_clip_strokes_and_update(&m->root_arena, r, view, view->scale, m->canvas->root_layer,
                                    &m->working_stroke, 0, 0, r->width, r->height, ClipFlags_TILE_SCENE);
        gpu_render(r, 0, 0, r->width, r->height);
        glFinish();
        return canvas_profile_elapsed(start);
    };
    auto replay = [&](int level, bool preview) {
        view->scale = scale(level);
        gpu_update_canvas(r, m->canvas, view);
        r->flags = preview ? RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_CANVAS_TRANSFORMING : 0;
        u64 start = SDL_GetPerformanceCounter();
        double worst = frame();
        double gap = worst;
        u64 last_frame = SDL_GetPerformanceCounter();
        int generation = worker->requested_generation;
        int frames = 1;
        while ( SDL_GetAtomicInt(&worker->completed) != generation ) {
            if ( SDL_GetAtomicInt(&worker->status) < 0 || canvas_profile_elapsed(start) > 15000 ) { return false; }
            SDL_Delay(4);
            double elapsed = frame();
            worst = max(worst, elapsed);
            double interval = canvas_profile_elapsed(last_frame);
            gap = max(gap, interval);
            last_frame = SDL_GetPerformanceCounter();
            ++frames;
        }
        double last = frame();
        double interval = canvas_profile_elapsed(last_frame);
        fprintf(stdout, "Zoom %d %s (scale %lld): %.2f ms total, %.2f ms worst foreground, "
                        "%.2f ms max interval, %d frames\n",
                level, preview ? "preview" : "settled", (long long)view->scale,
                canvas_profile_elapsed(start), max(last, worst), max(gap, interval), frames + 1);
        return glGetError() == GL_NO_ERROR;
    };
    bool ok = replay(5, false) && r->sampling_pixels;
    std::vector<u8> reference;
    if ( ok ) {
        reference.assign(r->sampling_pixels, r->sampling_pixels + canvas_raster_bytes(*view));
        ok = replay(16, true) && replay(16, false);
    }
    if ( ok ) {
        SDL_Delay(2500);
        frame();
        ok = replay(5, true) && replay(5, false) && r->sampling_pixels;
        if ( ok ) {
            size_t changed = 0;
            for ( size_t i = 0; i < reference.size(); i += 4 ) {
                changed += memcmp(reference.data() + i, r->sampling_pixels + i, 4) != 0;
            }
            fprintf(stdout, "Zoom 5 round trip: %zu changed pixels\n", changed);
        }
    }
    gpu_stop_canvas_worker(r);
    return ok;
}

static bool
profile_bristle_latency(Milton* milton, SDL_Window* window, const Stroke* sample)
{
    if ( !sample || sample->num_points < 2 ) {
        fprintf(stderr, "A bristle sample is required for latency profiling\n");
        return false;
    }
    BrushLibrary library = {};
    BrushLibrary* previous_library = milton->brush_library;
    milton->brush_library = &library;
    RenderBackend* r = milton->renderer;
    CanvasView* view = milton->view;
    PlatformState platform = {};
    platform.window = window;
    platform.width = view->screen_size.w;
    platform.height = view->screen_size.h;
    milton->platform = &platform;
    milton->mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = false;
    milton->current_mode = MiltonMode::PEN;
    if ( milton_brush_smoothing_enabled(milton) ) { milton_toggle_brush_smoothing(milton); }
    library.bristles = *sample->bristles;
    milton->brushes[BrushEnum_PEN] = sample->brush;
    milton->brushes[BrushEnum_PEN].bitmap = NULL;
    milton->brush_sizes[BrushEnum_PEN] = max(1, (int)round((double)sample->brush.radius / view->scale));
    milton_update_brushes(milton);
    if ( !gpu_start_canvas_worker(r, window) ) {
        fprintf(stderr, "Cannot start latency profiling worker\n");
        milton->brush_library = previous_library;
        milton->platform = NULL;
        return false;
    }
    CanvasWorker* worker = r->canvas_worker;
    SDL_SetAtomicInt(&worker->disable_peripheral, 1);
    auto update = [&](const v2l* points, int count, int flags) {
        MiltonInput input = {};
        input.mode_to_set = MiltonMode::MODE_COUNT;
        input.flags = flags | MiltonInputFlags_IMGUI_GRABBED_INPUT;
        input.input_count = count;
        for ( int i = 0; i < count; ++i ) {
            input.points[i] = points[i];
            input.pressures[i] = 0.8f;
        }
        if ( count ) { platform.pointer = {(i32)points[count - 1].x, (i32)points[count - 1].y}; }
        u64 start = SDL_GetPerformanceCounter();
        milton_update_and_render(milton, &input);
        double foreground = canvas_profile_elapsed(start);
        glFinish();
        return foreground;
    };
    auto wait = [&](int generation) {
        u32 start = SDL_GetTicks();
        while ( SDL_GetAtomicInt(&worker->completed) != generation && SDL_GetAtomicInt(&worker->status) > 0
                && (u32)(SDL_GetTicks() - start) < 15000 ) { SDL_Delay(1); }
        return SDL_GetAtomicInt(&worker->completed) == generation;
    };
    if ( const char* history = getenv("MILTON_PROFILE_UNDO") ) {
        milton->flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
        auto settle = [&]() {
            u32 start = SDL_GetTicks();
            do {
                update(nullptr, 0, 0);
                if ( worker->requested && worker->front && r->tiles->display_ready
                     && worker->front_generation == worker->requested_generation ) { return true; }
                SDL_Delay(1);
            } while ( SDL_GetTicks() - start < 10000 );
            return false;
        };
        const int n = 8;
        size_t bytes = canvas_raster_bytes(*view);
        std::vector<std::vector<u8>> refs;
        auto change = [&](int flags, const char* label, int i) {
            u64 start = SDL_GetPerformanceCounter();
            double ui = update(nullptr, 0, flags);
            if ( !settle() ) { return false; }
            double elapsed = canvas_profile_elapsed(start);
            CanvasWorkerProfile profile = worker->profile;
            bool same = flags != MiltonInputFlags_UNDO || !memcmp(refs[i].data(), r->sampling_pixels, bytes);
            fprintf(stdout, "%s %d ui %.2f total %.2f render %.2f pub %.2f hits %d local %d same %d\n",
                    label, i, ui, elapsed, profile.render_ms, profile.publish_ms, profile.replay_hits,
                    (int)worker->requested_local_history, same);
            return same;
        };
        bool ok = settle();
        for ( int i = 0; ok && i < n; ++i ) {
            refs.emplace_back(r->sampling_pixels, r->sampling_pixels + bytes);
            int x = 180 + (i % 4) * 500, y = 190 + (i / 4) * 500;
            if ( !strcmp(history, "mixed") ) {
                milton->brushes[BrushEnum_PEN].shape = i % 2 ? BrushShape_ROUND : BrushShape_BRISTLE;
                x = r->width / 2 + 12 * i;
                y = r->height / 2 + 5 * i;
                if ( !i ) { x = 4; y = 6; }
                if ( i == n - 1 ) { x = r->width - 100; y = r->height - 50; }
            }
            v2l pts[] = {{x,y}, {x+40,y+70}, {x+110,y+90}, {x+220,y+20}};
            platform.is_pointer_down = true;
            update(pts, 4, 0);
            ok = settle() && milton->working_stroke.num_points;
            platform.is_pointer_down = false;
            ok = ok && change(MiltonInputFlags_END_STROKE, "commit", i);
        }
        for ( int i = n-1; ok && i >= 0; --i ) { ok = change(MiltonInputFlags_UNDO, "undo", i); }
        for ( int i = 0; ok && i < n; ++i ) { ok = change(MiltonInputFlags_REDO, "redo", i); }
        if ( ok ) {
            SDL_SetAtomicInt(&worker->hold, 1);
            for ( int i = 1; i < n; ++i ) { update(nullptr, 0, MiltonInputFlags_UNDO); }
            SDL_SetAtomicInt(&worker->hold, 0);
            ok = change(MiltonInputFlags_UNDO, "burst", 0);
        }
        gpu_stop_canvas_worker(r);
        milton->platform = nullptr;
        milton->brush_library = previous_library;
        return ok;
    }
    auto wait_for_idle_preview = [&]() {
        u32 start = SDL_GetTicks();
        while ( SDL_GetAtomicInt(&worker->rendering) && (u32)(SDL_GetTicks() - start) < 5000 ) { SDL_Delay(1); }
        while ( !SDL_GetAtomicInt(&worker->rendering) && (u32)(SDL_GetTicks() - start) < 5000 ) { SDL_Delay(1); }
        return SDL_GetAtomicInt(&worker->rendering) != 0;
    };
    u64 cold_started = SDL_GetPerformanceCounter();
    double cold_foreground = update(NULL, 0, 0);
    int cold_generation = worker->requested_generation;
    u32 entered_at = SDL_GetTicks();
    while ( SDL_GetAtomicInt(&worker->entered) != cold_generation && SDL_GetAtomicInt(&worker->status) > 0
            && (u32)(SDL_GetTicks() - entered_at) < 5000 ) { SDL_Delay(1); }
    fprintf(stdout, "Cold initial frame: foreground %.2f ms, GPU complete %.2f ms, worker active %d\n",
            cold_foreground, canvas_profile_elapsed(cold_started), SDL_GetAtomicInt(&worker->rendering));
    platform.is_pointer_down = true;
    v2l cold_point = canvas_to_raster(view, sample->points[0]);
    u64 cold_input_started = SDL_GetPerformanceCounter();
    double cold_input = update(&cold_point, 1, 0);
    fprintf(stdout, "Cold replay stroke start: foreground %.2f ms, GPU complete %.2f ms, accepted %d\n",
            cold_input, canvas_profile_elapsed(cold_input_started), milton->working_stroke.num_points > 0);
    bool passed = milton->working_stroke.num_points > 0;
    double worst_foreground = 0, worst_complete = 0, first_preview = -1;
    i64 worst_elements = 0, worst_pending = 0;
    for ( int i = 1; i <= 30; ++i ) {
        SDL_Delay(8);
        v2l point = canvas_to_raster(view, sample->points[min(i, sample->num_points - 1)]);
        u64 started = SDL_GetPerformanceCounter();
        double foreground = update(&point, 1, 0);
        if ( first_preview < 0 && (worker->preview || worker->front) ) {
            first_preview = canvas_profile_elapsed(cold_started);
        }
        if ( foreground > worst_foreground ) {
            worst_foreground = foreground;
            worst_elements = r->clip_array.count;
            worst_pending = r->cook_pending;
        }
        worst_complete = max(worst_complete, canvas_profile_elapsed(started));
    }
    fprintf(stdout, "Cold replay drawing: worst foreground %.2f ms, GPU complete %.2f ms, %d samples retained; "
                    "%lld foreground elements, %lld pending cooks\n",
            worst_foreground, worst_complete, milton->working_stroke.num_points,
            (long long)worst_elements, (long long)worst_pending);
    platform.is_pointer_down = false;
    update(NULL, 0, MiltonInputFlags_END_STROKE);
    passed &= wait(worker->requested_generation);
    fprintf(stdout, "Cold replay: first visible worker frame %.2f ms, latest stroke complete %.2f ms\n",
            first_preview, canvas_profile_elapsed(cold_started));
    if ( !passed ) { fprintf(stderr, "Initial latency replay did not complete\n"); }
    fprintf(stdout, "Latency brush: %d tips, %.1f px radius, source %d samples\n",
            sample->bristles->count, (double)sample->brush.radius / view->scale, sample->num_points);
    for ( int mode = 0; mode < 3 && passed; ++mode ) {
        if ( mode && !wait_for_idle_preview() ) {
            fprintf(stderr, "Idle preview did not start\n");
            passed = false;
            break;
        }
        const char* label = mode == 0 ? "warm" : mode == 1 ? "idle preview" : "queued during idle preview";
        platform.is_pointer_down = true;
        for ( int i = 0; i < 10 && passed; ++i ) {
            v2l points[16] = {};
            int count = i == 0 ? 1 : 16;
            for ( int j = 0; j < count; ++j ) {
                int index = i == 0 ? 0 : min(1 + (i - 1) * 16 + j, sample->num_points - 1);
                points[j] = canvas_to_raster(view, sample->points[index]);
            }
            u64 start = SDL_GetPerformanceCounter();
            double foreground = update(points, count, 0);
            bool queued = mode == 2;
            bool done = queued ? false : wait(worker->requested_generation);
            if ( i == 0 ) {
                fprintf(stdout, "%s start: foreground %.2f ms, worker %s%.2f ms\n",
                        label, foreground, queued ? "not awaited; elapsed " : "complete ",
                        canvas_profile_elapsed(start));
            }
            passed &= (done || queued) && milton->working_stroke.num_points > 0
                      && milton->working_stroke.bristles;
            if ( queued && i < 9 ) { SDL_Delay(4); }
        }
        if ( !passed ) { break; }
        platform.is_pointer_down = false;
        SDL_SetAtomicInt(&worker->disable_peripheral, 0);
        i64 before = milton->canvas->working_layer->strokes.count;
        u64 start = SDL_GetPerformanceCounter();
        double foreground = update(NULL, 0, MiltonInputFlags_END_STROKE);
        bool done = wait(worker->requested_generation);
        fprintf(stdout, "%s end: foreground %.2f ms, worker %s %.2f ms\n",
                label, foreground, done ? "complete" : "timed out after", canvas_profile_elapsed(start));
        passed &= done && milton->working_stroke.num_points == 0
                  && milton->canvas->working_layer->strokes.count == before + 1;
    }
    gpu_stop_canvas_worker(r);
    milton->platform = NULL;
    milton->brush_library = previous_library;
    return passed;
}

// Benchmark only. A small positional error can still cause a large opacity
// change because the shader accumulates coverage separately for each segment.
struct BristleSampleTrial
{
    Stroke* stroke;
    Stroke original;
    std::vector<v2l> points;
    std::vector<f32> pressures, angles;

    void simplify(double tolerance)
    {
        const Stroke& s = original;
        auto fits = [&](int a, int b) {
            double dx = canvas_coordinate_difference(s.points[b].x, s.points[a].x);
            double dy = canvas_coordinate_difference(s.points[b].y, s.points[a].y);
            double length2 = dx*dx + dy*dy;
            if ( !length2 ) { return false; }
            double previous = 0;
            for ( int i = a + 1; i < b; ++i ) {
                double x = canvas_coordinate_difference(s.points[i].x, s.points[a].x);
                double y = canvas_coordinate_difference(s.points[i].y, s.points[a].y);
                double t = (dx*x + dy*y) / length2;
                if ( t < previous || t > 1 ) { return false; }
                previous = t;
                x -= t * dx;
                y -= t * dy;
                double dp = fabs(s.pressures[i] - s.pressures[a] - t*(s.pressures[b] - s.pressures[a]));
                double da = s.angles ? fabs(s.angles[i] - s.angles[a] - t*(s.angles[b] - s.angles[a])) : 0;
                if ( dp > 0.005 || sqrt(x*x + y*y) + (dp + da)*s.brush.radius > tolerance ) { return false; }
            }
            return true;
        };
        for ( int a = 0; a < s.num_points; ) {
            points.push_back(s.points[a]);
            pressures.push_back(s.pressures[a]);
            if ( s.angles ) { angles.push_back(s.angles[a]); }
            int b = a + 1;
            while ( b + 1 < s.num_points && b - a < 16 && fits(a, b + 1) ) { ++b; }
            a = b;
        }
        stroke->points = points.data();
        stroke->pressures = pressures.data();
        if ( s.angles ) { stroke->angles = angles.data(); }
        stroke->num_points = (i32)points.size();
    }
};

static bool
profile_bristle_comparison(Milton* milton, const char* output, double sample_error)
{
    std::vector<BristleSampleTrial> trials;
    i64 masters = 0, total = 0, skipped = 0;
    CanvasView* view = milton->view;
    RenderBackend* r = milton->renderer;
    for ( Layer* layer = milton->canvas->root_layer; layer; layer = layer->next ) {
        for ( i64 i = 0; i < layer->strokes.count; ++i ) {
            Stroke* stroke = get(&layer->strokes, i);
            if ( !stroke->bristles ) { continue; }
            ++masters;
            if ( sample_error > 0 ) {
                trials.push_back({stroke, *stroke});
                total += stroke->num_points;
                continue;
            }
            for ( i32 tip = 0; tip < stroke->bristles->count; ++tip ) {
                const Speckle& speckle = stroke->bristles->tips[tip];
                i64 radius = max((i64)1, (i64)round(stroke->brush.radius * (speckle.radius / 1000.0)));
                bool omit = 2.0 * radius < (double)view->scale;
                if ( layer->flags & LayerFlags_VISIBLE ) { ++total; skipped += omit; }
            }
        }
    }
    if ( !masters ) { fprintf(stderr, "Canvas contains no bristle strokes\n"); return false; }
    const int width = view->screen_size.w, height = view->screen_size.h;
    const size_t bytes = (size_t)width * height * 4;
    std::vector<u8> images[2] = {std::vector<u8>(bytes), std::vector<u8>(bytes)};
    bool passed = true;
    if ( sample_error > 0 ) {
        // Prime driver state and allocate the clip array for both paths.
        // Each timed replay below still rebuilds geometry from scratch.
        gpu_clip_strokes_and_update(&milton->root_arena, r, view, view->scale, milton->canvas->root_layer,
                                    &milton->working_stroke, 0, 0, width, height, ClipFlags_JUST_CLIP);
        gpu_render_canvas(r, 0, 0, width, height, 1, false);
        glFinish();
    }
    for ( int variant = 0; variant < 2; ++variant ) {
        r->legacy_bristle_cutoff = variant != 0 && sample_error == 0;
        gpu_free_strokes(r, milton->canvas);
        glFinish();
        u64 start = SDL_GetPerformanceCounter();
        if ( variant && sample_error > 0 ) {
            for ( BristleSampleTrial& trial : trials ) {
                trial.simplify(sample_error * view->scale);
                skipped += trial.original.num_points - trial.stroke->num_points;
            }
        }
        r->replay_valid = false;
        gpu_clip_strokes_and_update(&milton->root_arena, r, view, view->scale, milton->canvas->root_layer,
                                    &milton->working_stroke, 0, 0, width, height, ClipFlags_JUST_CLIP);
        double cook = canvas_profile_elapsed(start);
        i64 elements = r->clip_array.count;
        gpu_render_canvas(r, 0, 0, width, height, 1, false);
        glFinish();
        double cold = canvas_profile_elapsed(start);
        double warm = 0;
        for ( int repeat = 0; repeat < 3; ++repeat ) {
            r->replay_valid = false;
            start = SDL_GetPerformanceCounter();
            gpu_clip_strokes_and_update(&milton->root_arena, r, view, view->scale, milton->canvas->root_layer,
                                        &milton->working_stroke, 0, 0, width, height, ClipFlags_JUST_CLIP);
            gpu_render_canvas(r, 0, 0, width, height, 1, false);
            glFinish();
            warm += canvas_profile_elapsed(start);
        }
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, images[variant].data());
        const char* alternate = sample_error > 0 ? "Simplified" : "Legacy cutoff";
        fprintf(stdout, "%s: cold %.2f ms (cook %.2f), warm uncached %.2f ms, %lld elements\n",
                variant ? alternate : "All bristles", cold, cook, warm / 3, (long long)elements);
        passed &= glGetError() == GL_NO_ERROR;
    }
    r->legacy_bristle_cutoff = false;
    gpu_free_strokes(r, milton->canvas);
    for ( BristleSampleTrial& trial : trials ) {
        trial.stroke->points = trial.original.points;
        trial.stroke->pressures = trial.original.pressures;
        trial.stroke->angles = trial.original.angles;
        trial.stroke->num_points = trial.original.num_points;
    }
    std::vector<u8> diff(bytes);
    size_t changed = 0, changed_over_2 = 0;
    u64 sum = 0;
    int worst = 0;
    for ( size_t i = 0; i < bytes; i += 4 ) {
        int pixel_worst = 0;
        for ( int channel = 0; channel < 3; ++channel ) {
            int delta = abs((int)images[0][i + channel] - (int)images[1][i + channel]);
            diff[i + channel] = (u8)min(255, delta * 4);
            pixel_worst = max(pixel_worst, delta);
            sum += delta;
        }
        diff[i + 3] = 255;
        changed += pixel_worst > 0;
        changed_over_2 += pixel_worst > 2;
        worst = max(worst, pixel_worst);
    }
    if ( sample_error > 0 ) { fprintf(stdout, "Tolerance %.6g px; ", sample_error); }
    fprintf(stdout, "%s omitted: %lld of %lld; changed pixels %zu / %zu (>2 LSB %zu); "
                    "mean RGB delta %.4f, maximum %d LSB\n",
            sample_error > 0 ? "Path samples" : "Visible tips", (long long)skipped, (long long)total, changed, bytes / 4, changed_over_2,
            (double)sum / (3 * (bytes / 4)), worst);
    const char* suffixes[] = {"_all.png", sample_error > 0 ? "_simplified.png" : "_culled.png", "_difference_x4.png"};
    for ( int variant = 0; variant < 3; ++variant ) {
        std::vector<u8>& pixels = variant < 2 ? images[variant] : diff;
        for ( int y = 0; y < height / 2; ++y ) {
            for ( int x = 0; x < width * 4; ++x ) {
                swap(pixels[(size_t)y * width * 4 + x], pixels[(size_t)(height - y - 1) * width * 4 + x]);
            }
        }
        char path[MAX_PATH] = {};
        int count = snprintf(path, sizeof(path), "%s%s", output, suffixes[variant]);
        if ( count < 0 || count >= (int)sizeof(path)
             || !stbi_write_png(path, width, height, 4, pixels.data(), width * 4) ) {
            fprintf(stderr, "Cannot write comparison image %s\n", path);
            passed = false;
        } else { fprintf(stdout, "Image: %s\n", path); }
    }
    return passed;
}

static bool
profile_bristle_costs(Milton* milton)
{
    struct Saved {
        Stroke* stroke;
        const SpeckleMap* map;
        SpeckleMap temporary;
        StrokeMask* mask;
        u32 flags;
    };
    std::vector<Saved> saved;
    Stroke* sample = nullptr;
    bool grouped = false;
    for ( Layer* layer = milton->canvas->root_layer; layer; layer = layer->next ) {
        grouped |= (layer->flags & LayerFlags_VISIBLE) && layer->groups;
        for ( i64 i = 0; i < layer->strokes.count; ++i ) {
            Stroke* stroke = get(&layer->strokes, i);
            if ( !stroke->bristles ) { continue; }
            saved.push_back({stroke, stroke->bristles, *stroke->bristles, stroke->mask, stroke->flags});
            if ( !sample || sample->num_points < stroke->num_points ) { sample = stroke; }
        }
    }
    if ( !sample ) { fprintf(stderr, "Canvas contains no bristle strokes\n"); return false; }
    struct Calls {
        glBufferDataProc* buffer_data;
        glDrawElementsProc* draw_elements;
        glReadPixelsProc* read_pixels;
        glDrawElementsInstancedProc* instanced;
        u64 buffers, bytes, draws, indices, reads;
    };
    static Calls calls;
    calls = {glBufferData, glDrawElements, glReadPixels, glDrawElementsInstanced};
    glBufferData = [](GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
        ++calls.buffers;
        if ( data ) { calls.bytes += size; }
        calls.buffer_data(target, size, data, usage);
    };
    glDrawElements = [](GLenum mode, GLsizei count, GLenum type, const void* indices) {
        ++calls.draws;
        calls.indices += count;
        calls.draw_elements(mode, count, type, indices);
    };
    if ( calls.instanced ) {
        glDrawElementsInstanced = [](GLenum mode, GLsizei count, GLenum type, const void* indices, GLsizei n) {
            ++calls.draws;
            calls.indices += (u64)count * n;
            calls.instanced(mode, count, type, indices, n);
        };
    }
    glReadPixels = [](GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void* pixels) {
        ++calls.reads;
        calls.read_pixels(x, y, w, h, format, type, pixels);
    };
    auto clear_calls = [&] { calls.buffers = calls.bytes = calls.draws = calls.indices = calls.reads = 0; };
    RenderBackend* r = milton->renderer;
    CanvasView* view = milton->view;
    const int width = view->screen_size.w, height = view->screen_size.h;
    Stroke* working = &milton->working_stroke;
    v2l* working_points = working->points;
    f32* working_pressures = working->pressures;
    auto clip = [&](ClipFlags flags) {
        gpu_clip_strokes_and_update(&milton->root_arena, r, view, view->scale, milton->canvas->root_layer,
                                    working, 0, 0, width, height, flags);
    };
    auto render = [&] { gpu_render_canvas(r, 0, 0, width, height, 1, false); };
    auto statistics = [&](int frames = 1) {
        fprintf(stdout, "; per frame: uploads %.1f calls / %.2f MiB, indexed draws %.1f / %.2f M indices, readbacks %.1f\n",
                (double)calls.buffers / frames, calls.bytes / (frames * 1024.0 * 1024),
                (double)calls.draws / frames, calls.indices / (frames * 1000000.0), (double)calls.reads / frames);
    };
    // A fallback leaves the direct image bound. Never compare it against itself.
    bool profile_tiles = !grouped;
    if ( grouped ) {
        fprintf(stdout, "Skipping tile comparisons because visible layer groups require direct replay.\n");
    } else {
        std::vector<u8> direct((size_t)width * height * 4), tiled(direct.size());
        r->replay_valid = false;
        clip(ClipFlags_JUST_CLIP);
        render();
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, direct.data());
        clip(ClipFlags_TILE_SCENE);
        profile_tiles = gpu_render_tile_cache(r, 0, 0, width, height);
        if ( !profile_tiles ) {
            const i64 step = tile_grid_scale(view->scale) * CANVAS_TILE_SIZE;
            Rect area = raster_to_canvas_bounding_rect(view, 0, 0, width, height, view->scale);
            i64 columns = tile_floor(area.right, step) - tile_floor(area.left, step) + 1;
            i64 rows = tile_floor(area.bottom, step) - tile_floor(area.top, step) + 1;
            fprintf(stdout, "Skipping tile comparisons after direct fallback for %lld x %lld tiles.\n",
                    (long long)columns, (long long)rows);
        } else {
            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, tiled.data());
            int worst = 0;
            size_t different = 0;
            for ( size_t i = 0; i < direct.size(); ++i ) {
                int delta = abs((int)direct[i] - (int)tiled[i]);
                worst = max(worst, delta);
                different += delta > 2;
            }
            fprintf(stdout, "Static tiled vs direct: %d LSB, %zu differing channels\n", worst, different);
        }
        gpu_clear_tile_cache(r);
    }
    for ( int variant = 0; variant < 8; ++variant ) {
        gpu_free_strokes(r, milton->canvas);
        const int counts[] = {64, 16, 4, 1, 64, 64, 64, 64};
        const char* label = variant == 4 ? "round" : variant == 5 ? "unmasked" :
                            variant == 6 ? "overlap on" : variant == 7 ? "isolated" : "ellipse";
        for ( Saved& item : saved ) {
            item.stroke->mask = variant == 5 ? nullptr : item.mask;
            item.stroke->flags = item.flags;
            if ( variant >= 6 ) {
                item.stroke->flags &= ~(StrokeFlag_PRESERVE_OPACITY | StrokeFlag_BRISTLE_ISOLATED);
                if ( variant == 7 ) { item.stroke->flags |= StrokeFlag_BRISTLE_ISOLATED; }
            }
            item.temporary = *item.map;
            item.temporary.count = min(item.temporary.count, counts[variant]);
            if ( variant == 4 ) {
                for ( int i = 0; i < item.temporary.count; ++i ) {
                    item.temporary.tips[i].minor = item.temporary.tips[i].angle = 0;
                }
            }
            item.stroke->bristles = &item.temporary;
        }
        clear_calls();
        glFinish();
        u64 started = SDL_GetPerformanceCounter();
        clip(ClipFlags_JUST_CLIP);
        double cook = canvas_profile_elapsed(started);
        r->replay_valid = false;
        render();
        glFinish();
        fprintf(stdout, "Replay %d %s tips: cold %.2f ms (cook/submit %.2f, render/drain %.2f)",
                counts[variant], label,
                canvas_profile_elapsed(started), cook, canvas_profile_elapsed(started) - cook);
        statistics();
        double elapsed = 0;
        clear_calls();
        for ( int repeat = 0; repeat < 3; ++repeat ) {
            r->replay_valid = false;
            started = SDL_GetPerformanceCounter();
            clip(ClipFlags_JUST_CLIP);
            render();
            glFinish();
            elapsed += canvas_profile_elapsed(started);
        }
        fprintf(stdout, "Replay %d %s tips: warm uncached avg %.2f ms",
                counts[variant], label, elapsed / 3);
        statistics(3);
    }
    gpu_free_strokes(r, milton->canvas);
    for ( Saved& item : saved ) {
        item.stroke->bristles = item.map;
        item.stroke->mask = item.mask;
        item.stroke->flags = item.flags;
    }
    clip(ClipFlags_JUST_CLIP);
    render();
    glFinish();
    fprintf(stdout, "Working sample: %d points, %d tips, radius %.2f px, flags 0x%x, hardness %.3f\n",
            sample->num_points, sample->bristles->count, (double)sample->brush.radius / view->scale,
            sample->flags, sample->brush.hardness);
    bool passed = true;
    for ( int tiled = 0; tiled < (profile_tiles ? 2 : 1); ++tiled ) {
        reset_working_stroke(milton);
        gpu_clear_tile_cache(r);
        if ( tiled ) {
            clip(ClipFlags_TILE_SCENE);
            passed &= gpu_render_tile_cache(r, 0, 0, width, height);
            glFinish();
        }
        auto profile_working = [&](int count, int mode) {
            reset_working_stroke(milton);
            working->layer_id = milton->canvas->working_layer->id;
            working->brush = sample->brush;
            working->bristles = sample->bristles;
            working->flags = sample->flags;
            if ( mode ) {
                working->flags &= ~(StrokeFlag_PRESERVE_OPACITY | StrokeFlag_BRISTLE_ISOLATED);
                if ( mode == 2 ) { working->flags |= StrokeFlag_BRISTLE_ISOLATED; }
            }
            working->points = sample->points;
            working->pressures = sample->pressures;
            working->angles = sample->angles;
            working->num_points = min(count, sample->num_points);
            working->bounding_rect = bounding_box_for_stroke(working);
            clear_calls();
            double elapsed = 0;
            i64 builds = 0, hits = 0, replays = 0;
            for ( int repeat = 0; repeat < 3; ++repeat ) {
                working->num_points = min(sample->num_points, max(1, count - 2 + repeat));
                working->bounding_rect = bounding_box_for_stroke(working);
                u64 started = SDL_GetPerformanceCounter();
                clip(tiled ? ClipFlags_TILE_SCENE : ClipFlags_JUST_CLIP);
                if ( tiled ) { passed &= gpu_render_tile_cache(r, 0, 0, width, height); }
                else { render(); }
                glFinish();
                elapsed += canvas_profile_elapsed(started);
                builds += r->tile_builds;
                hits += r->tile_hits;
                replays += r->replay_cache_hit;
            }
            fprintf(stdout, "%s %s working %d points: avg %.2f ms, builds %.1f hits %.1f replay hits %.1f",
                    tiled ? "Tiles" : "Direct", mode == 0 ? "saved" : mode == 1 ? "overlap" : "isolated",
                    working->num_points, elapsed / 3, builds / 3.0, hits / 3.0, replays / 3.0);
            statistics(3);
        };
        for ( int count : {16, 64, 256, sample->num_points} ) {
            profile_working(count, 0);
            // The canvas worker bypasses tiles for bristles.
            if ( !tiled ) {
                profile_working(count, 1);
                profile_working(count, 2);
            }
        }
    }
    reset_working_stroke(milton);
    working->points = working_points;
    working->pressures = working_pressures;
    glBufferData = calls.buffer_data;
    glDrawElements = calls.draw_elements;
    glDrawElementsInstanced = calls.instanced;
    glReadPixels = calls.read_pixels;
    return passed && glGetError() == GL_NO_ERROR;
}
