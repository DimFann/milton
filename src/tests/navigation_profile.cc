// Exercise the window-thread render loop while the worker is busy. Keep
// GPU completion separate from event pumping and renderer submission.
template<class Clip>
static bool profile_navigation(Milton* m,EditorPresentation& display,VulkanPresenter& presenter,bool vk,Clip clip)
{
    auto* r=m->renderer;
    auto& view=*m->view;
    int w=view.screen_size.w,h=view.screen_size.h;
    auto time=[](){ return SDL_GetTicksNS()/1.e6; };
    printf("stage,scale,budget_mb,first_ms,settled_ms,pump_max,submit_max,present_max,gap_max,frames,cache_bytes,gpu_texture_bytes\n");
    auto step=[&](const char* stage,bool idle=false,bool motion=false) {
        double start=time(),last=start,first=0,pump=0,submit=0,present=0,gap=0;
        int frames=0;
        bool local=false,world=false;
        bool pending=true;
        do {
            double t=time();
            if (t-start>60000) return false;
            SDL_PumpEvents();
            if (motion && frames<20) {
                view.angle=frames*0.006f;
                view.scale=103370-frames*900;
            }
            double begin=time();
            pump=max(pump,begin-t);
            if (vk) {
                if (!render_portable_canvas(m,view.scale)) return false;
                if (!frames && !strcmp(stage,"screen-pan")) {
                    bool covered=false;
                    for (auto& quad:presenter.projections) covered|=quad.covers_screen;
                    fprintf(stderr,"First pan frame has full preview coverage: %d\n",covered);
                }
                if (idle) {
                    auto& overview=r->portable->overview;
                    if (!local && overview.local) {
                        local=true;
                        fprintf(stderr,"Local overview available at %.2f ms\n",time()-start);
                    }
                    if (!world && overview.world) {
                        world=true;
                        fprintf(stderr,"World overview available at %.2f ms\n",time()-start);
                    }
                }
                pending=r->portable_pending || r->portable->replay || r->portable->margin.job
                    || (idle && r->portable->overview.job);
            } else {
                gpu_update_canvas(r,m->canvas,&view);
                clip();
                gpu_render(r,0,0,w,h);
                pending=gpu_canvas_rendering(r) || gpu_tile_cache_pending(r);
            }
            double submitted=time();
            submit=max(submit,submitted-begin);
            if (vk) {
                if (!presenter.draw_canvas() || !SDL_FlushRenderer(presenter.renderer)) return false;
            } else SDL_GL_SwapWindow(display.window);
            double end=time();
            if (!frames++) first=end-start;
            gap=max(gap,end-last);
            last=end;
            present=max(present,end-submitted);
            if (motion && frames<20) pending=true;
            if (pending || (idle && end-start<700)) SDL_Delay(6);
        } while (pending || (idle && time()-start<700));
        u64 bytes=0,texture_bytes=0;
        if (vk) {
            auto& state=*r->portable;
            if (!state.gpu || state.compute.recovered_tiles || !SDL_WaitForGPUIdle(presenter.device())) return false;
            bytes=state.navigation.bytes;
            texture_bytes=u64(w)*h*4*state.navigation.images.size();
            for (auto* preview:{state.overview.local.get(),state.overview.world.get()}) {
                if (!preview) continue;
                u64 size=u64(preview->frame.width)*preview->frame.height*4;
                bytes+=size;
                texture_bytes+=size;
            }
            if (state.margin.image) {
                auto strips=PortableMargin::bytes(w,h,state.margin.image->pad);
                bytes+=strips;
                texture_bytes+=strips;
            }
        } else {
            glFinish();
            bytes=texture_bytes=r->canvas_worker->history_bytes;
        }
        printf("%s,%lld,%llu,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%d,%llu,%llu\n",stage,
               (long long)view.scale,(unsigned long long)(r->navigation_cache_budget>>20),
               first,time()-start,pump,submit,present,gap,frames,(unsigned long long)bytes,(unsigned long long)texture_bytes);
        return bytes<=r->navigation_cache_budget;
    };
    // Start with a genuinely unvisited pan, before other zooms seed
    // the history with wider cameras. Measure the first projected frame.
    if (!step("saved") || !step("saved-rest",true)) return false;
    if (view.zoom_center.x<=INT_MAX-w) {
        view.zoom_center.x+=w;
        if (!step("screen-pan")) return false;
        view.zoom_center.x-=w;
    }
    for (int scale:{103370,49573,24786,99146,198292,396584,1586336,16777216,103370}) {
        view.scale=scale;
        if (!step("zoom")) return false;
    }
    for (int mb:{64,128,512}) {
        gpu_set_navigation_cache_budget(r,u64(mb)<<20);
        if (!step("rest",true)) return false;
        for (int delta:{64,64,-128,320,-320}) {
            view.zoom_center.x+=delta;
            if (!step("pan")) return false;
        }
        if (!step("continuous",false,true)) return false;
        for (int i=1;i<=4;++i) {
            view.angle=i*0.025f;
            view.scale=103370-i*3000;
            if (!step("rotate")) return false;
        }
        view.angle=0;
        view.scale=103370;
        if (!step("return")) return false;
    }
    // An export temporarily changes the GL camera and scratch textures.
    // Time the display restore separately from rendering and readback.
    if (!vk) {
        ImageTiles tiles;
        if (!tiles.init(m,rect_from_xywh(0,0,w,h),{w,h})) return false;
        std::vector<u8> pixels(size_t(w)*h*4);
        auto t=time();
        for (int i=0;i<tiles.rows*tiles.cols;++i) {
            int x=(i%tiles.cols)*tiles.edge,y=(i/tiles.cols)*tiles.edge;
            if (!tiles.render(m,i,pixels.data()+4*(size_t(y)*w+x),w,1)) return false;
        }
        glFinish();
        double rendered=time();
        tiles.finish();
        glFinish();
        fprintf(stderr,"OpenGL export %.2f ms, editor restoration %.2f ms\n",rendered-t,time()-rendered);
        if (!r->tiles->display_ready) return false;
    }
    return true;
}
