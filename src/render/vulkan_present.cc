#include "imgui_impl_sdlrenderer3.h"
#include "icons.gen.h"
#include "integration/sdl3/compute_pipelines.h"

struct VulkanPresenter {
    SDL_Renderer* renderer = nullptr;
    mlt::ComputePipelines pipelines;
    SDL_Thread* warmer=nullptr;
    bool warm_precision=false;
    void prewarm(bool precision);
    SDL_GPUShader* edge_shader = nullptr;
    SDL_GPURenderState* edge_state = nullptr;
    unsigned next_icon = 1;
    SDL_Texture* canvas = nullptr;
    // SDL may defer uploads to its next renderer submission. Keep those
    // writes separate from textures produced by compute command buffers.
    SDL_Texture* computed = nullptr;
    bool show_computed = false;
    bool waiting_for_canvas = false;
    SDL_Texture* opening = nullptr;
    SDL_Texture* logo = nullptr;
    SDL_Texture* warp = nullptr;
    SDL_Texture* moving = nullptr;
    bool show_warp = false;
    float fade = 0, progress = 0;
    SDL_FRect saved_rect{};
    SDL_FColor background{};
    struct Projection {
        SDL_Texture* texture;
        SDL_Vertex vertices[4];
        double scale_error=1;
        bool covers_screen=false;
    };
    std::vector<Projection> projections;

    SDL_Texture* current() const { return show_computed ? computed : canvas; }

    void cancel_opening()
    {
        if (opening) SDL_DestroyTexture(opening);
        opening = nullptr;
    }

    void begin_opening(v2i size,const u8* pixels)
    {
        cancel_opening();
        if (!pixels || size.w<=0 || size.h<=0) return;
        // The embedded preview is at most 512 pixels on its longest side.
        // Blur it once before upload, leaving the saved pixels untouched.
        std::vector<u8> temp(size_t(size.w)*size.h*4), blurred(temp.size());
        for (int axis=0;axis<2;++axis) {
            auto* src = axis ? temp.data() : pixels;
            auto* dst = axis ? blurred.data() : temp.data();
            for (int y=0;y<size.h;++y) for (int x=0;x<size.w;++x) {
                int i = 4*(y*size.w+x);
                int step = axis ? size.w*4 : 4;
                int lo = (axis ? y : x) ? i-step : i;
                int hi = (axis ? y+1<size.h : x+1<size.w) ? i+step : i;
                for (int c=0;c<4;++c) dst[i+c] = (src[lo+c]+2*src[i+c]+src[hi+c]+2)/4;
            }
        }
        opening = SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,size.w,size.h);
        if (!opening || !SDL_UpdateTexture(opening,nullptr,blurred.data(),size.w*4)
            || !SDL_SetTextureBlendMode(opening,SDL_BLENDMODE_BLEND)) {
            cancel_opening();
            return;
        }
    }

    std::vector<u8> mark, colored;
    void prepare_logo(int w,int h,const u8* pixels)
    {
        logo = SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,w,h);
        if (!logo) return;
        SDL_SetTextureBlendMode(logo,SDL_BLENDMODE_BLEND);
        mark.assign(pixels,pixels+size_t(w)*h*4);
        colored = mark;
    }

    void overlay_opening()
    {
        float alpha = 1-fade;
        SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColorFloat(renderer,background.r,background.g,background.b,alpha);
        SDL_RenderFillRect(renderer,nullptr);
        SDL_SetTextureAlphaModFloat(opening,alpha);
        SDL_RenderTexture(renderer,opening,nullptr,&saved_rect);
        if (logo) {
            float side = clamp(min(width,height)*0.085f,52.f,112.f);
            // Keep the progress mark legible on both light and dark images.
            SDL_SetRenderDrawColorFloat(renderer,0.065f,0.082f,0.105f,0.88f*alpha);
            float radius = side*0.6f;
            for (int y=-int(radius);y<=int(radius);++y) {
                float dx = sqrtf(radius*radius-y*y);
                SDL_FRect row{width*0.5f-dx,height*0.5f+y,2*dx,1};
                SDL_RenderFillRect(renderer,&row);
            }
            SDL_FRect bounds{(width-side)/2,(height-side)/2,side,side};
            for (size_t i=0;i<colored.size();i+=4) {
                if (!mark[i+3]) continue;
                bool lit = mark[i] <= progress*255;
                colored[i] = lit ? 89 : 97;
                colored[i+1] = lit ? 219 : 107;
                colored[i+2] = lit ? 255 : 117;
            }
            SDL_UpdateTexture(logo,nullptr,colored.data(),logo->w*4);
            SDL_SetTextureAlphaModFloat(logo,alpha);
            SDL_RenderTexture(renderer,logo,nullptr,&bounds);
        }
        SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_NONE);
    }

    std::unordered_map<unsigned, SDL_Texture*> icons;
    int width = 0, height = 0;

    SDL_GPUDevice* device() const
    {
        return static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer),
            SDL_PROP_RENDERER_GPU_DEVICE_POINTER,nullptr));
    }

    bool open(SDL_Window* window)
    {
        if (!window) return false;
        renderer = mlt::create_renderer(window,mlt::GraphicsBackend::Vulkan);
        if (!renderer) return false;
        pipelines.device=device();
        SDL_GPUShaderCreateInfo shader{};
        shader.code=g_compute_present_spv;
        shader.code_size=sizeof(g_compute_present_spv);
        shader.entrypoint="main";
        shader.format=SDL_GPU_SHADERFORMAT_SPIRV;
        shader.stage=SDL_GPU_SHADERSTAGE_FRAGMENT;
        shader.num_samplers=1;
        edge_shader=SDL_CreateGPUShader(device(),&shader);
        SDL_GPURenderStateCreateInfo state{};
        state.fragment_shader=edge_shader;
        if (edge_shader) edge_state=SDL_CreateGPURenderState(renderer,&state);
        if (edge_state) return true;
        close();
        return false;
    }

    void close()
    {
        if (warmer) SDL_WaitThread(warmer,nullptr);
        warmer=nullptr;
        pipelines.release();
        icons.clear();
        projections.clear();
        opening = logo = warp = moving = nullptr;
        show_warp = false;
        if (edge_state) SDL_DestroyGPURenderState(edge_state);
        if (edge_shader) SDL_ReleaseGPUShader(device(),edge_shader);
        edge_state=nullptr;
        edge_shader=nullptr;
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
        projections.clear();
        if (moving) SDL_DestroyTexture(moving);
        moving=nullptr;
        if (warp) SDL_DestroyTexture(warp);
        warp = nullptr;
        show_warp = false;
        if (computed) SDL_DestroyTexture(computed);
        computed = nullptr;
        show_computed = false;
        if (canvas) SDL_DestroyTexture(canvas);
        canvas = SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,w,h);
        if (!canvas || !SDL_SetTextureBlendMode(canvas,SDL_BLENDMODE_NONE)) return false;
        waiting_for_canvas=false;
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

    bool draw_artwork()
    {
        if (!SDL_SetRenderDrawColor(renderer,0,0,0,255) || !SDL_RenderClear(renderer)) return false;
        if (waiting_for_canvas) {
            SDL_SetRenderDrawColorFloat(renderer,background.r,background.g,background.b,1);
            return SDL_RenderClear(renderer);
        }
        if (!projections.empty()) {
            SDL_SetRenderDrawColorFloat(renderer,background.r,background.g,background.b,1);
            SDL_RenderClear(renderer);
            const int indices[] = {0,1,2,0,2,3};
            for (const auto& projection : projections)
                if (!SDL_RenderGeometry(renderer,projection.texture,projection.vertices,4,indices,6)) return false;
        } else if ((!opening || fade>0) && !SDL_RenderTexture(renderer,show_warp ? warp : current(),nullptr,nullptr))
            return false;
        if (moving && projections.empty() && !opening && !SDL_RenderTexture(renderer,moving,nullptr,nullptr))
            return false;
        return true;
    }

    bool draw_canvas()
    {
        // Filter only the final textured draws. Keep history, cached
        // projections and eyedropper samples free of repeated filtering.
        if (!SDL_SetGPURenderState(renderer,edge_state)) return false;
        bool ok=draw_artwork();
        if (!SDL_SetGPURenderState(renderer,nullptr) || !ok) return false;
        if (opening) overlay_opening();
        return true;
    }

    bool compose(ImDrawData* ui, bool include_canvas=true)
    {
        if (include_canvas && !draw_canvas()) return false;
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
