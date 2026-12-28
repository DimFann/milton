static void setup_editor_ui(PlatformState& platform)
{
    milton_log("ImGUI setup\n");
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;  // Don't save any imgui.ini file
    gui_load_icons();
    PATH_CHAR fname[MAX_PATH] = TO_PATH_STR("Carlito.ttf");
    platform_fname_at_exe(fname, MAX_PATH);
    FILE* fd = platform_fopen(fname, TO_PATH_STR("rb"));

    if (!fd) return;
    if (fseek(fd,0,SEEK_END)==0) {
        long bytes=ftell(fd);
        if (bytes>0 && bytes<=INT_MAX && fseek(fd,0,SEEK_SET)==0) {
            void* data=ImGui::MemAlloc(bytes);
            if (data && fread(data,1,bytes,fd)==size_t(bytes))
                io.Fonts->AddFontFromMemoryTTF(data,int(bytes),int(14*platform.ui_scale));
            else if (data) ImGui::MemFree(data);
        }
    }
    fclose(fd);
}

// Carry only a small canvas image across device teardown. Use a neutral
// background if a stroke replay has not yet produced a matching camera.
struct SwitchPreview {
    SaveFrame image{};
    u8 background[4]{};

    explicit SwitchPreview(Milton* m) {
        image.view=*m->view;
        const u8* pixels=nullptr;
        if (gpu_preview_source(m,&pixels)) preview_downsample(image,pixels);
        if (!image.pixels) {
            image.size={1,1};
            for (int i=0;i<3;++i) background[i]=u8(255*mlt::unit(image.view.background_color.d[i]));
            background[3]=255;
        }
    }
    ~SwitchPreview() { free(image.pixels); }

    void show(EditorPresentation& display,RenderBackend* r) {
        gpu_begin_open_preview(r,image.view,image.view.screen_size,image.size,
                               image.pixels ? image.pixels : background);
        if (!gpu_open_preview_active(r)) return;
        if (display.vulkan) {
            auto& v=vulkan_presenter;
            auto bg=image.view.background_color;
            v.background={bg.r,bg.g,bg.b,1};
            gpu_draw_open_preview(r,SDL_GetTicks(),true);
            v.overlay_opening();
        } else {
            glBindFramebufferEXT(GL_FRAMEBUFFER,0);
            glViewport(0,0,r->width,r->height);
            glDisable(GL_SCISSOR_TEST);
            glDisable(GL_DEPTH_TEST);
            gpu_draw_open_preview(r,SDL_GetTicks(),true);
        }
        display.present(0);
        gpu_open_preview_presented(r);
    }
};

// Create a hidden replacement first. The current window, ImGui context
// and document remain usable if device creation or preference saving fails.
static Texts
switch_editor_backend(Milton* m, EditorPresentation& display, PlatformState& platform,
                      bool (*save)(mlt::GraphicsBackend))
{
    auto& choice=m->gui->backend;
    if (!choice.needs_switch()) return TXT_Count;
    auto* renderer=m->renderer;
    int w,h,x,y;
    SDL_GetWindowSize(display.window,&w,&h);
    SDL_GetWindowPosition(display.window,&x,&y);
    auto flags=SDL_GetWindowFlags(display.window);
    auto* previous_ui=ImGui::GetCurrentContext();
    auto style=ImGui::GetStyle();
    std::string layout=ImGui::SaveIniSettingsToMemory();
    SwitchPreview preview(m);
    preview.show(display,renderer);
    bool worker=renderer->canvas_worker!=nullptr;
    if (worker) gpu_stop_canvas_worker(renderer);

    EditorPresentation next;
    ImGui::SetCurrentContext(nullptr);
    auto error=next.try_open(choice.pending,w,h,SDL_WINDOW_HIDDEN |
        (flags & (SDL_WINDOW_HIGH_PIXEL_DENSITY|SDL_WINDOW_RESIZABLE|SDL_WINDOW_BORDERLESS)));
    auto fresh=std::make_unique<RenderBackend>();
    gpu_default_budgets(fresh.get());
    bool initialized=false;
    if (error==TXT_Count) {
        ImGui::GetIO().IniFilename=nullptr;
        SDL_SetWindowPosition(next.window,x,y);
        SDL_SetWindowTitle(next.window,SDL_GetWindowTitle(display.window));
        initialized=gpu_init_device(fresh.get(),m->view,&m->gui->picker,
                                    m->settings->high_precision_canvas!=0,next.vulkan);
        if (!initialized) error=TXT_backend_switch_failed;
        else if (!choice.apply(save)) error=TXT_backend_save_error;
    }
    if (error!=TXT_Count) {
        milton_log("Backend switch cancelled: %s (%s)\n",loc(error),SDL_GetError());
        if (initialized) gpu_release_data(fresh.get());
        next.close();
        ImGui::SetCurrentContext(previous_ui);
        if (display.context) SDL_GL_MakeCurrent(display.window,display.context);
        gpu_cancel_open_preview(renderer);
        if (worker) gpu_start_canvas_worker(renderer,display.drawable);
        choice.cancel();
        m->render_settings.do_full_redraw=true;
        return error==TXT_backend_save_error ? error : TXT_backend_switch_failed;
    }

    auto* next_ui=ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(previous_ui);
    if (display.context) {
        SDL_GL_MakeCurrent(display.window,display.context);
        gpu_free_strokes(renderer,m->canvas,false);
        gpu_free_strokes(&m->working_stroke,1,renderer,false);
        for (auto& stroke:m->canvas->stroke_graveyard)
            gpu_free_strokes(&stroke,1,renderer,false);
    }
    gpu_release_data(renderer);
    platform_deinit(&platform);
    display.close();

    display=next;
    *renderer=std::move(*fresh);
    choice.active=choice.requested=choice.saved;
    ImGui::SetCurrentContext(next_ui);
    if (display.context) SDL_GL_MakeCurrent(display.window,display.context);
    platform.window=display.window;
    platform.window_id=SDL_GetWindowID(display.window);
    platform.pen={};
    platform.tablet={};
    platform.imgui_pointer_captured=false;
    platform_init(&platform,display.window);
    ImGui::GetStyle()=style;
    ImGui::LoadIniSettingsFromMemory(layout.c_str(),layout.size());
    for (auto& stamp:gui_stamps) stamp.texture=0;
    setup_editor_ui(platform);
    gpu_update_background(renderer,m->view->background_color);
    gpu_update_canvas(renderer,m->canvas,m->view);
    gpu_resize(renderer,m->view);
    if (!display.vulkan && !gpu_start_canvas_worker(renderer,display.drawable))
        platform_dialog(loc(TXT_worker_failure),loc(TXT_render_error));
    if (flags & SDL_WINDOW_FULLSCREEN) SDL_SetWindowFullscreen(display.window,true);
    else if (flags & SDL_WINDOW_MAXIMIZED) SDL_MaximizeWindow(display.window);
#if defined(_WIN32)
    window_set_dark_titlebar(display.window,!m->settings->light_theme);
#endif
    if (!(flags & SDL_WINDOW_HIDDEN)) {
        SDL_ShowWindow(display.window);
        SDL_RaiseWindow(display.window);
    }
    display.resize(platform);
    renderer->minimum_open_animation=m->settings->minimum_open_animation!=0;
    preview.show(display,renderer);
    m->render_settings.do_full_redraw=true;
    platform.force_next_frame=true;
    return TXT_Count;
}
