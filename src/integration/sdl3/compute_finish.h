#pragma once
#include <SDL3/SDL.h>

namespace mlt {

// Resolve and warp share the same sampled-input, storage-output pipeline.
// All resources must be released before the host destroys its GPU device.
class ComputeFinish {
    SDL_GPUDevice* device = nullptr;
    SDL_GPUComputePipeline* pipeline = nullptr;
    SDL_GPUSampler* sampler = nullptr;
    SDL_GPUTexture* scratch = nullptr;
    Uint32 width = 0, height = 0;
public:
    struct Params {
        Sint32 count, dither, reserved[2];
        float motion[32][4];
        float radius[32][4];
    };
    ComputeFinish() = default;
    ComputeFinish(const ComputeFinish&) = delete;
    ComputeFinish& operator=(const ComputeFinish&) = delete;
    ~ComputeFinish() {
        if (scratch) SDL_ReleaseGPUTexture(device,scratch);
        if (sampler) SDL_ReleaseGPUSampler(device,sampler);
        if (pipeline) SDL_ReleaseGPUComputePipeline(device,pipeline);
    }

    bool init(SDL_GPUDevice* gpu,const Uint8* code,size_t bytes) {
        if (device) return pipeline && sampler;
        if (!gpu || !(SDL_GetGPUShaderFormats(gpu)&SDL_GPU_SHADERFORMAT_SPIRV)) return false;
        device = gpu;
        SDL_GPUComputePipelineCreateInfo info{};
        info.code = code;
        info.code_size = bytes;
        info.entrypoint = "main";
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        info.num_samplers = info.num_readwrite_storage_textures = info.num_uniform_buffers = 1;
        info.threadcount_x = info.threadcount_y = 8;
        info.threadcount_z = 1;
        pipeline = SDL_CreateGPUComputePipeline(device,&info);
        SDL_GPUSamplerCreateInfo desc{};
        desc.min_filter = desc.mag_filter = SDL_GPU_FILTER_LINEAR;
        desc.address_mode_u = desc.address_mode_v = desc.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sampler = SDL_CreateGPUSampler(device,&desc);
        return pipeline && sampler;
    }

    static SDL_GPUTexture* texture(SDL_Texture* t) {
        return t ? static_cast<SDL_GPUTexture*>(SDL_GetPointerProperty(SDL_GetTextureProperties(t),
            SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER,nullptr)) : nullptr;
    }

    void dispatch(SDL_GPUCommandBuffer* cmd,SDL_GPUTexture* src,SDL_GPUTexture* dst,
                  Uint32 w,Uint32 h,const Params& params) {
        SDL_GPUStorageTextureReadWriteBinding binding{dst,0,0,true};
        SDL_GPUTextureSamplerBinding sample{src,sampler};
        SDL_PushGPUComputeUniformData(cmd,0,&params,sizeof(params));
        auto* pass = SDL_BeginGPUComputePass(cmd,&binding,1,nullptr,0);
        SDL_BindGPUComputePipeline(pass,pipeline);
        SDL_BindGPUComputeSamplers(pass,0,&sample,1);
        SDL_DispatchGPUCompute(pass,(w+7)/8,(h+7)/8,1);
        SDL_EndGPUComputePass(pass);
    }

    bool warp(SDL_Texture* source,SDL_Texture* target,const Params& params) {
        auto* src = texture(source);
        auto* dest = texture(target);
        if (!pipeline || !sampler || !src || !dest || params.count<=0 || params.count>32
            || source->w!=target->w || source->h!=target->h || target->format!=SDL_PIXELFORMAT_RGBA32) return false;
        if (!scratch || width!=Uint32(target->w) || height!=Uint32(target->h)) {
            if (scratch) SDL_ReleaseGPUTexture(device,scratch);
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            info.usage = SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
            info.width = width = target->w;
            info.height = height = target->h;
            info.num_levels = info.layer_count_or_depth = 1;
            scratch = SDL_CreateGPUTexture(device,&info);
            if (!scratch) return false;
        }
        auto* cmd = SDL_AcquireGPUCommandBuffer(device);
        if (!cmd) return false;
        dispatch(cmd,src,scratch,width,height,params);
        auto* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureLocation from{scratch}, to{dest};
        SDL_CopyGPUTextureToTexture(copy,&from,&to,width,height,1,false);
        SDL_EndGPUCopyPass(copy);
        return SDL_SubmitGPUCommandBuffer(cmd);
    }
};

} // namespace mlt
