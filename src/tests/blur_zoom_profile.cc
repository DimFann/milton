#include "navigation_profile.cc"
#include "edit_profile.cc"
// Read-only replay at the saved viewport size. Wait for the requested
// worker generation and GPU completion, excluding the saved-image fade.
static bool profile_blur_zoom(PATH_CHAR* path,const CanvasView& saved,const char* backend,bool navigation=false,const char* mode=nullptr,const char* output=nullptr)
{
    bool vk=!strcmp(backend,"vulkan");
    if (!vk && strcmp(backend,"opengl")) return false;
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    int w=saved.screen_size.w,h=saved.screen_size.h;
    bool live=mode && (!strcmp(mode,"--profile-live-left") || !strcmp(mode,"--profile-live-right"));
    int divisor=1;
    if (live && SDL_getenv("MILTON_PROFILE_DIVISOR")) {
        divisor=atoi(SDL_getenv("MILTON_PROFILE_DIVISOR"));
        if (divisor!=1 && divisor!=2 && divisor!=4) return false;
        w=(w+divisor-1)/divisor;
        h=(h+divisor-1)/divisor;
    }
    EditorPresentation display;
    auto api=vk ? mlt::GraphicsBackend::Vulkan : mlt::GraphicsBackend::OpenGL;
    auto& presenter=vulkan_presenter;
    SDL_Texture* target=nullptr;
    Milton m{};
    auto run=[&]() {
        if (display.try_open(api,w,h,SDL_WINDOW_HIDDEN)!=TXT_Count) return false;
        ImGui::GetIO().IniFilename=nullptr;
        if (vk) {
            if (!presenter.resize(w,h)) return false;
            target=SDL_CreateTexture(presenter.renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_TARGET,w,h);
            if (!target || !SDL_SetRenderTarget(presenter.renderer,target)) return false;
        }
        m.root_arena=arena_init(8*1024*1024);
        milton_init(&m,saved.screen_size.w,saved.screen_size.h,1,path,MiltonInit_FOR_TEST);
        auto* r=m.renderer;
        auto* view=m.view;
        if (!gpu_init(r,view,&m.gui->picker,!output || strcmp(mode,"8"))) return false;
        gpu_set_navigation_cache_budget(r,2048ull<<20);
        auto start=SDL_GetTicksNS();
        milton_load(&m,false,false);
        m.flags|=MiltonStateFlags_AUTOSAVE_BLOCKED;
        if (!(m.flags&MiltonStateFlags_JUST_SAVED)) return false;
        printf("Load %.2f ms, %s %dx%d\n",(SDL_GetTicksNS()-start)/1e6,backend,w,h);
        CanvasView input_camera=*view;
        if (divisor>1) {
            if (view->scale>milton_max_scale(&m)/divisor) return false;
            view->screen_size={w,h};
            view->zoom_center=view->zoom_center/divisor;
            view->scale*=divisor;
        }
        gpu_resize(r,view);
        gpu_cancel_open_preview(r);
        bool drag=mode && (!strcmp(mode,"--profile-fast-drag") || !strcmp(mode,"--profile-force-refresh"));
        if (mode && !navigation && !drag && !live) return profile_edits(&m,vk,mode,output);
        auto clip=[&]() {
            gpu_clip_strokes_and_update(&m.root_arena,r,view,view->scale,m.canvas->root_layer,
                                         &m.working_stroke,0,0,w,h,ClipFlags_TILE_SCENE);
        };
        if (!vk) {
            gpu_update_background(r,view->background_color);
            gpu_update_canvas(r,m.canvas,view);
            glViewport(0,0,w,h);
            gpu_update_brush_outline(r,-100,-100,-1);
            clip();
            if (!gpu_start_canvas_worker(r,display.window)) return false;
        }
        const i64 original=view->scale;
        if (navigation) {
            PlatformState platform{};
            platform.window=display.window;
            platform.width=w;
            platform.height=h;
            m.platform=&platform;
            bool ok=mode && !strcmp(mode,"--profile-pen") ? profile_pen(&m,display,presenter,vk)
                         : mode ? profile_infinite(&m,display,presenter,vk,!strcmp(mode,"--profile-bookmarks"))
                         : profile_navigation(&m,display,presenter,vk,clip);
            m.platform=nullptr;
            return ok;
        }
        if (live) return profile_live_drag(&m,vk,clip,!strcmp(mode,"--profile-live-right"),input_camera);
        if (drag) {
            m.current_mode=MiltonMode::LIQUEFY;
            m.liquefy_all_layers=true;
            m.settings->liquefy_fast_preview=true;
            m.liquefy_radius=120;
            m.liquefy_strength=70;
        }
        int phase=0;
        printf("scale,submit_ms,settled_ms\n");
        for (double ratio:{1.,0.8,0.5,0.25,1.25,2.,4.,8.,172048./14915.,1.}) {
            // Warm the saved camera, drag, optionally correct on pause, then release.
            if (drag) ratio=1.;
            view->scale=std::clamp(i64(std::round(original*ratio)),milton_min_scale(&m),milton_max_scale(&m));
            if (!vk) gpu_update_canvas(r,m.canvas,view);
            start=SDL_GetTicksNS();
            auto elapsed=[&](){return (SDL_GetTicksNS()-start)/1e6;};
            if (drag && phase==1) {
                MiltonInput input{};
                input.input_count=8;
                for (int j=0;j<8;++j) input.points[j]={w/2+10*j,h/2};
                liquefy_input(&m,&input);
                gpu_reset_render_flags(r,RenderBackendFlags_LIQUEFY_DRAG);
            } else if (drag && phase==2) {
                bool refresh=liquefy_refresh_deadline(&m) || !strcmp(mode,"--profile-force-refresh");
                printf("pause_refresh=%d edited=%lld\n",int(refresh),(long long)m.selection->liquefy_edits.count);
                if (!refresh) { ++phase; continue; }
                gpu_reset_render_flags(r,RenderBackendFlags_LIQUEFY_SETTLE | RenderBackendFlags_LOCAL_STROKE_HISTORY);
            } else if (drag && phase==3) {
                if (!liquefy_finish(&m)) return false;
                gpu_reset_render_flags(r,0);
            }
            double submit;
            if (vk) {
                if (!render_portable_canvas(&m,view->scale)) return false;
                submit=elapsed();
                while (r->portable->replay || r->portable_pending) {
                    if (elapsed()>90000) return false;
                    SDL_DelayPrecise(150000);
                    if (!render_portable_canvas(&m,view->scale)) return false;
                }
                if (!r->portable->gpu || r->portable->compute.recovered_tiles ||
                    !r->portable->frame.same_view(canvas_viewport(*view,view->scale),w,h) ||
                    !presenter.draw_canvas() || !SDL_FlushRenderer(presenter.renderer) ||
                    !SDL_WaitForGPUIdle(presenter.device())) return false;
            } else {
                clip();
                gpu_render(r,0,0,w,h);
                submit=elapsed();
                auto* worker=r->canvas_worker;
                auto generation=worker->requested_generation;
                while (SDL_GetAtomicInt(&worker->completed)!=generation) {
                    if (elapsed()>90000 || SDL_GetAtomicInt(&worker->status)<0) return false;
                    SDL_DelayPrecise(150000);
                }
                gpu_render(r,0,0,w,h);
                glFinish();
            }
            if (drag) {
                printf("phase=%d,%.3f,%.3f\n",phase,submit,elapsed());
                if (r->liquefy_preview_valid!=(phase==1)) return false;
                if (++phase==4) break;
            } else printf("%lld,%.3f,%.3f\n",(long long)view->scale,submit,elapsed());
        }
        return true;
    };
    bool ok=run();
    if (m.renderer) {
        if (m.renderer->canvas_worker) gpu_stop_canvas_worker(m.renderer);
        if (!vk) gpu_free_strokes(m.renderer,m.canvas);
        gpu_release_data(m.renderer);
        arena_free(&m.root_arena);
    }
    if (target) {
        SDL_SetRenderTarget(presenter.renderer,nullptr);
        SDL_DestroyTexture(target);
    }
    display.close();
    SDL_Quit();
    return ok;
}
