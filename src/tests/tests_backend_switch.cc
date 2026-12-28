// Exercise the same window handoff as Settings, without changing preferences.
static bool test_backend_switch()
{
    using Backend=mlt::GraphicsBackend;
    constexpr int w=320,h=256;
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    EditorPresentation display;
    if (display.try_open(Backend::OpenGL,w,h,SDL_WINDOW_HIDDEN)!=TXT_Count) return false;
    PlatformState platform{};
    platform.width=w;
    platform.height=h;
    platform.ui_scale=1;
    platform.window=display.window;
    platform.window_id=SDL_GetWindowID(display.window);
    platform_init(&platform,display.window);
    setup_editor_ui(platform);
    Milton m{};
    milton_init(&m,w,h,1,nullptr,MiltonInit_FOR_TEST);
    m.platform=&platform;
    milton_reset_canvas_and_set_default(&m);
    auto& graphics=m.gui->backend;
    graphics=BackendSettings::startup(Backend::OpenGL,nullptr);
    auto* r=m.renderer;
    if (!gpu_init(r,m.view,&m.gui->picker) || !gpu_start_canvas_worker(r,display.window)) return false;
    auto* layer=m.canvas->working_layer;
    Stroke dot{};
    dot.brush=default_brush();
    dot.brush.radius=16*m.view->scale;
    dot.brush.color={0,0,0,1};
    dot.layer_id=layer->id;
    dot.id=m.canvas->stroke_id_count++;
    dot.num_points=1;
    dot.points=arena_alloc_elem(&m.canvas->arena,v2l);
    dot.pressures=arena_alloc_elem(&m.canvas->arena,float);
    dot.points[0]=raster_to_canvas(m.view,{160,128});
    dot.pressures[0]=1;
    layer::layer_push_stroke(layer,dot);
    m.current_mode=MiltonMode::LIQUEFY;
    m.liquefy_radius=42;
    m.liquefy_strength=100;
    MiltonInput drag{};
    drag.input_count=2;
    drag.points[0]={160,128};
    drag.points[1]={180,128};
    liquefy_input(&m,&drag);
    if (!liquefy_finish(&m)) return false;
    auto camera=*m.view;
    auto* edited=get(&layer->strokes,0)->points;
    std::vector<u8> pixels(w*h*4);
    auto verify=[&]() {
        if (m.canvas->working_layer!=layer || get(&layer->strokes,0)->points!=edited ||
            !m.canvas->history.count || memcmp(&camera,m.view,sizeof(camera)) ||
            platform.window_id!=SDL_GetWindowID(display.window) ||
            display.vulkan!=(graphics.active==Backend::Vulkan) || display.vulkan!=r->portable_canvas ||
            (!display.vulkan && !r->canvas_worker)) return false;
        if (!gpu_render_to_buffer(&m,pixels.data(),1,0,0,w,h,1) ||
            pixels[4*(128*w+180)]>=pixels[0]) return false;
        if (display.vulkan) {
            auto deadline=SDL_GetTicks()+10000;
            do {
                if (!render_portable_canvas(&m,m.view->scale) || SDL_GetTicks()>deadline) return false;
                SDL_Delay(1);
            } while (r->portable_pending || r->portable->replay);
            if (!r->portable->gpu) return false;
        } else {
            gpu_clip_strokes_and_update(&m.root_arena,r,m.view,m.view->scale,m.canvas->root_layer,
                                        &m.working_stroke,0,0,w,h,ClipFlags_TILE_SCENE);
            gpu_render(r,0,0,w,h);
        }
        display.new_frame();
        ImGui::NewFrame();
        ImGui::TextUnformatted("Milton");
        display.compose(r,true);
        display.present(0);
        return true;
    };
    if (!verify()) return false;
    for (int i=0;i<4;++i) {
        graphics.pending=display.vulkan ? Backend::OpenGL : Backend::Vulkan;
        auto previous=platform.window_id;
        if (switch_editor_backend(&m,display,platform,[](Backend){return false;})!=TXT_backend_save_error ||
            platform.window_id!=previous || gpu_open_preview_active(r) || !verify()) return false;
        graphics.pending=display.vulkan ? Backend::OpenGL : Backend::Vulkan;
        if (switch_editor_backend(&m,display,platform,[](Backend){return true;})!=TXT_Count ||
            platform.window_id==previous || !gpu_open_preview_active(r) || !r->opening.presented) return false;
        auto deadline=SDL_GetTicks()+10000;
        do {
            MiltonInput input{};
            input.mode_to_set=MiltonMode::MODE_COUNT;
            input.flags=MiltonInputFlags_IMGUI_GRABBED_INPUT;
            m.flags|=MiltonStateFlags_RUNNING|MiltonStateFlags_AUTOSAVE_BLOCKED;
            milton_update_and_render(&m,&input);
            if (display.vulkan && !vulkan_presenter.draw_canvas()) return false;
            display.present(0);
            gpu_open_preview_presented(r);
            if (SDL_GetTicks()>deadline) return false;
            SDL_Delay(3);
        } while (gpu_open_preview_active(r));
        if (!r->opening.started_fade || !verify()) return false;
        if (!selection_undo_op(&m) || get(&layer->strokes,0)->points!=dot.points ||
            !selection_redo_op(&m) || get(&layer->strokes,0)->points!=edited) return false;
        printf("Switched to %s with unsaved stroke and history intact\n",mlt::backend_name(graphics.active));
    }
    gpu_free_strokes(r,m.canvas,false);
    gpu_release_data(r);
    platform_deinit(&platform);
    display.close();
    SDL_Quit();
    return true;
}
