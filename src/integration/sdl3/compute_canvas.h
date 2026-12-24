#pragma once

#include "canvas/raster.h"
#include "compute_finish.h"
#include <SDL3/SDL.h>
#include <cstring>

namespace mlt {

// Vulkan compute rasterizer for SDL's GPU renderer. The caller supplies the
// compiled canvas.comp shader, renderer-owned RGBA32 output and snapshot.
// False requests CPU fallback when the view exceeds device or command limits.
class ComputeCanvas {
    using Word = std::uint32_t;
    SDL_GPUDevice* device = nullptr;
    SDL_GPUComputePipeline* pipeline = nullptr;
    SDL_GPUTexture* output = nullptr;
    SDL_GPUTexture* precise = nullptr;
    ComputeFinish* resolve = nullptr;
    SDL_GPUBuffer* scratch = nullptr;
    Word scratch_bytes = 0;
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
                       Word background, std::vector<Word>& data, Word& filters, bool& spectral)
    {
        // Offsets are word indices. Each bin references shared brush and dab
        // records, so a large brush crossing many bins stores its geometry once.
        constexpr Word limit = 16*1024*1024;
        const int cols = (w+31)/32, rows = (h+31)/32;
        std::vector<Bin> bins(cols*rows);
        // Work in canvas units relative to the camera, normalized to pixels.
        // Pigment tables come from the same source as the CPU implementation.
        data = {background,bits(float(view.anchor.x)),bits(float(view.anchor.y)),
                bits(float(std::cos(view.rotation))),bits(float(std::sin(view.rotation))),
                bits(float(view.units_per_pixel)),bits(view.mirrored ? -1.f : 1.f)};
        for (auto& row : pigment::basis) for (float v : row) data.push_back(bits(v));
        for (auto& row : pigment::match) for (float v : row) data.push_back(bits(v));
        constexpr Word header = 77;
        data.resize(header+1+bins.size());
        size_t commands = 0;
        for (const auto& layer : snapshot.scene->layers) {
            if (layer.depth>=8) return false;
            if (layer.visible && layer.opacity) for (const auto& ref : snapshot.scene->strokes) {
                if (ref->layer!=layer.id) continue;
                const auto& b = ref->brush;
                const bool filter = b.mode==PaintMode::blur || b.mode==PaintMode::spectral_blur
                                 || b.mode==PaintMode::smooth_opacity;
                const Word brush = Word(data.size());
                const Word flags = (b.tip==Tip::rectangle ? 1u : 0u) | (b.mode==PaintMode::erase ? 2u : 0u)
                                 | (b.preserve_opacity ? 4u : 0u) | (b.mode==PaintMode::fill ? 8u : 0u)
                                 | (b.mode==PaintMode::cut ? 16u : 0u) | (filter ? 32u : 0u)
                                 | (b.mode==PaintMode::spectral_blur ? 64u : 0u)
                                 | (b.mode==PaintMode::smooth_opacity ? 128u : 0u);
                data.insert(data.end(),{10+layer.depth,b.rgba,flags,bits(b.hardness),bits(b.corner),
                                        Word(composite::kernel(b.radius,view)),Word(ref->masks.size())});
                for (auto& mask : ref->masks) {
                    if (mask.points.size()<3 || mask.points.size()>16384) return false;
                    data.push_back(Word(mask.points.size()));
                    data.push_back(mask.inverted);
                    for (auto p : mask.points) {
                        double x = distance_axis(p.x,view.center.x)/view.units_per_pixel;
                        double y = distance_axis(p.y,view.center.y)/view.units_per_pixel;
                        if (std::abs(x)>8388608 || std::abs(y)>8388608) return false;
                        data.insert(data.end(),{bits(float(x)),bits(float(y))});
                    }
                }
                if (commands+data.size()>limit) return false;
                if (b.mode==PaintMode::fill) {
                    for (auto& bin : bins) bin.words.insert(bin.words.end(),{brush,0});
                    commands += bins.size()*2;
                    continue;
                }
                auto before = commands;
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
                if (filter && commands!=before) {
                    // All bins stop at the same filter, even outside its mask.
                    for (auto& bin : bins) if (bin.last!=brush) {
                        bin.words.insert(bin.words.end(),{brush,0});
                        commands += 2;
                    }
                    if (b.mode==PaintMode::spectral_blur) spectral = true;
                    ++filters;
                }
            }
            auto blur = [&](std::int64_t radius) {
                Word op = Word(data.size());
                data.insert(data.end(),{10+layer.depth,255,8|32,0,0,Word(composite::kernel(radius,view)),0});
                for (auto& bin : bins) bin.words.insert(bin.words.end(),{op,0});
                commands += bins.size()*2;
                ++filters;
            };
            if (layer.visible && layer.opacity) {
                if (layer.blur) blur(layer.blur);
                for (auto radius : layer.extra_blurs) blur(radius);
            }
            const Word finish = Word(data.size());
            data.insert(data.end(),{1+layer.depth,bits(layer.visible ? layer.opacity : 0.f)});
            commands += bins.size();
            if (filters>256 || commands+data.size()>limit) return false;
            for (auto& bin : bins) bin.words.push_back(finish);
        }
        data.reserve(data.size()+commands);
        for (size_t i=0;i<bins.size();++i) {
            data[header+i] = Word(data.size());
            data.insert(data.end(),bins[i].words.begin(),bins[i].words.end());
        }
        data[header+bins.size()] = Word(data.size());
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
            info.usage = SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_TEXTUREUSAGE_SAMPLER;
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
        if (scratch) SDL_ReleaseGPUBuffer(device,scratch);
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
        info.num_uniform_buffers = info.num_readwrite_storage_buffers = 1;
        info.num_readonly_storage_buffers = info.num_readwrite_storage_textures = 1;
        info.threadcount_x = info.threadcount_y = 8;
        info.threadcount_z = 1;
        pipeline = SDL_CreateGPUComputePipeline(device,&info);
        return pipeline!=nullptr;
    }

private:
    struct Tile {
        int w,h,left,top,pad,levels,phase = 0,reserved = 0;
    };
    Frame previous;
    Word previous_bg = 0;

    bool dispatch(Tile tile, const Snapshot& scene, const Viewport& view, Word background) {
        std::vector<Word> data;
        Word filters = 0;
        bool spectral = false;
        if (!encode(scene,view,tile.w,tile.h,background,data,filters,spectral)) return false;
        Word bytes = Word(data.size()*sizeof(Word));
        if (!allocate(width,height,bytes)) return false;
        Word required = filters ? Word(tile.w*tile.h*(tile.levels+(spectral ? 7 : 2))*16) : 16;
        if (scratch_bytes<required) {
            if (scratch) SDL_ReleaseGPUBuffer(device,scratch);
            SDL_GPUBufferCreateInfo b{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,required};
            scratch = SDL_CreateGPUBuffer(device,&b);
            scratch_bytes = scratch ? required : 0;
            if (!scratch) return false;
        }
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
        SDL_GPUStorageTextureReadWriteBinding binding{resolve ? precise : output,0,0,false};
        SDL_GPUStorageBufferReadWriteBinding work{scratch,false};
        // Each filter suspends the stream, gathers horizontal sums, then
        // applies the vertical pass before continuing the remaining commands.
        for (Word i=0;i<=filters*2;++i) {
            tile.phase = i==0 ? 0 : (i%2 ? 1 : 2);
            SDL_PushGPUComputeUniformData(cmd,0,&tile,sizeof(tile));
            auto* pass = SDL_BeginGPUComputePass(cmd,&binding,1,&work,1);
            SDL_BindGPUComputePipeline(pass,pipeline);
            SDL_BindGPUComputeStorageBuffers(pass,0,&storage,1);
            SDL_DispatchGPUCompute(pass,(tile.w+7)/8,(tile.h+7)/8,1);
            SDL_EndGPUComputePass(pass);
        }
        return SDL_SubmitGPUCommandBuffer(cmd);
    }

    bool rasterize(const Snapshot& scene,const Viewport& view,Word background,int w,int h) {
        if (!pipeline || !scene.scene || view.units_per_pixel<=0 || w<=0 || h<=0
            || Word(w)*std::uint64_t(h)>(1ull<<26)) return false;
        int levels = 2;
        for (auto& layer : scene.scene->layers) {
            if (layer.depth>=8) return false;
            if (int(layer.depth)+2>levels) levels = int(layer.depth)+2;
        }
        Bounds dirty{};
        bool reuse = previous.source.scene && previous_bg==background && previous.same_view(view,w,h)
            && raster::changes(*previous.source.scene,*scene.scene,dirty);
        previous = {}; // A partial submission must never become a cache hit.
        if (!allocate(w,h,4)) return false;
        int pad = raster::padding(*scene.scene,view);
        // Bound the largest scratch buffer to 121 MiB including eight
        // levels of groups, the destination and spectral intermediates.
        int side = pad>1 ? 704-2*pad : 1024;
        for (int y=0;y<h;y+=side) for (int x=0;x<w;x+=side) {
            Tile tile{(w-x<side?w-x:side)+2*pad,(h-y<side?h-y:side)+2*pad,x,y,pad,levels};
            Viewport local = view;
            if (!translate(view.anchor.x,pad-x,local.anchor.x) || !translate(view.anchor.y,pad-y,local.anchor.y))
                return false;
            Bounds region{};
            for (Point corner : {Point{-2,-2},Point{tile.w+2,-2},Point{-2,tile.h+2},Point{tile.w+2,tile.h+2}}) {
                Point point;
                if (!local.to_canvas(corner,point)) return false;
                if (corner.x==-2 && corner.y==-2) region={point,point};
                else region.extend(point);
            }
            if (reuse && !region.overlaps(dirty)) continue;
            if (!dispatch(tile,scene,local,background)) return false;
        }
        previous = {w,h,{},scene,view};
        previous_bg = background;
        return true;
    }

    void resolve_color(SDL_GPUCommandBuffer* cmd) {
        if (resolve) {
            ComputeFinish::Params params{};
            params.dither = 1;
            resolve->dispatch(cmd,precise,output,width,height,params);
        }
    }

public:
    bool draw(SDL_Texture* target, const Snapshot& scene, const Viewport& view, Word background) {
        auto* dest = ComputeFinish::texture(target);
        if (!dest || target->format!=SDL_PIXELFORMAT_RGBA32
            || !rasterize(scene,view,background,target->w,target->h)) return false;
        auto* cmd = SDL_AcquireGPUCommandBuffer(device);
        if (!cmd) return false;
        resolve_color(cmd);
        auto* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureLocation from{output}, to{dest};
        SDL_CopyGPUTextureToTexture(copy,&from,&to,width,height,1,false);
        SDL_EndGPUCopyPass(copy);
        return SDL_SubmitGPUCommandBuffer(cmd);
    }

    // Offscreen renders have independent state. Only the final resolution
    // crosses the GPU/CPU boundary, even for fractional crops.
    bool export_pixels(void* pixels,const Snapshot& scene,const Viewport& view,Word background,
                       int w,int h,ComputeFinish* scaler=nullptr,int out_w=0,int out_h=0,
                       double crop_w=0,double crop_h=0) {
        if (!pixels || !rasterize(scene,view,background,w,h)) return false;
        SDL_GPUTexture* scaled = nullptr;
        if (scaler) {
            if (out_w<=0 || out_h<=0 || std::uint64_t(out_w)*out_h>(1ull<<26)) return false;
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            info.usage = SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
            info.width = out_w;
            info.height = out_h;
            info.num_levels = info.layer_count_or_depth = 1;
            scaled = SDL_CreateGPUTexture(device,&info);
            if (!scaled) return false;
        }
        bool ok = false;
        if (auto* cmd = SDL_AcquireGPUCommandBuffer(device)) {
            resolve_color(cmd);
            if (scaled) {
                ComputeFinish::Params params{};
                params.reserved[0] = 1;
                params.motion[0][0] = float(crop_w/w);
                params.motion[0][1] = float(crop_h/h);
                scaler->dispatch(cmd,output,scaled,out_w,out_h,params);
            }
            ok = SDL_SubmitGPUCommandBuffer(cmd) && (scaled ? download(pixels,scaled,out_w,out_h)
                                                           : download(pixels,output,width,height));
        }
        if (scaled) SDL_ReleaseGPUTexture(device,scaled);
        return ok;
    }

    bool read(void* pixels, SDL_Texture* cached = nullptr) const {
        auto* source = cached ? ComputeFinish::texture(cached) : output;
        if (!source || !pixels || (cached && (cached->w!=int(width) || cached->h!=int(height)))) return false;
        return download(pixels,source,width,height);
    }

private:
    bool download(void* pixels,SDL_GPUTexture* source,Word width,Word height) const {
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
