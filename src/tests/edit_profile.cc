// Use the flight export readback path on an isolated, unsaved document.
static bool profile_edits(Milton* m,bool vk,const char* mode,const char* output)
{
    auto* view=m->view;
    int w=view->screen_size.w,h=view->screen_size.h;
    auto* r=m->renderer;
    auto time=[](){return SDL_GetTicksNS()/1.e6;};
    std::vector<u8> rgba(size_t(w)*h*4);
    if (!vk) gpu_update_background(r,view->background_color);
    auto draw=[&]() {
        if (!vk) gpu_update_canvas(r,m->canvas,view);
        return gpu_render_to_buffer(m,rgba.data(),1,0,0,w,h,1);
    };
    if (output) {
        if ((strcmp(mode,"8") && strcmp(mode,"16")) || !draw()) return false;
        FILE* file=fopen(output,"wb");
        if (!file) return false;
        bool ok=fwrite(rgba.data(),1,rgba.size(),file)==rgba.size();
        return !fclose(file) && ok;
    }
    bool geometry=!strcmp(mode,"--profile-geometry");
    if (!geometry && !draw()) return false;
    m->current_mode=MiltonMode::LIQUEFY;
    m->liquefy_all_layers=true;
    m->settings->liquefy_fast_preview=false;
    m->liquefy_radius=120;
    m->liquefy_strength=70;
    int layers=0;
    for (auto* l=m->canvas->root_layer;l;l=l->next) ++layers;
    double total=0,worst=0,render=0,gap=0;
    constexpr int frames=16;
    for (int i=0;i<frames;++i) {
        MiltonInput input{};
        input.input_count=8;
        for (int j=0;j<8;++j) {
            double t=(8*i+j)*.06;
            input.points[j]={w/2+int(180*cos(t)),h/2+int(90*sin(t))};
        }
        double start=time();
        liquefy_input(m,&input);
        double elapsed=time()-start;
        total+=elapsed;
        worst=max(worst,elapsed);
        if (!geometry && !draw()) return false;
        double frame=time()-start;
        gap=max(gap,frame);
        render+=frame-elapsed;
    }
    auto count=m->selection->liquefy_edits.count;
    if (!liquefy_finish(m)) return false;
    printf("layers=%d edited=%lld geometry_ms=%.3f worst_ms=%.3f render_ms=%.3f frame_max_ms=%.3f\n",
           layers,(long long)count,total/frames,worst,render/frames,gap);
    if (geometry) return true;
    gpu_begin_video_frames(r);
    double start=time(),slow=0;
    for (int i=0;i<frames;++i) {
        view->zoom_center.x+=4;
        auto t=time();
        if (!draw()) { gpu_end_video_frames(r); return false; }
        slow=max(slow,time()-t);
    }
    gpu_end_video_frames(r);
    printf("video_frame_ms=%.3f worst_ms=%.3f readback_bytes=%llu\n",
           (time()-start)/frames,slow,(unsigned long long)(2*frames*rgba.size()));
    return true;
}

// Two normalized starting positions on the saved camera. Exercise the live
// worker without the fast texture warp, export readbacks or file writes.
template<class Clip>
static bool profile_live_drag(Milton* m,bool vk,Clip clip,bool right,const CanvasView& input_camera)
{
    auto* r=m->renderer;
    auto& view=*m->view;
    int w=view.screen_size.w,h=view.screen_size.h;
    int x=int(input_camera.screen_size.w*(right?.633:.343)), y=int(input_camera.screen_size.h*(right?.65:.53));
    auto time=[](){return SDL_GetTicksNS()/1.e6;};
    m->current_mode=MiltonMode::LIQUEFY;
    m->settings->liquefy_fast_preview=false;
    m->liquefy_all_layers=true;
    m->liquefy_radius=120;
    m->liquefy_strength=70;
    // Diagnostic lower bound. The portable snapshot skips cut marks, while
    // the geometry editor still deforms them. Only mutate the unsaved copy.
    bool omit=vk && SDL_getenv("MILTON_PROFILE_OMIT_BLUR");
    int filters=0,total_strokes=0,groups=0;
    for (auto* layer=m->canvas->root_layer;layer;layer=layer->next) {
        for (auto* g=layer->groups;g;g=g->next) ++groups;
        for (i64 j=0;j<layer->strokes.count;++j) {
            auto* s=get(&layer->strokes,j);
            ++total_strokes;
            if (s->flags & (StrokeFlag_BLUR|StrokeFlag_OPACITY_SMOOTH)) {
                ++filters;
                if (omit) s->flags|=StrokeFlag_CUT;
            }
        }
    }
    printf("strokes=%d filters=%d groups=%d omit_filters=%d\n",total_strokes,filters,groups,int(omit));
    printf("start=%d,%d scale=%lld\n",x,y,(long long)view.scale);
    auto draw=[&]() {
        if (vk) return render_portable_canvas(m,view.scale)
            && vulkan_presenter.draw_canvas() && SDL_FlushRenderer(vulkan_presenter.renderer);
        clip();
        gpu_render(r,0,0,w,h);
        return true;
    };
    auto settle=[&]() {
        double deadline=time()+60000;
        do {
            if (!draw() || time()>deadline || r->liquefy_preview_valid) return false;
            if (!gpu_canvas_rendering(r) && !gpu_tile_cache_pending(r) &&
                (vk || r->canvas_worker->front_generation==r->canvas_worker->requested_generation)) break;
            SDL_Delay(1);
        } while (true);
        if (!vk) { glFinish(); return true; }
        return r->portable->gpu && !r->portable->compute.recovered_tiles && SDL_WaitForGPUIdle(vulkan_presenter.device());
    };
    if (!settle()) return false;
    auto input=[&](int offset) {
        MiltonInput packet{};
        packet.input_count=1;
        packet.points[0]={x+offset,y};
        // Keep exact same input geometry when probing a smaller GPU target.
        auto target=view;
        view=input_camera;
        liquefy_input(m,&packet);
        view=target;
    };
    gpu_reset_render_flags(r,RenderBackendFlags_LIQUEFY_EDIT | RenderBackendFlags_LOCAL_STROKE_HISTORY);
    input(0);
    for(int i=1;i<=4;++i) {
        double start=time();
        input(12*i);
        double geometry=time()-start;
        if (!settle()) return false;
        double total=time()-start;
        auto& edits=m->selection->liquefy_edits;
        int blur=0;
        for (i64 j=0;j<edits.count;++j)
            if (edits.data[j].item.stroke.flags & (StrokeFlag_BLUR|StrokeFlag_OPACITY_SMOOTH)) ++blur;
        printf("step=%d geometry=%.3f settled=%.3f strokes=%lld filters=%d",i,geometry,total,(long long)edits.count,blur);
        if (vk) {
            if (i==1 && !omit) {
                auto& scene=*r->portable->frame.source.scene;
                size_t first=scene.strokes.size(),last=0;
                for (size_t k=0;k<r->portable->entries.size();++k) {
                    auto& key=r->portable->entries[k].key;
                    for (i64 j=0;j<edits.count;++j)
                        if (key.id==edits.data[j].item.stroke.id) {
                            first=min(first,k);
                            last=max(last,k);
                            break;
                        }
                }
                int later=0;
                for (size_t k=first;k<scene.strokes.size();++k) {
                    auto mode=scene.strokes[k]->brush.mode;
                    if (mode==mlt::PaintMode::blur || mode==mlt::PaintMode::spectral_blur) ++later;
                }
                printf(" first=%zu last=%zu subsequent_blurs=%d",first,last,later);
            }
            auto& gpu=r->portable->compute;
            printf(" area=%.3f runs=%u reused=%d",gpu.update_fraction,gpu.blur_runs,int(gpu.reused_blur));
        }
        puts("");
    }
    if (!m->selection->liquefy_edits.count) return false;
    auto serial=[&](){return vk ? u64(r->portable->frame.source.revision) : u64(r->canvas_worker->front_generation);};
    double begin=time(),geometry=0,submit=0;
    int published=0;
    for(int i=1;i<=60;++i) {
        auto before=serial();
        double start=time();
        input(48+int(65*sin(i*.104719755)));
        geometry+=time()-start;
        if (!draw()) return false;
        submit=max(submit,time()-start);
        published+=serial()!=before;
        double wait=begin+i*1000./60-time();
        if (wait>0) SDL_DelayPrecise(Uint64(wait*1e6));
    }
    double release=time();
    if (!liquefy_finish(m)) return false;
    gpu_reset_render_flags(r,0);
    if (!settle()) return false;
    printf("drag_ms=%.2f published=%d avg_geometry_ms=%.3f max_submit_ms=%.2f release_ms=%.2f\n",
        release-begin,published,geometry/60,submit,time()-release);
    return true;
}
