// OpenGL context attributes and version checks from upstream src/sdl_milton.cc.
// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#include "imgui_impl_sdl3.h"
#include "imgui_impl_opengl3.h"

struct EditorPresentation {
    SDL_Window* window = nullptr;
    SDL_Window* drawable = nullptr;
    SDL_GLContext context = nullptr;
    bool vulkan = false;
    int vsync = -1;

#if USE_GL_3_2
    static constexpr int gl_version_major = 3;
    static constexpr int gl_version_minor = 2;
#else
    static constexpr int gl_version_major = 2;
    static constexpr int gl_version_minor = 1;
#endif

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
        if (!vulkan) {
            SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
            SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, gl_version_major);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, gl_version_minor);
            SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, true);
            #if USE_GL_3_2
                SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            #endif
            #if MILTON_DEBUG
                SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
            #endif
        }
        window = SDL_CreateWindow("Milton",width,height,flags | mlt::window_flags(backend));
        if (!window) return TXT_fatal_window_create;
        if (vulkan) {
            if (!vulkan_presenter.open(window) || !vulkan_presenter.resize(width,height))
                return TXT_vulkan_failure;
        } else {
            drawable = window;
            context = SDL_GL_CreateContext(drawable);
            if (!context) return TXT_fatal_gl_context;
            if (!gl::load()) return TXT_fatal_gl_load;
            int actual_major = 0;
            int actual_minor = 0;
            glGetIntegerv(GL_MAJOR_VERSION, &actual_major);
            glGetIntegerv(GL_MINOR_VERSION, &actual_minor);
            if ( !(actual_major == 0 && actual_minor == 0)
                 && (actual_major < gl_version_major
                     || (actual_major == gl_version_major && actual_minor < gl_version_minor)) ) {
                return TXT_fatal_gl_version;
            }
            milton_log("Created OpenGL context with version %s\n", glGetString(GL_VERSION));
            milton_log("    and GLSL %s\n", glGetString(GL_SHADING_LANGUAGE_VERSION));
        }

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
        if (!vulkan) SDL_GL_SetSwapInterval(1);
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

    // A null canvas presents only the opaque progress UI.
    void compose(RenderBackend* canvas, bool visible)
    {
        ImGui::Render();
        if (vulkan) {
            if (visible && !vulkan_presenter.compose(ImGui::GetDrawData(),canvas!=nullptr))
                milton_die_gracefully(loc(TXT_vulkan_failure));
        } else {
            SDL_GL_MakeCurrent(drawable,context);
            // Tile readback leaves an offscreen framebuffer bound. Always draw
            // the window UI to the back buffer that present() will swap.
            glBindFramebufferEXT(GL_FRAMEBUFFER,0);
            PUSH_GRAPHICS_GROUP("ImGui");
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            POP_GRAPHICS_GROUP();
            if (canvas) gpu_render_hud_picker(canvas);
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
