// One rolling, full-resolution view. Refill only after the camera rests.
// All SDL renderer textures stay on the window thread.
struct PortableMargin {
    struct Job {
        SDL_Thread* thread = nullptr;
        std::atomic_bool stop{false}, done{false};
        mlt::ComputeCanvas* owner = nullptr;
        mlt::ComputeCanvas surface;
        mlt::Frame frame;
        SDL_Rect covered{};
        v3f bg{};
        bool success = false;

        static int SDLCALL run(void* data) {
            auto& j=*static_cast<Job*>(data);
            SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
            j.success=j.surface.prepare_edges(*j.owner,j.frame,
                framework_rgba(j.bg.r,j.bg.g,j.bg.b,1),j.covered,&j.stop);
            j.done.store(true);
            return 0;
        }

        ~Job() {
            stop.store(true);
            if (thread) SDL_WaitThread(thread,nullptr);
        }
    };

    std::unique_ptr<PortableHistory::Image> image;
    std::unique_ptr<Job> job;
    u64 due = 0;
    bool armed = false;

    static int padding(int w,int h) { return min(256,min(w,h)/5); }

    bool covers(const mlt::Viewport& view,int w,int h,int& x,int& y) const {
        return image && mlt::ComputeCanvas::offset(image->frame.view,view,x,y)
            && x>=0 && y>=0 && x+w<=image->frame.width && y+h<=image->frame.height;
    }

    // Cancel without blocking the input thread on a GPU fence. Only the
    // rasterizer's scratch buffers are busy, so reading the view stays safe.
    bool poll(bool invalidate) {
        if (!job) return true;
        if (invalidate) {
            job->stop.store(true);
            armed=false;
        }
        if (!job->done.load()) return false;
        auto finished=std::move(job);
        if (finished->stop.load() || !finished->success) return true;
        auto& v=vulkan_presenter;
        auto next=std::make_unique<PortableHistory::Image>();
        next->frame=std::move(finished->frame);
        next->texture=SDL_CreateTexture(v.renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,
            next->frame.width,next->frame.height);
        auto area=finished->covered;
        if (next->texture && SDL_SetTextureBlendMode(next->texture,SDL_BLENDMODE_NONE)
            && finished->surface.publish(next->texture,image ? image->texture : v.computed,area.x,area.y))
            image=std::move(next);
        return true;
    }

    void idle(Milton* m,mlt::ComputeCanvas& compute,const mlt::Frame& frame,v3f bg,bool reset) {
        auto wake=[&](int delay) {
            auto& wait=m->platform->wake_after_ms;
            if (!wait || wait>delay) wait=delay;
        };
        if (job) { wake(16); return; }
        auto now=SDL_GetTicks();
        if (reset || !armed) {
            due=now+600;
            armed=true;
        }
        if (m->render_settings.navigation_preview) {
            due=now+600;
            return;
        }
        if (!due) return;
        if (now<due) { wake(int(due-now)); return; }
        due=0;
        int w=frame.width,h=frame.height,p=padding(w,h);
        int x=0,y=0;
        if (covers(frame.view,w,h,x,y) && abs(x-p)<=p/2 && abs(y-p)<=p/2) return;
        auto task=std::make_unique<Job>();
        task->frame={w+2*p,h+2*p,{},frame.source,frame.view};
        auto& anchor=task->frame.view.anchor;
        if (!mlt::translate(anchor.x,p,anchor.x) || !mlt::translate(anchor.y,p,anchor.y)) return;
        task->covered={p,p,w,h};
        if (image) {
            if (!mlt::ComputeCanvas::offset(task->frame.view,image->frame.view,x,y)) return;
            task->covered={x,y,image->frame.width,image->frame.height};
        }
        task->owner=&compute;
        task->bg=bg;
        task->thread=SDL_CreateThread(Job::run,"Canvas edges",task.get());
        if (task->thread) {
            job=std::move(task);
            wake(16);
        }
    }
};
