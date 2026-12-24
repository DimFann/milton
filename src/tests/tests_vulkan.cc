// Exercise the GL-to-Vulkan bridge independently of user files and settings.
static bool test_vulkan_presenter()
{
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
    auto* window = SDL_CreateWindow("Presenter",128,128,SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
    auto& v = vulkan_presenter;
    bool ok = v.open(window,128,128);
    auto context = ok ? SDL_GL_CreateContext(v.drawable) : nullptr;
    ok = context && gl::load();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    bool initialized = ok && ImGui_ImplSDLRenderer3_Init(v.renderer);
    ok = initialized;
    for (int size : {128,192}) {
        if (!ok) break;
        ok = SDL_SetWindowSize(window,size,size) && SDL_SyncWindow(window) && v.resize(size,size);
        if (!ok) break;
        // A hidden window may have no swapchain image. Read from an explicit
        // target so the check never reads beyond the previous backbuffer.
        auto* target = SDL_CreateTexture(v.renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_TARGET,size,size);
        ok = target && SDL_SetRenderTarget(v.renderer,target);
        if (!ok) break;
        glViewport(0,0,size,size);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(1,0,0,1);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0,0,size,size/2);
        glClearColor(0,1,0,1);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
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
    if (initialized) ImGui_ImplSDLRenderer3_Shutdown();
    ImGui::DestroyContext();
    if (context) SDL_GL_DestroyContext(context);
    v.close();
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
    return ok;
}
