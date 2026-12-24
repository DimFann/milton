#include "imgui_impl_sdlrenderer3.h"

struct VulkanPresenter {
    SDL_Renderer* renderer = nullptr;
    unsigned next_icon = 1;
    SDL_Texture* canvas = nullptr;
    // SDL may defer uploads to its next renderer submission. Keep those
    // writes separate from textures produced by compute command buffers.
    SDL_Texture* computed = nullptr;
    bool show_computed = false;
    std::unordered_map<unsigned, SDL_Texture*> icons;
    int width = 0, height = 0;

    bool open(SDL_Window* window)
    {
        if (!window) return false;
        renderer = mlt::create_renderer(window,mlt::GraphicsBackend::Vulkan);
        return renderer != nullptr;
    }

    void close()
    {
        icons.clear();
        if (renderer) SDL_DestroyRenderer(renderer);
        renderer = nullptr;
        next_icon = 1;
        canvas = computed = nullptr;
        show_computed = false;
        width = height = 0;
    }

    bool resize(int w, int h)
    {
        if (w == width && h == height && canvas) return true;
        SDL_SetRenderViewport(renderer,nullptr);
        if (computed) SDL_DestroyTexture(computed);
        computed = nullptr;
        show_computed = false;
        if (canvas) SDL_DestroyTexture(canvas);
        canvas = SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,w,h);
        if (!canvas || !SDL_SetTextureBlendMode(canvas,SDL_BLENDMODE_NONE)) return false;
        width = w;
        height = h;
        return true;
    }

    SDL_Texture* compute_target()
    {
        if (!computed) {
            computed = SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,width,height);
            if (computed) SDL_SetTextureBlendMode(computed,SDL_BLENDMODE_NONE);
        }
        return computed;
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
        if (!SDL_SetRenderDrawColor(renderer,0,0,0,255) || !SDL_RenderClear(renderer)) return false;
        if (!SDL_RenderTexture(renderer,show_computed ? computed : canvas,nullptr,nullptr)) return false;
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
