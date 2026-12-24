// Use a separate temporary document. Never write to the supplied canvas.
static bool
profile_open_preview(Milton* m, SDL_Window* window, const char* output)
{
    RenderBackend* r = m->renderer;
    CanvasView* view = m->view;
    PlatformState platform = {};
    platform.window = window;
    platform.width = r->width;
    platform.height = r->height;
    m->platform = &platform;
    m->mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = false;
    m->flags &= ~MiltonStateFlags_DEFAULT_CANVAS;
    PATH_CHAR path[MAX_PATH] = {};
    PATH_SNPRINTF(path, MAX_PATH, TO_PATH_STR("preview-test-%d.mlt"), (int)getpid());
    platform_fname_at_config(path, MAX_PATH);
    m->persist->mlt_file_path = path;
    if ( !gpu_start_canvas_worker(r, window) ) { return false; }
    auto frame = [&](bool save = false) {
        MiltonInput input = {};
        input.mode_to_set = MiltonMode::MODE_COUNT;
        input.flags = MiltonInputFlags_IMGUI_GRABBED_INPUT;
        if ( save ) { binding_dispatch_action(Action_SAVE, &input, m, {}); }
        milton_update_and_render(m, &input);
        glFinish();
    };
    auto settle = [&]() {
        u32 start = SDL_GetTicks();
        const u8* pixels = nullptr;
        do {
            frame();
            if ( gpu_preview_source(m, &pixels) ) { return true; }
            SDL_Delay(2);
        } while ( SDL_GetTicks() - start < 10000 );
        return false;
    };
    auto capture = [&](const char* suffix) {
        char name[MAX_PATH] = {};
        snprintf(name, sizeof(name), "%s-%s.png", output, suffix);
        std::vector<u8> image((size_t)r->width * r->height * 4);
        glBindFramebufferEXT(GL_FRAMEBUFFER, 0);
        glReadPixels(0, 0, r->width, r->height, GL_RGBA, GL_UNSIGNED_BYTE, image.data());
        for ( int y = 0; y < r->height/2; ++y ) {
            for ( int x = 0; x < r->width*4; ++x ) {
                swap(image[(size_t)y*r->width*4+x], image[(size_t)(r->height-1-y)*r->width*4+x]);
            }
        }
        return stbi_write_png(name, r->width, r->height, 4, image.data(), r->width*4) != 0;
    };
    bool ok = settle();
    if ( !ok ) { fprintf(stderr, "Initial render timed out\n"); return false; }
    frame(true);
    // Queue an older autosave and explicitly save a new camera before
    // the worker has a matching image. The header must win immediately.
    trigger_async_save(m);
    milton_resize_and_pan(m, {33, -19}, view->screen_size);
    view->angle += 0.07f;
    view->flipped = !view->flipped;
    view->scale += view->scale / 10;
    gpu_update_canvas(r, m->canvas, view);
    CanvasView immediate = *view;
#if defined(_WIN32)
    // Simulate a short-lived reader blocking atomic replacement.
    FILE* reader = platform_fopen(path, TO_PATH_STR("rb"));
    if ( !reader ) { return false; }
    SDL_Thread* release_reader = SDL_CreateThread([](void* file) -> int {
        SDL_Delay(35);
        return fclose((FILE*)file);
    }, "preview test reader", reader);
    if ( !release_reader ) { fclose(reader); return false; }
#endif
    frame(true);
#if defined(_WIN32)
    SDL_WaitThread(release_reader, nullptr);
#endif
    view->pan_center = {};
    milton_load(m, false, false);
    ok &= !memcmp(&immediate, view, sizeof(immediate)) && !gpu_open_preview_active(r);
    gpu_update_canvas(r, m->canvas, view);
    if ( !settle() ) { fprintf(stderr, "View change did not settle\n"); return false; }
    CanvasView saved = *view;
    std::vector<u8> reference(r->sampling_pixels, r->sampling_pixels + canvas_raster_bytes(saved));
    u64 start = SDL_GetPerformanceCounter();
    frame(true);
    fprintf(stdout, "Ctrl+S including frame %.2f ms, preview %dx%d\n", canvas_profile_elapsed(start),
            m->save_frame.size.w, m->save_frame.size.h);
    if ( (m->flags & MiltonStateFlags_LAST_SAVE_FAILED) || !m->save_frame.pixels ) { return false; }
    SDL_SetAtomicInt(&r->canvas_worker->hold, 1);
    view->pan_center = {};
    start = SDL_GetPerformanceCounter();
    milton_load(m, false, false);
    gpu_update_canvas(r, m->canvas, view);
    frame();
    fprintf(stdout, "First preview %.2f ms, active %d\n", canvas_profile_elapsed(start), gpu_open_preview_active(r));
    ok &= !memcmp(&saved, view, sizeof(saved)) && gpu_open_preview_active(r)
          && !r->opening.started_fade && gpu_tile_cache_pending(r);
    ok &= capture("start");
    m->settings->minimum_open_animation = 0;
    r->opening.started = SDL_GetTicks() - 125;
    frame();
    ok &= capture("loading");
    SDL_SetAtomicInt(&r->canvas_worker->hold, 0);
    ok &= settle();
    ok &= r->opening.started_fade && r->sampling_pixels
          && !memcmp(reference.data(), r->sampling_pixels, reference.size());
    r->opening.completed = SDL_GetTicks() - 100;
    frame();
    ok &= gpu_open_preview_active(r) && capture("fade");
    r->opening.completed = SDL_GetTicks() - 200;
    frame();
    ok &= !gpu_open_preview_active(r) && capture("ready");

    // Exercise the interactive Open path at normal speed, without
    // delaying the worker or writing screenshots during replay.
    m->settings->minimum_open_animation = 1;
    MiltonInput reopen = {};
    reopen.mode_to_set = MiltonMode::MODE_COUNT;
    reopen.flags = MiltonInputFlags_OPEN_FILE | MiltonInputFlags_IMGUI_GRABBED_INPUT;
    start = SDL_GetPerformanceCounter();
    milton_update_and_render(m, &reopen);
    glFinish();
    double first = canvas_profile_elapsed(start);
    ok &= gpu_open_preview_active(r) && r->opening.visible;
    // Simulate slow startup work between drawing and presenting the first frame.
    r->opening.started -= 700;
    gpu_open_preview_presented(r);
    ok &= r->opening.presented && SDL_GetTicks() - r->opening.started < 600;
    u32 presented = r->opening.started;
    frame();
    gpu_open_preview_presented(r);
    ok &= r->opening.started == presented && !r->opening.started_fade;
    ok &= settle();
    double live = canvas_profile_elapsed(start);
    if ( SDL_GetTicks() - r->opening.started < 600 ) {
        ok &= gpu_open_preview_active(r) && !r->opening.started_fade;
    }
    while ( gpu_open_preview_active(r) && canvas_profile_elapsed(start) < 10000 ) {
        frame();
        SDL_Delay(1);
    }
    fprintf(stdout, "Open: preview %.2f ms, live %.2f ms, fade done %.2f ms\n",
            first, live, canvas_profile_elapsed(start));
    ok &= !gpu_open_preview_active(r) && !memcmp(view, &saved, sizeof(saved))
          && canvas_profile_elapsed(start) >= 800;
    milton_flush_save(m);

    view->screen_size = {saved.screen_size.w - 101, saved.screen_size.h - 57};
    milton_load(m, false, false);
    ok &= gpu_open_preview_active(r)
          && raster_to_canvas(view, {view->screen_size.w/2, view->screen_size.h/2})
             == raster_to_canvas(&saved, {saved.screen_size.w/2, saved.screen_size.h/2});
    view->screen_size = saved.screen_size;
    milton_resize_and_pan(m, {3, 2}, view->screen_size);
    frame();
    ok &= !gpu_open_preview_active(r);

    // A damaged optional image must leave the view and document readable.
    FILE* fd = platform_fopen(path, TO_PATH_STR("r+b"));
    if ( fd ) {
        fseek(fd, -1, SEEK_END);
        int c = fgetc(fd);
        fseek(fd, -1, SEEK_END);
        fputc(c ^ 1, fd);
        fclose(fd);
    } else { ok = false; }
    m->flags &= ~MiltonStateFlags_JUST_SAVED;
    milton_load(m, false, false);
    ok &= (m->flags & MiltonStateFlags_JUST_SAVED) && !gpu_open_preview_active(r)
          && !m->save_frame.pixels && !memcmp(view, &saved, sizeof(saved));
    gpu_stop_canvas_worker(r);
    milton_kill_save_thread(m);
    PATH_CHAR name[MAX_PATH] = {};
    PATH_SNPRINTF(name, MAX_PATH, TO_PATH_STR("preview-test-%d.mlt"), (int)getpid());
    platform_delete_file_at_config(name, DeleteErrorTolerance_OK_NOT_EXIST);
    fprintf(stdout, "Saved view and preview: %s\n", ok ? "passed" : "FAILED");
    return ok && glGetError() == GL_NO_ERROR;
}
