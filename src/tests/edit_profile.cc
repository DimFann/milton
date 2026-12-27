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
