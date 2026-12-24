#include "imgui_impl_sdlrenderer3.h"

// Milton's OpenGL canvas worker and shader passes share a hidden drawable.
// SDL's GPU renderer owns the visible Vulkan window, UI textures and swapchain.
struct VulkanPresenter {
    SDL_Renderer* renderer = nullptr;
    SDL_Window* drawable = nullptr;
    SDL_Texture* canvas = nullptr;
    std::unordered_map<unsigned, SDL_Texture*> icons;
    int width = 0, height = 0;

    bool open(SDL_Window* window, int w, int h)
    {
        if (!window) return false;
        SDL_SetHint(SDL_HINT_GPU_DRIVER,"vulkan");
        renderer = SDL_CreateRenderer(window,"gpu");
        if (!renderer) return false;
        auto* device = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(
            SDL_GetRendererProperties(renderer),SDL_PROP_RENDERER_GPU_DEVICE_POINTER,nullptr));
        if (!device || strcmp(SDL_GetGPUDeviceDriver(device),"vulkan"))
            return SDL_SetError("Vulkan device unavailable");
        drawable = SDL_CreateWindow("Milton canvas",w,h,SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        return drawable != nullptr;
    }

    void close()
    {
        icons.clear();
        if (renderer) SDL_DestroyRenderer(renderer);
        if (drawable) SDL_DestroyWindow(drawable);
        renderer = nullptr;
        drawable = nullptr;
        canvas = nullptr;
        width = height = 0;
    }

    bool resize(int w, int h)
    {
        if (w == width && h == height && canvas) return true;
        if (!SDL_SetWindowSize(drawable,w,h) || !SDL_SyncWindow(drawable)) return false;
        // GLX defers allocating a larger default framebuffer until swap.
        if (!SDL_GL_SwapWindow(drawable)) return false;
        SDL_SetRenderViewport(renderer,nullptr);
        if (canvas) SDL_DestroyTexture(canvas);
        canvas = SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,w,h);
        if (!canvas || !SDL_SetTextureBlendMode(canvas,SDL_BLENDMODE_NONE)) return false;
        width = w;
        height = h;
        return true;
    }

    void upload(unsigned id, const void* pixels, int w, int h)
    {
        if (!renderer) return;
        auto& texture = icons[id];
        if (texture && (texture->w != w || texture->h != h)) {
            SDL_DestroyTexture(texture);
            texture = nullptr;
        }
        if (!texture) texture = SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,w,h);
        if (texture) {
            SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_BLEND);
            SDL_UpdateTexture(texture,nullptr,pixels,w*4);
        }
    }

    void forget(unsigned id)
    {
        auto it = icons.find(id);
        if (it != icons.end()) {
            SDL_DestroyTexture(it->second);
            icons.erase(it);
        }
    }

    bool compose(ImDrawData* ui)
    {
        void* pixels = nullptr;
        int pitch = 0;
        if (!SDL_LockTexture(canvas,nullptr,&pixels,&pitch)) return false;
        GLint row = 0;
        glGetIntegerv(GL_PACK_ROW_LENGTH,&row);
        glPixelStorei(GL_PACK_ROW_LENGTH,pitch/4);
        glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
        glPixelStorei(GL_PACK_ROW_LENGTH,row);
        SDL_UnlockTexture(canvas);
        if (!SDL_SetRenderDrawColor(renderer,0,0,0,255) || !SDL_RenderClear(renderer)) return false;
        if (!SDL_RenderTextureRotated(renderer,canvas,nullptr,nullptr,0,nullptr,SDL_FLIP_VERTICAL)) return false;
        ImGui_ImplSDLRenderer3_RenderDrawData(ui,renderer);
        return true;
    }
};

static VulkanPresenter vulkan_presenter;

static ImTextureID gui_texture_id(unsigned gl_id)
{
    if (!vulkan_presenter.renderer) return ImTextureID(gl_id);
    auto it = vulkan_presenter.icons.find(gl_id);
    return it == vulkan_presenter.icons.end() ? ImTextureID{} : ImTextureID(intptr_t(it->second));
}
