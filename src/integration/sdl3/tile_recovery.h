#pragma once

#include "canvas/raster.h"
#include <SDL3/SDL.h>
#include <cstring>

namespace mlt {

// IEEE binary16 for normalized, nonnegative color components, including
// subnormals. Upload to the same surface as the surrounding GPU tiles.
inline std::uint16_t half_channel(float v)
{
    v=unit(v);
    if (v<0x1p-14f) return std::uint16_t(std::round(v*0x1p24f));
    std::uint32_t bits;
    std::memcpy(&bits,&v,sizeof(bits));
    return std::uint16_t((bits-0x38000000u+4095+((bits>>13)&1))>>13);
}

// Only an exhausted tile is rendered on the CPU. A failed upload leaves
// the caller responsible for whole-device recovery.
inline bool recover_tile(SDL_GPUDevice* device,SDL_GPUTexture* target,bool precise,
                         const Snapshot& scene,Viewport view,std::uint32_t bg,
                         int x,int y,int w,int h,const std::atomic_bool* cancel)
{
    if (!translate(view.anchor.x,-x,view.anchor.x) || !translate(view.anchor.y,-y,view.anchor.y))
        return false;
    Frame tile;
    if (!render(scene,view,w,h,tile,cancel,128,true)) return false;
    SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,Uint32(w*h*(precise?8:4))};
    auto* buffer=SDL_CreateGPUTransferBuffer(device,&info);
    if (!buffer) return false;
    auto* pixels=static_cast<Uint8*>(SDL_MapGPUTransferBuffer(device,buffer,false));
    bool ok=false;
    if (pixels) {
        auto background=Pixel::from_rgba(bg);
        for (int i=0;i<w*h;++i) {
            auto* src=tile.precise.data()+4*i;
            Pixel p=background;
            p.over({{src[0]/65535.f,src[1]/65535.f,src[2]/65535.f},src[3]/65535.f},1);
            for (int c=0;c<4;++c) {
                float value=c==3 ? p.alpha : p.alpha>0 ? p.rgb[c] : 0;
                if (precise) reinterpret_cast<Uint16*>(pixels)[4*i+c]=half_channel(value);
                else pixels[4*i+c]=Uint8(unit(value)*255+0.5f);
            }
        }
        SDL_UnmapGPUTransferBuffer(device,buffer);
        if (auto* cmd=SDL_AcquireGPUCommandBuffer(device)) {
            auto* pass=SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureTransferInfo src{buffer,0,Uint32(w),Uint32(h)};
            SDL_GPUTextureRegion dst{target,0,0,Uint32(x),Uint32(y),0,Uint32(w),Uint32(h),1};
            SDL_UploadToGPUTexture(pass,&src,&dst,false);
            SDL_EndGPUCopyPass(pass);
            ok=SDL_SubmitGPUCommandBuffer(cmd);
        }
    }
    SDL_ReleaseGPUTransferBuffer(device,buffer);
    return ok;
}

} // namespace mlt
