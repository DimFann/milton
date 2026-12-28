// One rolling, full-resolution view. Refill only after the camera rests.
// All SDL renderer textures stay on the window thread.
struct PortableMargin {
    struct Edges {
        mlt::Frame frame;
        SDL_Rect areas[4]{};
        SDL_Texture* textures[4]{};
        int pad=0;
        bool projection_only=false;
        ~Edges() { for (auto* t:textures) if (t) SDL_DestroyTexture(t); }
        bool crop(mlt::ComputeCanvas& owner,SDL_Texture* dst,int x,int y) {
            return owner.crop(dst,x,y,pad,textures,areas);
        }
    };
    struct Job {
        SDL_Thread* thread = nullptr;
        std::atomic_bool stop{false}, done{false};
        mlt::ComputeCanvas* owner = nullptr;
        mlt::ComputeCanvas surfaces[4];
        SDL_Rect areas[4]{};
        int pad=0;
        mlt::Frame frame,center;
        SDL_Rect covered{};
        v3f bg{};
        bool success = false;

        static int SDLCALL run(void* data) {
            auto& j=*static_cast<Job*>(data);
            SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
            for (int i=0;i<4 && !j.stop.load();++i) {
                const auto& a=j.areas[i];
                mlt::Frame strip{a.w,a.h,{},j.frame.source,j.frame.view};
                strip.view.anchor.x-=a.x;
                strip.view.anchor.y-=a.y;
                SDL_Rect covered=j.covered;
                covered.x-=a.x;
                covered.y-=a.y;
                j.success=j.surfaces[i].prepare_edges(*j.owner,strip,
                    framework_rgba(j.bg.r,j.bg.g,j.bg.b,1),covered,&j.stop);
                if (!j.success) break;
            }
            j.done.store(true);
            return 0;
        }

        ~Job() {
            stop.store(true);
            if (thread) SDL_WaitThread(thread,nullptr);
        }
    };

    std::unique_ptr<Edges> image;
    std::unique_ptr<Job> job;
    u64 due = 0;
    bool armed = false;

    static int padding(int w,int h) { return min(256,min(w,h)/5); }

    static u64 bytes(int w,int h,int p) {
        return 8ull*p*(w+h+2*p);
    }
    static int fit(int w,int h,u64 budget) {
        int p=padding(w,h);
        while (p && bytes(w,h,p)>budget) --p;
        return p;
    }

    bool covers(const mlt::Viewport& view,int w,int h,int& x,int& y) const {
        return image && !image->projection_only && mlt::ComputeCanvas::offset(image->frame.view,view,x,y)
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
        auto next=std::make_unique<Edges>();
        next->frame=std::move(finished->frame);
        next->pad=finished->pad;
        for (int i=0;i<4;++i) {
            const auto& a=next->areas[i]=finished->areas[i];
            auto* t=next->textures[i]=SDL_CreateTexture(v.renderer,SDL_PIXELFORMAT_RGBA32,
                SDL_TEXTUREACCESS_STATIC,a.w,a.h);
            if (!t || !SDL_SetTextureBlendMode(t,SDL_BLENDMODE_NONE)
                || !finished->surfaces[i].publish(t)) return true;
            if (image && !image->crop(*finished->owner,t,a.x-finished->covered.x,
                                       a.y-finished->covered.y)) return true;
        }
        if (finished->owner->remember(v.computed,finished->center))
            image=std::move(next);
        return true;
    }

    void idle(Milton* m,mlt::ComputeCanvas& compute,const mlt::Frame& frame,v3f bg,bool reset,int p) {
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
        int w=frame.width,h=frame.height;
        int x=0,y=0;
        if (covers(frame.view,w,h,x,y) && abs(x-p)<=p/2 && abs(y-p)<=p/2) return;
        auto task=std::make_unique<Job>();
        task->pad=p;
        task->center=frame;
        task->areas[0]={0,0,w+2*p,p};
        task->areas[1]={0,h+p,w+2*p,p};
        task->areas[2]={0,p,p,h};
        task->areas[3]={p+w,p,p,h};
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
