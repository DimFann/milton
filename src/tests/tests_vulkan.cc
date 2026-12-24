// Exercise Vulkan without a GL context independently of user files and settings.
static bool test_vulkan_presenter()
{
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    EditorPresentation display;
    bool ok = display.try_open(mlt::GraphicsBackend::Vulkan,128,128,SDL_WINDOW_HIDDEN) == TXT_Count;
    auto* window = display.window;
    auto& v = vulkan_presenter;
    ok = ok && !display.context && !display.drawable && !SDL_GL_GetCurrentContext();
    if (ok) ImGui::GetIO().IniFilename = nullptr;
    for (int size : {128,192}) {
        if (!ok) break;
        ok = SDL_SetWindowSize(window,size,size) && SDL_SyncWindow(window) && v.resize(size,size);
        if (!ok) break;
        // A hidden window may have no swapchain image. Read from an explicit
        // target so the check never reads beyond the previous backbuffer.
        auto* target = SDL_CreateTexture(v.renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_TARGET,size,size);
        ok = target && SDL_SetRenderTarget(v.renderer,target);
        if (!ok) break;
        auto backend = std::make_unique<RenderBackend>();
        auto layer = std::make_unique<Layer>();
        auto editor = std::make_unique<Milton>();
        CanvasState canvas{};
        canvas.root_layer = canvas.working_layer = layer.get();
        CanvasView view{};
        view.scale = 1;
        view.screen_size = {size,size};
        view.background_color = {1,0,0};
        editor->view = &view;
        editor->canvas = &canvas;
        editor->renderer = backend.get();
        layer->flags = LayerFlags_VISIBLE;
        layer->alpha = 1;
        auto& stroke = editor->working_stroke;
        stroke.brush = default_brush();
        stroke.brush.radius = 8;
        stroke.brush.color = {0,1,0,1};
        stroke.num_points = 1;
        v2l point = {40,size-10};
        float pressure = 1;
        stroke.points = &point;
        stroke.pressures = &pressure;
        const u8* sampled = nullptr;
        CanvasView sampled_view{};
        int offset = 4*((size-10)*size+40);
        ok = gpu_init(backend.get(),&view,nullptr,false) && backend->portable_canvas
            && render_portable_canvas(editor.get(),1)
            && backend->portable->gpu && backend->portable->sample_pending
            && gpu_get_last_rendered_canvas(backend.get(),&sampled,&sampled_view)
            && sampled[offset+1] == 255 && sampled[0] == 255;
        layer->strokes.count = 1;
        auto& committed = layer->strokes.root.data[0];
        committed = stroke;
        stroke.num_points = 0;
        committed.group_id = 1;
        LayerGroup group{};
        group.id = 1;
        group.alpha = 0.5f;
        layer->groups = &group;
        std::vector<u8> data(size*size*4);
        ok = ok && gpu_render_to_buffer(editor.get(),data.data(),1,0,0,size,size,0)
            && data[offset+1] == 255 && data[offset+3] == 128 && !data[3];
        // Exercise compute, CPU effect fallback and restoration of the GPU
        // target. Compare the composed canvas against an independent export.
        auto compare = [&](bool expect_gpu) {
            if (!render_portable_canvas(editor.get(),1) || backend->portable->gpu!=expect_gpu
                || !gpu_get_last_rendered_canvas(backend.get(),&sampled,&sampled_view)
                || !gpu_render_to_buffer(editor.get(),data.data(),1,0,0,size,size,1)) return false;
            for (size_t i=0; i<data.size(); ++i) {
                if (abs(int(data[i])-int(sampled[i]))>2) {
                    fprintf(stderr,"Difference at %zu: CPU %u GPU %u\n",i,data[i],sampled[i]);
                    return false;
                }
            }
            return true;
        };
        ok = ok && compare(true);
        LayerEffect blur{};
        blur.type = LayerEffectType_BLUR;
        blur.enabled = true;
        blur.blur.original_scale = 1;
        blur.blur.kernel_size = 4;
        layer->effects = &blur;
        ok = ok && compare(false);
        layer->effects = nullptr;
        stroke.num_points = 1;
        v2l center = {50,size-12};
        stroke.points = &center;
        stroke.brush.color = {0,0,0.5f,0.5f};
        stroke.brush.shape = BrushShape_RECTANGLE;
        stroke.brush.shape_aspect = 0.7f;
        stroke.brush.corner_radius = 0.5f;
        stroke.brush.shape_axis_x = 0.8f;
        stroke.brush.shape_axis_y = 0.6f;
        ok = ok && compare(true);
        stroke.flags = StrokeFlag_ERASER;
        stroke.brush.alpha = 0.5f;
        ok = ok && compare(true);
        stroke.flags = StrokeFlag_PRESERVE_OPACITY;
        stroke.brush.shape = BrushShape_BRISTLE;
        stroke.bristles = &DEFAULT_BRISTLES;
        ok = ok && compare(true);
        stroke.num_points = 0;
        group.alpha = 1;
        ok = ok && render_portable_canvas(editor.get(),1) && backend->portable->gpu && !SDL_GL_GetCurrentContext();
        gpu_release_data(backend.get());
        if (!ok) { std::fprintf(stderr,"Editor canvas or export failed: %s\n",SDL_GetError()); break; }
        ImGui::GetIO().DisplaySize = ImVec2(float(size),float(size));
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui::NewFrame();
        unsigned char icon[] = {0,0,255,255};
        v.upload(7,icon,1,1);
        ImGui::GetForegroundDrawList()->AddImage(gui_texture_id(7),ImVec2(0,0),ImVec2(20,20));
        ImGui::Render();
        ok = v.compose(ImGui::GetDrawData());
        SDL_Surface* pixels = ok ? SDL_RenderReadPixels(v.renderer,nullptr) : nullptr;
        Uint8 r,g,b,a;
        ok = pixels && pixels->w == size && pixels->h == size
            && SDL_ReadSurfacePixel(pixels,10,10,&r,&g,&b,&a) && b>240
            && SDL_ReadSurfacePixel(pixels,40,10,&r,&g,&b,&a) && r>240 && g<10
            && SDL_ReadSurfacePixel(pixels,40,size-10,&r,&g,&b,&a) && g>240 && r<10;
        if (!ok && pixels) {
            std::fprintf(stderr,"Expected %d, got %dx%d\n",size,pixels->w,pixels->h);
            for (int i : {0,1,2}) {
                SDL_ReadSurfacePixel(pixels,i ? 40 : 10,i==2 ? size-10 : 10,&r,&g,&b,&a);
                std::fprintf(stderr,"Pixel %d = %u,%u,%u,%u\n",i,r,g,b,a);
            }
        }
        SDL_DestroySurface(pixels);
        SDL_SetRenderTarget(v.renderer,nullptr);
        SDL_DestroyTexture(target);
        if (ok) ok = SDL_RenderPresent(v.renderer);
    }
    if (!ok) std::fprintf(stderr,"Vulkan presentation check failed: %s\n",SDL_GetError());
    display.close();
    if (ok) {
        ok = display.try_open(mlt::GraphicsBackend::OpenGL,128,128,SDL_WINDOW_HIDDEN) == TXT_Count
            && !display.vulkan && !v.renderer && display.context && v.icons.empty();
        display.close();
    }
    SDL_Quit();
    return ok;
}
