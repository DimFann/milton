#pragma once

#include "canvas/raster.h"
#include "compute_finish.h"
#include <SDL3/SDL.h>
#include <cstring>

namespace mlt {

// Vulkan compute rasterizer for SDL's GPU renderer. The caller supplies the
// compiled canvas.comp shader, renderer-owned RGBA32 output and snapshot.
// False requests CPU fallback, including for filters needing neighborhood reads.
class ComputeCanvas {
    using Word = std::uint32_t;
    SDL_GPUDevice* device = nullptr;
    SDL_GPUComputePipeline* pipeline = nullptr;
    SDL_GPUTexture* output = nullptr;
    SDL_GPUTexture* precise = nullptr;
    ComputeFinish* resolve = nullptr;
    SDL_GPUBuffer* storage = nullptr;
    SDL_GPUTransferBuffer* staging = nullptr;
    Word capacity = 0, width = 0, height = 0;
    bool attempted = false;

    static Word bits(float f) {
        Word value;
        std::memcpy(&value,&f,sizeof(value));
        return value;
    }

    struct Bin {
        std::vector<Word> words;
        Word last = 0, count = 0;
    };

    static bool encode(const Snapshot& snapshot, const Viewport& view, int w, int h,
                       Word background, std::vector<Word>& data)
    {
        // Offsets are word indices. Each bin references shared brush and dab
        // records, so a large brush crossing many bins stores its geometry once.
        constexpr Word limit = 16*1024*1024;
        const int cols = (w+31)/32, rows = (h+31)/32;
        std::vector<Bin> bins(cols*rows);
        data.resize(2+bins.size());
        data[0] = background;
        size_t commands = 0;
        for (const auto& layer : snapshot.scene->layers) {
            if (layer.depth>=8 || layer.blur || !layer.extra_blurs.empty()) return false;
            if (layer.visible && layer.opacity) for (const auto& ref : snapshot.scene->strokes) {
                if (ref->layer!=layer.id) continue;
                const auto& b = ref->brush;
                if (!ref->masks.empty() || (b.mode!=PaintMode::paint && b.mode!=PaintMode::erase)) return false;
                const Word brush = Word(data.size());
                const Word flags = (b.tip==Tip::rectangle ? 1u : 0u) | (b.mode==PaintMode::erase ? 2u : 0u)
                                 | (b.preserve_opacity ? 4u : 0u);
                data.insert(data.end(),{10+layer.depth,b.rgba,flags,bits(b.hardness),bits(b.corner)});
                if (!sample_stroke(*ref,view,w,h,[&](const Dab& d) {
                    float margin = d.radius*1.5f+1;
                    auto bound = [](float v,int edge) { return int(std::fmax(0.f,std::fmin(float(edge),v)))/32; };
                    int left = bound(d.x-margin,w-1), right = bound(d.x+margin,w-1);
                    int top = bound(d.y-margin,h-1), bottom = bound(d.y+margin,h-1);
                    Word index = Word(data.size());
                    float aspect = d.tip==Tip::rectangle ? b.aspect : d.aspect;
                    data.insert(data.end(),{bits(d.x),bits(d.y),bits(d.radius),bits(aspect),
                                            bits(std::cos(d.angle)),bits(std::sin(d.angle)),bits(d.opacity)});
                    for (int y=top;y<=bottom;++y) for (int x=left;x<=right;++x) {
                        auto& bin = bins[y*cols+x];
                        if (bin.last!=brush) {
                            bin.last = brush;
                            bin.words.push_back(brush);
                            bin.count = Word(bin.words.size());
                            bin.words.push_back(0);
                            commands += 2;
                        }
                        ++bin.words[bin.count];
                        bin.words.push_back(index);
                        if (++commands+data.size()>limit || bin.words.size()>16384) return false;
                    }
                    return true;
                })) return false;
            }
            const Word finish = Word(data.size());
            data.insert(data.end(),{1+layer.depth,bits(layer.visible ? layer.opacity : 0.f)});
            commands += bins.size();
            if (commands+data.size()>limit) return false;
            for (auto& bin : bins) bin.words.push_back(finish);
        }
        data.reserve(data.size()+commands);
        for (size_t i=0;i<bins.size();++i) {
            data[i+1] = Word(data.size());
            data.insert(data.end(),bins[i].words.begin(),bins[i].words.end());
        }
        data[1+bins.size()] = Word(data.size());
        return true;
    }

    bool allocate(Word w, Word h, Word bytes)
    {
        if (!output || w!=width || h!=height) {
            if (output) SDL_ReleaseGPUTexture(device,output);
            if (precise) SDL_ReleaseGPUTexture(device,precise);
            precise = nullptr;
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            info.usage = SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
            info.width = width = w;
            info.height = height = h;
            info.num_levels = info.layer_count_or_depth = 1;
            output = SDL_CreateGPUTexture(device,&info);
            if (output && resolve) {
                info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
                info.usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
                precise = SDL_CreateGPUTexture(device,&info);
            }
        }
        if (!output || (resolve && !precise)) return false;
        if (capacity < bytes) {
            if (storage) SDL_ReleaseGPUBuffer(device,storage);
            if (staging) SDL_ReleaseGPUTransferBuffer(device,staging);
            capacity = 0;
            Word size = 4096;
            while (size<bytes) size *= 2;
            SDL_GPUBufferCreateInfo b{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,size};
            SDL_GPUTransferBufferCreateInfo t{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,size};
            storage = SDL_CreateGPUBuffer(device,&b);
            staging = SDL_CreateGPUTransferBuffer(device,&t);
            if (!storage || !staging) return false;
            capacity = size;
        }
        return true;
    }

public:
    ComputeCanvas() = default;
    ComputeCanvas(const ComputeCanvas&) = delete;
    ComputeCanvas& operator=(const ComputeCanvas&) = delete;
    ~ComputeCanvas() {
        if (precise) SDL_ReleaseGPUTexture(device,precise);
        if (output) SDL_ReleaseGPUTexture(device,output);
        if (storage) SDL_ReleaseGPUBuffer(device,storage);
        if (staging) SDL_ReleaseGPUTransferBuffer(device,staging);
        if (pipeline) SDL_ReleaseGPUComputePipeline(device,pipeline);
    }

    // The optional resolve pass consumes a matching rgba16f canvas shader.
    bool init(SDL_Renderer* renderer, const Uint8* code, size_t bytes, ComputeFinish* finish = nullptr) {
        if (attempted) return pipeline!=nullptr;
        attempted = true;
        resolve = finish;
        device = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer),
            SDL_PROP_RENDERER_GPU_DEVICE_POINTER,nullptr));
        if (!device || !(SDL_GetGPUShaderFormats(device)&SDL_GPU_SHADERFORMAT_SPIRV)) return false;
        SDL_GPUComputePipelineCreateInfo info{};
        info.code = code;
        info.code_size = bytes;
        info.entrypoint = "main";
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        info.num_readonly_storage_buffers = info.num_readwrite_storage_textures = 1;
        info.threadcount_x = info.threadcount_y = 8;
        info.threadcount_z = 1;
        pipeline = SDL_CreateGPUComputePipeline(device,&info);
        return pipeline!=nullptr;
    }

    bool draw(SDL_Texture* target, const Snapshot& scene, const Viewport& view, Word background) {
        if (!pipeline || !target || target->format!=SDL_PIXELFORMAT_RGBA32 || !scene.scene
            || Word(target->w)*std::uint64_t(target->h)>(1ull<<26)) return false;
        auto* dest = static_cast<SDL_GPUTexture*>(SDL_GetPointerProperty(SDL_GetTextureProperties(target),
            SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER,nullptr));
        std::vector<Word> data;
        if (!dest || !encode(scene,view,target->w,target->h,background,data)) return false;
        Word bytes = Word(data.size()*sizeof(Word));
        if (!allocate(target->w,target->h,bytes)) return false;
        auto* ptr = SDL_MapGPUTransferBuffer(device,staging,true);
        if (!ptr) return false;
        std::memcpy(ptr,data.data(),bytes);
        SDL_UnmapGPUTransferBuffer(device,staging);
        auto* cmd = SDL_AcquireGPUCommandBuffer(device);
        if (!cmd) return false;
        auto* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation src{staging,0};
        SDL_GPUBufferRegion dst{storage,0,bytes};
        SDL_UploadToGPUBuffer(copy,&src,&dst,true);
        SDL_EndGPUCopyPass(copy);
        SDL_GPUStorageTextureReadWriteBinding binding{resolve ? precise : output,0,0,true};
        auto* pass = SDL_BeginGPUComputePass(cmd,&binding,1,nullptr,0);
        SDL_BindGPUComputePipeline(pass,pipeline);
        SDL_BindGPUComputeStorageBuffers(pass,0,&storage,1);
        SDL_DispatchGPUCompute(pass,(width+7)/8,(height+7)/8,1);
        SDL_EndGPUComputePass(pass);
        if (resolve) {
            ComputeFinish::Params params{};
            params.dither = 1;
            resolve->dispatch(cmd,precise,output,width,height,params);
        }
        copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureLocation from{output}, to{dest};
        SDL_CopyGPUTextureToTexture(copy,&from,&to,width,height,1,false);
        SDL_EndGPUCopyPass(copy);
        return SDL_SubmitGPUCommandBuffer(cmd);
    }

    // Read back only for sampling and saved previews, never for presentation.
    bool read(void* pixels, SDL_Texture* cached = nullptr) const {
        auto* source = cached ? ComputeFinish::texture(cached) : output;
        if (!source || !pixels || (cached && (cached->w!=int(width) || cached->h!=int(height)))) return false;
        SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,width*height*4};
        auto* buffer = SDL_CreateGPUTransferBuffer(device,&info);
        if (!buffer) return false;
        auto* cmd = SDL_AcquireGPUCommandBuffer(device);
        bool ok = false;
        if (cmd) {
            auto* copy = SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureRegion region{};
            region.texture = source;
            region.w = width;
            region.h = height;
            region.d = 1;
            SDL_GPUTextureTransferInfo dst{buffer};
            SDL_DownloadFromGPUTexture(copy,&region,&dst);
            SDL_EndGPUCopyPass(copy);
            auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
            if (fence && SDL_WaitForGPUFences(device,true,&fence,1)) {
                if (auto* ptr = SDL_MapGPUTransferBuffer(device,buffer,false)) {
                    std::memcpy(pixels,ptr,info.size);
                    SDL_UnmapGPUTransferBuffer(device,buffer);
                    ok = true;
                }
            }
            if (fence) SDL_ReleaseGPUFence(device,fence);
        }
        SDL_ReleaseGPUTransferBuffer(device,buffer);
        return ok;
    }
};

} // namespace mlt
