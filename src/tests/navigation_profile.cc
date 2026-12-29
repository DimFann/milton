// Draw the same screen-space path around the saved focus. Measure
// completed updates individually so queueing cannot hide pen latency.
static bool profile_pen(Milton* m,EditorPresentation& display,VulkanPresenter& presenter,bool vk)
{
    m->flags|=MiltonStateFlags_RUNNING|MiltonStateFlags_AUTOSAVE_BLOCKED;
    m->canvas->infinite_requested=true;
    m->settings->infinite_zoom_policy=ZoomAlways; // Isolated benchmark, autosave blocked.
    m->current_mode=MiltonMode::PEN;
    m->mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING]=false;
    auto* r=m->renderer;
    auto& v=*m->view;
    auto* layer=m->canvas->working_layer;
    if (!milton_set_zoom_at_screen_center(m)) return false;
    printf("saved %.2f level %d scale %lld active %d groups %d top %d strokes %lld\n",
           milton_zoom_level(m,v.scale),milton_frame_level(m->canvas),(long long)v.scale,
           layer->id,int(layer->groups!=nullptr),int(!layer->next),(long long)layer->strokes.count);
    auto step=[&](int packet,int flags=0) {
        auto start=SDL_GetTicksNS();
        int ticks=0;
        do {
            SDL_PumpEvents();
            MiltonInput input{};
            input.mode_to_set=MiltonMode::MODE_COUNT;
            if (!ticks) {
                input.flags=flags;
                if (packet>=0) {
                    input.input_count=2;
                    for (int j=0;j<2;++j) {
                        input.points[j]={v.screen_size.w/2-80+packet*24+j*12,v.screen_size.h/2+packet*5};
                        input.pressures[j]=.8f;
                    }
                }
            }
            milton_update_and_render(m,&input);
            if (vk) {
                if (!presenter.draw_canvas() || !SDL_FlushRenderer(presenter.renderer)) return -1.;
            } else SDL_GL_SwapWindow(display.window);
            ++ticks;
            if (SDL_GetTicksNS()-start>60000000000ull) return -1.;
            if (!gpu_canvas_rendering(r) && !gpu_tile_cache_pending(r) &&
                (vk || r->canvas_worker->requested_generation==r->canvas_worker->front_generation)) break;
            SDL_Delay(1);
        } while (true);
        if (vk) {
            if (!SDL_WaitForGPUIdle(presenter.device()) || !r->portable->gpu || r->portable->compute.recovered_tiles) return -1.;
        } else glFinish();
        return (SDL_GetTicksNS()-start)*1e-6;
    };
    if (!vk) SDL_GL_SetSwapInterval(0);
    int level=SDL_getenv("MILTON_PEN_LEVEL") ? atoi(SDL_getenv("MILTON_PEN_LEVEL")) : 0;
    if (!canvas_normalize_zoom(m,milton_default_scale(m)*(pow(double(SCALE_FACTOR),10.)-1)*
                               InfiniteCanvas::factor(level,milton_frame_level(m->canvas)))) return false;
    milton_update_brushes(m);
    gpu_update_canvas(r,m->canvas,&v);
    printf("zoom,level,scale,warm_ms,down_ms,move_avg_ms,move_max_ms,release_ms,area,fields,reuse,paint,gl_tiles,gl_replays,warm_tiles,down_hits\n");
    for (int i=0;i<9;++i) {
        if (i) {
            double scale=i==1 ? milton_default_scale(m)*(pow(double(SCALE_FACTOR),8.7)-1)
                              : v.scale/(i<4 ? 1.3 : 4.);
            if (!canvas_normalize_zoom(m,scale)) return false;
            milton_update_brushes(m);
            gpu_update_canvas(r,m->canvas,&v);
            m->render_settings.do_full_redraw=true;
        }
        auto count=layer->strokes.count;
        auto warm=step(-1);
        int warm_tiles=vk ? 0 : r->canvas_worker->profile.builds;
        auto down=step(0);
        int down_hits=vk ? 0 : r->canvas_worker->profile.replay_hits;
        if (warm<0 || down<0 || !m->working_stroke.num_points) return false;
        double sum=0,worst=0;
        for (int j=1;j<=5;++j) {
            auto ms=step(j);
            if (ms<0) return false;
            sum+=ms;
            worst=max(worst,ms);
        }
        double area=0;
        int fields=0,reused=0,paint=0,tiles=0,hits=0;
        if (vk) {
            auto& c=r->portable->compute;
            area=c.update_fraction;
            fields=c.blur_runs;
            reused=c.reused_blur;
            paint=c.reused_paint();
        } else {
            auto& profile=r->canvas_worker->profile;
            tiles=profile.builds;
            hits=profile.replay_hits;
        }
        auto up=step(-1,MiltonInputFlags_END_STROKE);
        if (up<0 || layer->strokes.count!=count+1) return false;
        printf("%.3f,%d,%lld,%.2f,%.2f,%.2f,%.2f,%.2f,%.5f,%d,%d,%d,%d,%d,%d,%d\n",milton_zoom_level(m,v.scale),
               milton_frame_level(m->canvas),(long long)v.scale,warm,down,sum/5,worst,up,area,fields,reused,paint,
               tiles,hits,warm_tiles,down_hits);
        fflush(stdout);
        if (step(-1,MiltonInputFlags_UNDO)<0 || layer->strokes.count!=count) return false;
    }
    return true;
}

// Exercise wheel input with the document's own camera and real workers.
static bool profile_infinite(Milton* m,EditorPresentation& display,VulkanPresenter& presenter,bool vk,bool bookmarks)
{
    m->flags|=MiltonStateFlags_RUNNING|MiltonStateFlags_AUTOSAVE_BLOCKED;
    m->canvas->infinite_requested=true;
    m->settings->infinite_zoom_policy=ZoomAlways; // Isolated benchmark, autosave blocked.
    auto* r=m->renderer;
    auto& view=*m->view;
    if (!milton_set_zoom_at_screen_center(m)) return false;
    if (bookmarks && m->canvas->bookmarks.count<7) {
        fprintf(stderr,"Expected seven bookmarks, found %lld\n",(long long)m->canvas->bookmarks.count);
        return false;
    }
    if (bookmarks) printf("bookmark,level,scale,first_submit_ms,settled_ms,jump_ms,gpu,recovered_tiles,padded_pixels,blur_fields\n");
    else printf("wheel,level,scale,first_present_ms,settled_ms,preview,skipped_strokes\n");
    // Walk from the saved camera to the next finer frame, then across
    // the same boundary twice. Warm the peripheral and overview caches
    // just before the first crossing.
    std::vector<int> events{0};
    double scale=double(view.scale);
    while (scale>=1024*SCALE_FACTOR && events.size()<40) {
        events.push_back(1);
        scale/=SCALE_FACTOR;
    }
    size_t boundary=events.size();
    for (int step : {1,1,-1,-1,1,-1}) events.push_back(step);
    if (bookmarks) events={0,7,6,5,4,3,2,1};
    i32 initial=milton_frame_level(m->canvas);
    for (size_t i=0;i<events.size();++i) {
        int wheel=events[i];
        auto start=SDL_GetTicksNS();
        if (bookmarks && wheel && !milton_bookmark_go(m,wheel-1)) return false;
        double jump=(SDL_GetTicksNS()-start)*1e-6;
        double first=0;
        bool preview=false;
        do {
            SDL_PumpEvents();
            MiltonInput in{};
            in.flags=MiltonInputFlags_IMGUI_GRABBED_INPUT;
            in.mode_to_set=MiltonMode::MODE_COUNT;
            if (!first && !bookmarks) in.scale=wheel;
            milton_update_and_render(m,&in);
            if (!first) preview=vk ? !presenter.projections.empty() :
                (r->tiles && r->tiles->navigation_valid);
            if (vk) {
                if (!presenter.draw_canvas() || !SDL_FlushRenderer(presenter.renderer)) return false;
            } else SDL_GL_SwapWindow(display.window);
            if (!first) first=(SDL_GetTicksNS()-start)*1e-6;
            if ((SDL_GetTicksNS()-start)>60000000000ULL) return false;
            SDL_Delay(2);
        } while (gpu_canvas_rendering(r) || gpu_tile_cache_pending(r) || m->render_settings.navigation_preview ||
                 (!bookmarks && i+1==boundary && SDL_GetTicksNS()-start<700000000ULL));
        if (!vk) glFinish();
        else if (!SDL_WaitForGPUIdle(presenter.device())) return false;
        if (bookmarks) {
            auto* state=vk ? r->portable : nullptr;
            printf("%d,%d,%lld,%.2f,%.2f,%.2f,%d,%u,%llu,%u\n",wheel,milton_frame_level(m->canvas),
                   (long long)view.scale,first,(SDL_GetTicksNS()-start)*1e-6,jump,
                   int(!vk || state->gpu),vk ? state->compute.recovered_tiles.load() : 0,
                   vk ? (unsigned long long)state->compute.native_pixels.load() : 0,
                   vk ? state->compute.blur_runs : 0);
            if (auto* prefix=SDL_getenv("MILTON_BOOKMARK_CAPTURE"); prefix && wheel) {
                const u8* pixels=nullptr;
                CanvasView sampled{};
                if (!gpu_get_last_rendered_canvas(r,&pixels,&sampled)) return false;
                auto path=std::string(prefix)+std::to_string(wheel)+".rgba";
                if (!SDL_SaveFile(path.c_str(),pixels,size_t(view.screen_size.w)*view.screen_size.h*4)) return false;
            }
            fflush(stdout);
            continue;
        }
        i64 skipped=0;
        if (auto* world=m->canvas->infinite)
            for (auto& pair : world->indices) skipped+=pair.second->skipped;
        printf("%d,%d,%lld,%.2f,%.2f,%d,%lld\n",wheel,milton_frame_level(m->canvas),
               (long long)view.scale,first,(SDL_GetTicksNS()-start)*1e-6,int(preview),(long long)skipped);
    }
    return bookmarks || milton_frame_level(m->canvas)==initial;
}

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
