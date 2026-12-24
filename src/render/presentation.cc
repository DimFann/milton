#include "imgui_impl_sdl3.h"
#include "imgui_impl_opengl3.h"

// The editor's canvas and worker share an OpenGL context group. The visible
// window can either share that drawable or present through SDL GPU.
struct EditorPresentation {
    SDL_Window* window = nullptr;
    SDL_Window* drawable = nullptr;
    SDL_GLContext context = nullptr;
    bool vulkan = false;
    int vsync = -1;

    void close()
    {
        if (ImGui::GetCurrentContext()) {
            auto& io = ImGui::GetIO();
            if (io.BackendRendererUserData) {
                if (vulkan) ImGui_ImplSDLRenderer3_Shutdown();
                else ImGui_ImplOpenGL3_Shutdown();
            }
            if (io.BackendPlatformUserData) ImGui_ImplSDL3_Shutdown();
            ImGui::DestroyContext();
        }
        if (context) SDL_GL_DestroyContext(context);
        if (vulkan) vulkan_presenter.close();
        if (window) SDL_DestroyWindow(window);
        *this = {};
    }

    Texts try_open(mlt::GraphicsBackend backend, int width, int height, SDL_WindowFlags flags)
    {
        vulkan = backend == mlt::GraphicsBackend::Vulkan;
        window = SDL_CreateWindow("Milton",width,height,flags | mlt::window_flags(backend));
        if (!window) return TXT_fatal_window_create;
        if (vulkan && !vulkan_presenter.open(window,width,height)) return TXT_vulkan_failure;
        drawable = vulkan ? vulkan_presenter.drawable : window;
        context = SDL_GL_CreateContext(drawable);
        if (!context) return TXT_fatal_gl_context;
        if (!gl::load()) return TXT_fatal_gl_load;
        if (vulkan && !vulkan_presenter.resize(width,height)) return TXT_vulkan_failure;

        ImGui::CreateContext();
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
#if USE_GL_3_2
        const char* version = "#version 330 \n";
#else
        const char* version = "#version 120 \n";
#endif
        const bool initialized = vulkan
            ? ImGui_ImplSDL3_InitForSDLRenderer(window,vulkan_presenter.renderer)
                && ImGui_ImplSDLRenderer3_Init(vulkan_presenter.renderer)
            : ImGui_ImplSDL3_InitForOpenGL(window,context) && ImGui_ImplOpenGL3_Init(version);
        if (!initialized) return TXT_fatal_imgui_init;
        SDL_GL_SetSwapInterval(vulkan ? 0 : 1);
        return TXT_Count;
    }

    void open(BackendSettings& settings, int width, int height, bool fullscreen)
    {
        SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY
            | (fullscreen ? SDL_WINDOW_FULLSCREEN : SDL_WINDOW_RESIZABLE);
        settings.active = settings.requested;
        Texts error = try_open(settings.active,width,height,flags);
        if (error != TXT_Count && vulkan) {
            milton_log("Vulkan unavailable (%s, %s). Falling back to OpenGL.\n",loc(error),SDL_GetError());
            close();
            settings.active = mlt::GraphicsBackend::OpenGL;
            error = try_open(settings.active,width,height,flags);
        }
        if (error != TXT_Count) {
            milton_log("Graphics initialization failed: %s\n",SDL_GetError());
            close();
            milton_die_gracefully(loc(error));
        }
        milton_log("%s UI and presentation active.\n",mlt::backend_name(settings.active));
    }

    void new_frame()
    {
        if (vulkan) ImGui_ImplSDLRenderer3_NewFrame();
        else ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
    }

    void resize(PlatformState& platform)
    {
        if (!vulkan || platform.width <= 0 || platform.height <= 0) return;
        if (vulkan_presenter.width == platform.width && vulkan_presenter.height == platform.height) return;
        if (!vulkan_presenter.resize(platform.width,platform.height))
            milton_die_gracefully(loc(TXT_vulkan_failure));
        // SDL GPU updates the swapchain on the first present after resizing.
        platform.force_next_frame = true;
    }

    void compose(RenderBackend* canvas, bool visible)
    {
        ImGui::Render();
        SDL_GL_MakeCurrent(drawable,context);
        if (vulkan) {
            gpu_render_hud_picker(canvas);
            if (visible && !vulkan_presenter.compose(ImGui::GetDrawData()))
                milton_die_gracefully(loc(TXT_vulkan_failure));
        } else {
            PUSH_GRAPHICS_GROUP("ImGui");
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            POP_GRAPHICS_GROUP();
            gpu_render_hud_picker(canvas);
        }
    }

    void present(int interval)
    {
        if (interval != vsync) {
            if (vulkan) SDL_SetRenderVSync(vulkan_presenter.renderer,interval);
            else SDL_GL_SetSwapInterval(interval);
            vsync = interval;
        }
        if (vulkan) {
            if (!SDL_RenderPresent(vulkan_presenter.renderer)) milton_die_gracefully(loc(TXT_vulkan_failure));
        } else SDL_GL_SwapWindow(window);
    }
};
