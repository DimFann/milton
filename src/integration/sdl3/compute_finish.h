#pragma once
#include "compute_pipelines.h"
#include <SDL3/SDL.h>
#include <cmath>
#include "canvas/clip_polygon.h"

namespace mlt {

// Resolve and warp share the same sampled-input, storage-output pipeline.
// All resources must be released before the host destroys its GPU device.
class ComputeFinish {
    SDL_GPUDevice* device = nullptr;
    SDL_GPUComputePipeline* pipeline = nullptr;
    bool borrowed=false;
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
        if (pipeline && !borrowed) SDL_ReleaseGPUComputePipeline(device,pipeline);
    }

    bool init(SDL_GPUDevice* gpu,const Uint8* code,size_t bytes,ComputePipelines* cache=nullptr) {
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
        borrowed=cache && cache->device==device;
        pipeline=borrowed ? cache->acquire(ComputePipelines::finish,info)
                          : SDL_CreateGPUComputePipeline(device,&info);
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
        SDL_GPUStorageTextureReadWriteBinding binding{dst,0,0,params.count>=0};
        SDL_GPUTextureSamplerBinding sample{src,sampler};
        SDL_PushGPUComputeUniformData(cmd,0,&params,sizeof(params));
        auto* pass = SDL_BeginGPUComputePass(cmd,&binding,1,nullptr,0);
        SDL_BindGPUComputePipeline(pass,pipeline);
        SDL_BindGPUComputeSamplers(pass,0,&sample,1);
        SDL_DispatchGPUCompute(pass,(w+7)/8,(h+7)/8,1);
        SDL_EndGPUComputePass(pass);
    }

    // One workgroup per disjoint span. Keep the scaled texture alive
    // between batches, including when the last batch is only partly full.
    void clip(SDL_GPUCommandBuffer* cmd,SDL_GPUTexture* src,SDL_GPUTexture* dst,const ExportClip& mask) {
        Params batch{};
        for (int c=0;c<4;++c) batch.radius[0][c]=mask.rgba[c]/255.f;
        for (size_t i=0;i<mask.spans.size();) {
            int count=0;
            while (count<32 && i<mask.spans.size()) {
                auto span=mask.spans[i++];
                auto& rect=batch.motion[count++];
                rect[0]=float(span.row);
                rect[1]=float(span.first);
                rect[2]=float(span.end);
            }
            batch.count=-1;
            dispatch(cmd,src,dst,count*8,8,batch);
        }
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
        // Initialize a new preview once. Subsequent batches only sample
        // and copy the union of the displaced footprints, including the
        // bilinear fringe. The shader still samples the full source.
        if (src!=dest) {
            auto* copy=SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureLocation from{src},to{dest};
            SDL_CopyGPUTextureToTexture(copy,&from,&to,width,height,1,false);
            SDL_EndGPUCopyPass(copy);
        }
        double left=width,top=height,right=0,bottom=0;
        for (int i=0;i<params.count;++i) {
            const auto& m=params.motion[i];
            double reach=params.radius[i][0]+std::hypot(double(m[2]),double(m[3]))+1;
            left=std::fmin(left,m[0]-reach);
            top=std::fmin(top,m[1]-reach);
            right=std::fmax(right,m[0]+reach);
            bottom=std::fmax(bottom,m[1]+reach);
        }
        if (right<=0 || bottom<=0 || left>=width || top>=height)
            return SDL_SubmitGPUCommandBuffer(cmd);
        Uint32 x=Uint32(std::fmax(left,0)),y=Uint32(std::fmax(top,0));
        Uint32 w=Uint32(std::fmin(std::ceil(right),width))-x;
        Uint32 h=Uint32(std::fmin(std::ceil(bottom),height))-y;
        Params local=params;
        local.reserved[0]=x;
        local.reserved[1]=y;
        dispatch(cmd,src,scratch,w,h,local);
        auto* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureLocation from{scratch}, to{dest};
        from.x=to.x=x;
        from.y=to.y=y;
        SDL_CopyGPUTextureToTexture(copy,&from,&to,w,h,1,false);
        SDL_EndGPUCopyPass(copy);
        return SDL_SubmitGPUCommandBuffer(cmd);
    }
};

} // namespace mlt
