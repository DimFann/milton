// Coarse, projection-only coverage beyond the native pan strips. Keep the
// worker independent of foreground scratch so input never waits for it.
struct PortableOverview {
    static constexpr int side=512;
    static constexpr u64 capacity=2ull*side*side*4;
    struct Job {
        SDL_Thread* thread=nullptr;
        SDL_GPUDevice* device=nullptr;
        std::atomic_bool stop{false},done{false};
        mlt::ComputeFinish finish;
        mlt::ComputeCanvas compute;
        mlt::Frame camera,output;
        v3f bg{};
        bool whole=false,precision=false,success=false;

        bool plan() {
            auto view=camera.view;
            if (!camera.view.to_canvas({camera.width/2,camera.height/2},view.center)) return false;
            view.anchor={side/2,side/2};
            double span=4.0*max(camera.width,camera.height)*view.units_per_pixel;
            if (whole) {
                mlt::Bounds bounds{view.center,view.center};
                for (const auto& stroke:camera.source.scene->strokes) {
                    if (stop.load()) return false;
                    auto mode=stroke->brush.mode;
                    if (mode!=mlt::PaintMode::paint && mode!=mlt::PaintMode::fill) continue;
                    auto& box=stroke->bounds;
                    // Inverted fills can cover an unbounded canvas.
                    if (box.low.x==INT64_MIN && box.high.x==INT64_MAX) continue;
                    bounds.extend(box.low);
                    bounds.extend(box.high);
                }
                double width=mlt::distance_axis(bounds.high.x,bounds.low.x);
                double height=mlt::distance_axis(bounds.high.y,bounds.low.y);
                double extent=max(width,height);
                if (extent<=span/2) return false;
                span=max(extent,span);
                view.center={bounds.low.x/2+bounds.high.x/2,bounds.low.y/2+bounds.high.y/2};
                view.rotation=0;
                view.mirrored=false;
            }
            double units=ceil(span/(side-4));
            if (units<1 || units>INT32_MAX) return false;
            view.units_per_pixel=i64(units);
            mlt::Point corner;
            for (int x:{0,side}) for (int y:{0,side})
                if (!view.to_canvas({x,y},corner)) return false;
            output={side,side,{},camera.source,view};
            return true;
        }

        static int SDLCALL run(void* ptr) {
            auto& j=*static_cast<Job*>(ptr);
            SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
            j.success=j.plan() && !j.stop.load()
                && portable_init_compute(j.compute,j.finish,j.precision,false,j.device)
                && j.compute.prepare(j.output.source,j.output.view,
                    framework_rgba(j.bg.r,j.bg.g,j.bg.b,1),side,side,&j.stop,true);
            j.done.store(true);
            return 0;
        }
        ~Job() {
            stop.store(true);
            if (thread) SDL_WaitThread(thread,nullptr);
        }
    };

    std::unique_ptr<Job> job;
    std::unique_ptr<PortableHistory::Image> local,world;
    u64 due=0;
    bool armed=false,whole=false,world_checked=false,rebased=false;

    void clear() {
        if (job) {
            job->stop.store(true);
            if (job->done.load()) job.reset();
        }
        local.reset();
        world.reset();
        world_checked=false;
        rebased=false;
        armed=false;
        due=0;
    }

    void poll(const mlt::Snapshot& scene,const mlt::Viewport& view,int w,int h,v3f bg) {
        for (auto* slot:{&local,&world}) {
            auto& image=*slot;
            if (!image) continue;
            if (image->background==bg && PortableHistory::unaffected(image->frame,scene)) {
                image->frame.source=scene;
            } else {
                image.reset();
                world_checked=false;
                armed=false;
                due=0;
            }
        }
        if (!job) return;
        // A pan can arrive between completion and publication. Use that
        // result immediately, but cancel unfinished work for the old view.
        bool ready=job->done.load();
        if (job->camera.source.scene.get()!=scene.scene.get() || job->bg!=bg
            || (!ready && !job->camera.same_view(view,w,h))) {
            job->stop.store(true);
            armed=false;
        }
        if (!ready) return;
        auto finished=std::move(job);
        if (finished->stop.load()) return;
        if (finished->whole) world_checked=true;
        else if (!world_checked) {
            whole=true;
            due=SDL_GetTicks();
        }
        if (!finished->success) return;
        auto next=std::make_unique<PortableHistory::Image>();
        next->frame=std::move(finished->output);
        next->background=bg;
        auto* t=next->texture=SDL_CreateTexture(vulkan_presenter.renderer,SDL_PIXELFORMAT_RGBA32,
                                              SDL_TEXTUREACCESS_STATIC,side,side);
        if (!t || !SDL_SetTextureBlendMode(t,SDL_BLENDMODE_NONE)
            || !SDL_SetTextureScaleMode(t,SDL_SCALEMODE_LINEAR) || !finished->compute.publish(t)) return;
        (finished->whole ? world : local)=std::move(next);
    }

    void project(const mlt::Viewport& view) const {
        for (auto* image:{world.get(),local.get()})
            if (image) PortableHistory::project(image->frame,image->texture,view);
    }

    void idle(Milton* m,const mlt::Frame& frame,v3f bg,bool reset,bool precision) {
        if (frame.source.scene->strokes.empty()) return;
        auto wake=[&](int delay) {
            auto& wait=m->platform->wake_after_ms;
            if (!wait || wait>delay) wait=delay;
        };
        if (job) { wake(16); return; }
        auto now=SDL_GetTicks();
        if (reset || !armed || m->render_settings.navigation_preview) {
            due=now+200;
            armed=true;
            whole=false;
        }
        if (!due) return;
        if (now<due) { wake(int(due-now)); return; }
        due=0;
        // A short pan keeps the same overview. Refresh after a large
        // change in scale or when the new center leaves its middle half.
        if (!whole && local) {
            auto& old=local->frame.view;
            mlt::Point center;
            double x,y;
            double units=4.0*max(frame.width,frame.height)*frame.view.units_per_pixel/(side-4);
            if (canvas_scale_error(old.units_per_pixel,ceil(units))<1.5
                && frame.view.to_canvas({frame.width/2,frame.height/2},center)
                && old.project(center,x,y) && abs(x-side/2)<side/4 && abs(y-side/2)<side/4) {
                if (world_checked) return;
                whole=true;
            }
        }
        auto task=std::make_unique<Job>();
        task->camera={frame.width,frame.height,{},frame.source,frame.view};
        task->bg=bg;
        task->precision=precision;
        task->whole=whole;
        task->device=vulkan_presenter.device();
        task->thread=SDL_CreateThread(Job::run,"Canvas overview",task.get());
        if (task->thread) {
            job=std::move(task);
            wake(16);
        }
    }
};
