#include "integration/sdl3/compute_canvas.h"
#include "portable_history.cc"
#include "portable_margin.cc"

static bool portable_init_compute(mlt::ComputeCanvas& compute,mlt::ComputeFinish& finish,
                                  bool precision,bool scaling,SDL_GPUDevice* device) {
    if (!device) device = vulkan_presenter.device();
    auto* cache=&vulkan_presenter.pipelines;
    compute.set_stroke_shader(g_compute_stroke_page_spv,sizeof(g_compute_stroke_page_spv));
    if ((precision || scaling) && !finish.init(device,g_compute_finish_spv,sizeof(g_compute_finish_spv),cache))
        return false;
    return precision
        ? compute.init_device(device,g_compute_canvas16_spv,sizeof(g_compute_canvas16_spv),&finish,cache)
        : compute.init_device(device,g_compute_canvas_spv,sizeof(g_compute_canvas_spv),nullptr,cache);
}
#include "portable_overview.cc"

// Retain immutable stroke data across frames. Only the editor thread reads
// the MLT arena. The rasterizer sees a self-contained framework snapshot.
struct PortableCanvas {
    struct Entry {
        Stroke key;
        mlt::StrokeRef value;

        bool matches(const Stroke& s, unsigned layer) const
        {
            return value && value->layer == layer && key.id == s.id && key.flags == s.flags
                && key.content_revision == s.content_revision && key.num_points == s.num_points
                && key.points == s.points && key.pressures == s.pressures && key.angles == s.angles
                && key.mask == s.mask && key.bristles == s.bristles && brush_equal(key.brush,s.brush);
        }

        // The editor mutates these arrays in place, including on the last
        // point of a stroke. Compare against our immutable copy.
        bool prefix(const Stroke& s,unsigned layer) const
        {
            if (!value || value->layer!=layer || key.flags!=s.flags || key.id!=s.id
                || key.num_points>s.num_points || !brush_equal(key.brush,s.brush)) return false;
            auto& tips = value->brush.bristles;
            if (bool(tips)!=bool(s.bristles) || (tips && (tips->count!=s.bristles->count
                || memcmp(tips->tips,s.bristles->tips,sizeof(mlt::Speckle)*tips->count)))) return false;
            auto* mask = s.mask;
            for (auto& copy : value->masks) {
                if (!mask || copy.inverted!=bool(mask->inverted) || copy.points.size()!=size_t(mask->count)) return false;
                for (int i=0;i<mask->count;++i)
                    if (copy.points[i].x!=mask->points[i].x || copy.points[i].y!=mask->points[i].y) return false;
                mask = mask->parent;
            }
            if (mask) return false;
            float angle = std::atan2(s.brush.shape_axis_y,s.brush.shape_axis_x);
            for (int i=0;i<key.num_points;++i) {
                auto& a = value->samples[i];
                if (a.point.x!=s.points[i].x || a.point.y!=s.points[i].y || a.pressure!=s.pressures[i]
                    || a.tilt!=(s.angles ? s.angles[i] : angle)) return false;
            }
            return true;
        }
    };
    Entry working;
    u64 revision=0;
#if defined(TESTING)
    bool fail_launch=false;
#endif
    std::vector<Entry> entries;
    mlt::Frame frame;
    mlt::ComputeFinish finish;
    mlt::ComputeCanvas compute;

    bool init_compute(bool precision,bool scaling = false,SDL_GPUDevice* device = nullptr) {
        return portable_init_compute(compute,finish,precision,scaling,device);
    }
    // The worker owns compute until joined. Its snapshot contains no MLT
    // arena pointers and it never touches the presenter's SDL textures.
    struct Replay {
        SDL_Thread* thread = nullptr;
        std::atomic_bool stop{false}, done{false};
        PortableCanvas* owner = nullptr;
        SDL_GPUDevice* device = nullptr;
        mlt::Frame request, frame;
        bool opening = false, liquefy = false, settling = false;
        Entry working;
        v3f bg{};
        bool precision = false, gpu = false, success = false;

        static int SDLCALL run(void* context) {
            auto& job = *static_cast<Replay*>(context);
            job.frame = job.request;
            auto& f = job.frame;
            auto scene = f.source;
            auto view = f.view;
            int w = f.width, h = f.height;
            auto bg = job.bg;
            job.gpu = job.device && job.owner->init_compute(job.precision,false,job.device)
                && job.owner->compute.prepare(scene,view,
                framework_rgba(bg.r,bg.g,bg.b,1),w,h,&job.stop,bool(job.working.value));
            if (!job.gpu) f = {};
            job.success = job.gpu || (!job.stop.load() && mlt::render(scene,view,w,h,f,&job.stop,128,job.precision));
            job.done.store(true);
            return 0;
        }

        void join() {
            if (thread) {
                stop.store(true);
                SDL_WaitThread(thread,nullptr);
                thread = nullptr;
            }
        }

        ~Replay() { join(); }
    };
    std::unique_ptr<Replay> replay;

    bool start(RenderBackend* r,const mlt::Snapshot& scene,const mlt::Viewport& view,
               int w,int h,v3f bg,bool opening = false) {
#if defined(TESTING)
        if (fail_launch) return false;
#endif
        auto job = std::make_unique<Replay>();
        job->request = {w,h,{},scene,view};
        job->bg = bg;
        job->precision = r->portable_precision;
        job->opening = opening;
        job->liquefy = (r->flags & RenderBackendFlags_LIQUEFY_EDIT)!=0;
        job->settling = (r->flags & RenderBackendFlags_LIQUEFY_SETTLE)!=0;
        job->working = working;
        job->owner = this;
        job->device = vulkan_presenter.device();
        // The worker can overwrite the native center even on cancellation.
        // The published strips are independent textures, still safe to draw.
        if (margin.image) margin.image->projection_only=true;
        job->thread = SDL_CreateThread(Replay::run,"Canvas replay",job.get());
        if (!job->thread) return false;
        replay = std::move(job);
        r->portable_pending = true;
        r->tile_root = nullptr;
        // The worker may overwrite its scratch output. Sampling a restored
        // camera must use the last published texture until the next publish.
        restored_gpu = gpu;
        return true;
    }
    PortableHistory navigation, history;
    PortableMargin margin;
    PortableOverview overview;
    bool stable = false;
    bool restored_gpu = false;

    bool warp(RenderBackend* r) {
        auto& v = vulkan_presenter;
        if (!finish.init(v.device(),g_compute_finish_spv,sizeof(g_compute_finish_spv),&v.pipelines)) return false;
        if (!v.warp) {
            v.warp = SDL_CreateTexture(v.renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,v.width,v.height);
            if (!v.warp) return false;
            SDL_SetTextureBlendMode(v.warp,SDL_BLENDMODE_NONE);
        }
        auto& dabs = r->liquefy_preview_dabs;
        for (i64 i=0;i<dabs.count;) {
            mlt::ComputeFinish::Params params{};
            while (params.count<32 && i<dabs.count) {
                const auto& dab = dabs[i++];
                if (dab.radius<=0) continue;
                int j = params.count++;
                params.motion[j][0] = dab.center.x;
                params.motion[j][1] = dab.center.y;
                params.motion[j][2] = dab.delta.x;
                params.motion[j][3] = dab.delta.y;
                params.radius[j][0] = dab.radius;
            }
            if (!finish.warp(v.show_warp ? v.warp : v.current(),v.warp,params)) return false;
            v.show_warp = true;
        }
        reset(&dabs);
        r->liquefy_preview_valid = v.show_warp;
        return v.show_warp;
    }

    bool gpu = false, sample_pending = false, rebased_preview = false;
    v3f background{};
    bool incomplete = false;

    std::unique_ptr<PortableCanvas> piece;

    mlt::Snapshot snapshot(Milton* m,const Selection* selection=nullptr,bool selected=false)
    {
        auto scene = std::make_shared<mlt::Scene>();
        scene->layers.clear();
        incomplete = false;
        size_t index = 0;
        bool has_working = false;
        auto append = [&](const Stroke& master, unsigned layer, bool live) {
            Stroke local{};
            const Stroke& stroke = local_dab_geometry(master,local);
            if (!stroke.num_points || (stroke.flags & StrokeFlag_CUT)) return;
            Rect mask_bounds=mask_unbounded_rect();
            if (stroke.mask && !clip_mask_bounds(mask_bounds,stroke.mask)) return;
            if (live) has_working = true;
            else if (index == entries.size()) entries.emplace_back();
            auto& e = live ? working : entries[index++];
            if (live ? e.key.num_points!=stroke.num_points || !e.prefix(stroke,layer) : !e.matches(stroke,layer)) {
                auto value = std::make_shared<mlt::Stroke>();
                value->layer = layer;
                if (!framework_stroke(*value,stroke)) {
                    incomplete = true;
                    e = {};
                    return;
                }
                value->scaled_path=master.large_dab && stroke.points!=master.points &&
                                   !master.large_dab->replay.empty();
                if (stroke.mask) {
                    auto box=value->bounds;
                    box.low.x=max(box.low.x,mask_bounds.left);
                    box.low.y=max(box.low.y,mask_bounds.top);
                    box.high.x=min(box.high.x,mask_bounds.right);
                    box.high.y=min(box.high.y,mask_bounds.bottom);
                    // Leave room for raster AA if only the fringe reaches the mask.
                    if (box.low.x<box.high.x && box.low.y<box.high.y) value->bounds=box;
                }
                if (live) {
                    // The worker request keeps only the scalar comparison
                    // key. All mutable arrays were copied by framework_stroke.
                    e.key = {};
                    e.key.id = stroke.id;
                    e.key.flags = stroke.flags;
                    e.key.brush = stroke.brush;
                    e.key.num_points = stroke.num_points;
                } else e.key = stroke;
                e.value = std::move(value);
            }
            scene->strokes.push_back(e.value);
        };
        for (auto* l=onion_layer(m->renderer,nullptr,m->canvas->root_layer); l; l=onion_layer(m->renderer,l,l->next)) {
            if (!(l->flags & LayerFlags_VISIBLE) || !l->alpha) continue;
            if (selected && l->id!=selection->layer_id) continue;
            auto steps = merge_schedule(l->groups);
            std::vector<std::vector<Stroke*>> ranges(steps.size());
            StrokeIterator iter{};
            int cursor = 0;
            for (auto* s=stroke_iter_init(&l->strokes,&iter); s; s=stroke_iter_next(&iter))
                if (l->shows(*s) && moving_stroke(selection,l,iter.i,cursor)==selected) ranges[s->group_id].push_back(s);
            for (auto step : steps) {
                auto* op = step.op;
                int group = op ? op->id : 0;
                float alpha = op ? op->alpha : l->alpha;
                auto* effects = op ? op->effects : l->effects;
                const unsigned id = unsigned(scene->layers.size());
                mlt::Layer layer{id,{},alpha,true};
                layer.depth = step.depth;
                layer.first = scene->strokes.size();
                layer.keep = step.keep;
                layer.under = step.under;
                for (auto* fx=effects; fx; fx=fx->next) if (fx->enabled) {
                    if (fx->type != LayerEffectType_BLUR) { incomplete = true; continue; }
                    auto radius = std::int64_t(fx->blur.original_scale)*fx->blur.kernel_size/2;
                    if (!layer.blur) layer.blur = radius;
                    else layer.extra_blurs.push_back(radius);
                }
                scene->layers.push_back(std::move(layer));
                for (auto* s : ranges[group]) append(*s,id,false);
                if (!selected && !group && l == m->canvas->working_layer) append(m->working_stroke,id,true);
                scene->layers.back().limit = scene->strokes.size();
            }
        }
        if (!has_working) working = {};
        entries.resize(index);
        if (frame.source.scene && scene->strokes == frame.source.scene->strokes) {
            mlt::Bounds dirty;
            if (mlt::raster::changes(*scene,*frame.source.scene,dirty)) return frame.source;
        }
        if (replay && PortableHistory::same_scene(replay->request,{scene,0,scene}))
            return replay->request.source;
        return {scene,++revision,scene};
    }
};

static void portable_clear_selection(RenderBackend* r)
{
    auto& texture=vulkan_presenter.moving;
    if (texture) SDL_DestroyTexture(texture);
    texture=nullptr;
    if (r->portable) r->portable->piece.reset();
    r->moving_visible=false;
}

void gpu_end_video_frames(RenderBackend* r)
{
    if (!r) return;
    delete r->video_surface;
    r->video_surface=nullptr;
}

void gpu_begin_video_frames(RenderBackend* r)
{
    if (r && r->portable_canvas && !r->video_surface)
        r->video_surface=new PortableCanvas;
}

static void portable_invalidate(RenderBackend* r)
{
    gpu_end_video_frames(r);
    if (r->portable_canvas) {
        portable_clear_selection(r);
        vulkan_presenter.projections.clear();
        gpu_clear_liquefy_preview(r);
    }
    r->portable_pending = false;
    delete r->portable;
    r->portable = nullptr;
}

// A scale boundary changes the geometry grid, but the published pixels
// still describe the same drawing. Reproject only the presentation camera.
// Worker snapshots, exact tile keys and exports keep their own coordinates.
void gpu_rebase_zoom(RenderBackend* r, CanvasState* canvas, v2l pivot, double ratio)
{
    auto remap = [&](auto& x,auto& y,auto& scale) {
        double dx = mlt::distance_axis(x,pivot.x)*ratio;
        double dy = mlt::distance_axis(y,pivot.y)*ratio;
        double units = scale*ratio;
        if (!(fabs(dx)<0x1p52 && fabs(dy)<0x1p52 && units>=1 && units<=INT32_MAX)) return false;
        x=llround(dx);
        y=llround(dy);
        scale=llround(units);
        return true;
    };
    if (r->portable_canvas && r->portable && !vulkan_presenter.opening && !r->moving) {
        auto& state=*r->portable;
        auto& view=state.frame.view;
        if (state.frame.source.scene && remap(view.center.x,view.center.y,view.units_per_pixel)) {
            // Immutable snapshots and revision checks reject old jobs.
            // Keep the compute pipelines and current presentation texture.
            state.stable=false;
            state.rebased_preview=true;
            // Preserve filtered overview textures under the existing
            // two-image budget. They are never used for exact restores.
            auto& overview=state.overview;
            if (overview.job) overview.job->stop.store(true);
            for (auto* slot : {&overview.local,&overview.world}) {
                if (!*slot) continue;
                auto& image=(*slot)->frame;
                auto& old=image.view;
                if (image.source.scene.get()!=state.frame.source.scene.get() ||
                    !remap(old.center.x,old.center.y,old.units_per_pixel)) slot->reset();
            }
            overview.world_checked=bool(overview.world);
            overview.rebased=true;
            state.margin.image.reset();
            if (state.replay) state.replay->stop.store(true);
            vulkan_presenter.projections.clear();
            gpu_release_geometry(r,canvas,true);
            return;
        }
    } else if (r->canvas_worker && r->tiles && !r->moving) {
        auto* cache=r->tiles;
        gpu_capture_navigation(r);
        auto& view=cache->navigation_view;
        if (cache->navigation_valid && remap(view.pan_center.x,view.pan_center.y,view.scale)) {
            // Keep bounded, filtered history for peripheral coverage on
            // zoom out. Demote every carried texture to projection-only.
            auto* worker=r->canvas_worker;
            for (i64 i=worker->history.count;i-- > 0;) {
                auto& entry=worker->history[i];
                auto& old=entry.view;
                if (!remap(old.pan_center.x,old.pan_center.y,old.scale))
                    canvas_raster_remove(worker,i);
                else entry.preview=true;
            }
            canvas_worker_invalidate(r,true);
            cache->rebased_preview=true;
            cache->capture_ready=false;
            cache->display_valid=false;
            free(r->sampling_pixels);
            r->sampling_pixels=nullptr;
            gpu_release_geometry(r,canvas,true);
            return;
        }
    }
    gpu_free_strokes(r,canvas);
}

static bool portable_sample(RenderBackend* r)
{
    if (!r->portable || r->portable_pending || r->portable->replay || !r->sampling_pixels || r->liquefy_preview_valid || !vulkan_presenter.projections.empty()) return false;
    auto& state = *r->portable;
    if (state.sample_pending && !state.compute.read(r->sampling_pixels,state.restored_gpu ? vulkan_presenter.computed : nullptr)) return false;
    state.sample_pending = false;
    return true;
}

static void portable_composite(const mlt::Frame& frame, u8* dst, v3f bg, float alpha, SDL_Rect area)
{
    for (int y=area.y; y<area.y+area.h; ++y) {
        size_t offset = 4*(size_t(y)*frame.width+area.x);
        auto* src = frame.pixels.data()+offset;
        auto* out = dst+offset;
        for (int x=0; x<area.w; ++x,src+=4,out+=4) {
            if (!frame.precise.empty()) {
                auto* wide = frame.precise.data()+offset+4*x;
                float a = wide[3]/65535.f, b = (1-a)*alpha;
                // Ordered dithering at the last conversion to display bytes.
                static const int threshold[] = {0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
                float t = (threshold[(y%4)*4+(area.x+x)%4]+0.5f)/16;
                for (int c=0;c<3;++c)
                    out[c] = a+b>0 ? u8((a*wide[c]/65535.f+b*bg.d[c])*255/(a+b)+t) : 0;
                out[3] = u8((a+b)*255+0.5f);
                continue;
            }
            float a = src[3]/255.f, b = (1-a)*alpha;
            for (int c=0; c<3; ++c)
                out[c] = a+b > 0 ? u8((a*src[c]+b*bg.d[c]*255)/(a+b)+0.5f) : 0;
            out[3] = u8((a+b)*255+0.5f);
        }
    }
}

static bool portable_export(Milton* m, u8* dst, const CanvasView& view, float alpha,
                            v2i resolution = {},double crop_w = 0,double crop_h = 0,
                            double ox = 0,double oy = 0,const mlt::ExportClip* clip=nullptr)
{
    PortableCanvas scratch;
    auto* video = resolution.w>0 ? nullptr : m->renderer->video_surface;
    auto& state = video ? *video : scratch;
    auto scene = state.snapshot(m);
    v2i size = view.screen_size;
    if (state.incomplete) return false;
    auto viewport = canvas_viewport(view,view.scale);
    bool precise = m->renderer->portable_precision;
    bool scaling = resolution.w>0;
    auto bg = view.background_color;
    if (!scaling) {
        resolution=size;
        crop_w=size.w;
        crop_h=size.h;
    }
    if (state.init_compute(precise,true)
        && state.compute.export_pixels(dst,scene,viewport,framework_rgba(bg.r,bg.g,bg.b,alpha),
            size.w,size.h,&state.finish,resolution.w,resolution.h,crop_w,crop_h,ox,oy,true,clip)) {
        if (video) state.frame.source=scene;
        return true;
    }
    // The image exporter retries at native resolution before CPU resampling.
    if (scaling || !mlt::render(scene,viewport,size.w,size.h,state.frame,nullptr,128,precise))
        return false;
    portable_composite(state.frame,dst,view.background_color,alpha,{0,0,size.w,size.h});
    return true;
}

static bool portable_draw_selection(Milton* m,const mlt::Viewport& view)
{
    auto* r=m->renderer;
    auto& v=vulkan_presenter;
    auto& piece=r->portable->piece;
    if (!piece) piece=std::make_unique<PortableCanvas>();
    auto scene=piece->snapshot(m,r->moving,true);
    if (v.moving && piece->frame.matches(scene,view,v.width,v.height)) return true;
    if (!v.moving) {
        v.moving=SDL_CreateTexture(v.renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,v.width,v.height);
        if (!v.moving || !SDL_SetTextureBlendMode(v.moving,SDL_BLENDMODE_BLEND)) return false;
    }
    if (piece->init_compute(r->portable_precision) && piece->compute.draw(v.moving,scene,view,0)) {
        piece->frame={v.width,v.height,{},scene,view};
        return true;
    }
    return mlt::render(scene,view,v.width,v.height,piece->frame)
        && SDL_UpdateTexture(v.moving,nullptr,piece->frame.pixels.data(),v.width*4);
}

static bool render_portable_canvas(Milton* m, i64 scale)
{
    auto* r = m->renderer;
    auto& presenter = vulkan_presenter;
    int w = presenter.width, h = presenter.height;
    if (w <= 0 || h <= 0) return true;
    if (!r->portable) r->portable = new PortableCanvas;
    auto& state = *r->portable;
    presenter.projections.clear();
    auto view = canvas_viewport(*m->view,scale);
    auto bg = r->preview_background ? r->preview_background_to : m->view->background_color;
    presenter.background = {bg.r,bg.g,bg.b,1};
    r->tile_view = *m->view;
    r->tile_view.scale = scale;
    r->tile_working = &m->working_stroke;
    gpu_draw_open_preview(r,SDL_GetTicks());
    // Present the saved image before potentially expensive first-frame replay.
    if (presenter.opening && !r->opening.presented) return true;

    if (state.replay && state.replay->opening) {
        if (!presenter.opening) state.replay->stop.store(true);
        if (!state.replay->done.load()) return true;
        if (!presenter.opening) state.replay.reset();
        r->portable_pending = false;
    }
    auto& frame = state.frame;
    if (frame.width!=w || frame.height!=h) {
        // Resize destroys the presenter's textures. No previous camera
        // can be sampled until the new surface has actually been published.
        frame={};
        state.stable=state.gpu=false;
        presenter.waiting_for_canvas=true;
        state.navigation.trim(0);
        state.history.trim(0);
    }
    const bool liquefy = (r->flags & RenderBackendFlags_LIQUEFY_EDIT)!=0;
    auto& margin=state.margin;
    int pad=PortableMargin::fit(w,h,min(u64(64*1024*1024),r->navigation_cache_budget/2));
    u64 cost=PortableMargin::bytes(w,h,pad);
    bool enabled=m->platform && pad>0 && cost<=r->navigation_cache_budget/2
        && cost<=64*1024*1024 && !presenter.opening && !r->moving && !liquefy;
    auto& overview=state.overview;
    bool allow_overview=enabled && r->navigation_cache_budget>=2*PortableOverview::capacity
        && !r->preview_background && !(r->flags & RenderBackendFlags_LIQUEFY_DRAG);
    if (!allow_overview) overview.clear();
    u64 navigation_budget=r->navigation_cache_budget-(allow_overview ? PortableOverview::capacity : 0);
    u64 budget=navigation_budget;
    if (enabled && (margin.image || margin.job)) budget-=cost;
    state.navigation.trim(budget);
    state.history.trim(r->stroke_budget);
    // Edge jobs use separate surfaces. A drag can sample the published
    // center immediately while cancellation drains in the background.
    const bool same_surface = !r->preview_background && !presenter.opening
        && !(r->flags & (RenderBackendFlags_HISTORY_CHANGED | RenderBackendFlags_SELECTION_TRANSFORMING
                         | RenderBackendFlags_NAVIGATION_PREVIEW))
        && frame.same_view(view,w,h) && state.background==bg;
    const bool dragging = same_surface && (r->flags & RenderBackendFlags_LIQUEFY_DRAG);
    // Motion resumed before the correction arrived. Keep the displayed warp
    // and queue its new dabs until the worker releases the compute resources.
    if (dragging && presenter.show_warp && state.replay && state.replay->settling) {
        state.replay->stop.store(true);
        if (!state.replay->done.load()) return true;
        state.replay.reset();
        r->portable_pending=false;
    }
    if (!state.replay && dragging && state.warp(r)) {
        if (margin.job) margin.poll(true);
        r->tile_root = nullptr;
        return true;
    }
    // Keep the last warp on screen through a pause or pen-up. Publishing
    // the old, unwarped camera here would snap back during long blur jobs.
    const bool hold_warp = same_surface && presenter.show_warp && !dragging && !liquefy
        && !r->moving && !m->working_stroke.num_points
        && ((r->flags & RenderBackendFlags_LIQUEFY_SETTLE) || m->current_mode==MiltonMode::LIQUEFY);
    if (!hold_warp) gpu_clear_liquefy_preview(r);
    // The in-flight edit owns an immutable snapshot. Coalesce newer dabs
    // until it completes instead of repeatedly copying dense mask chains.
    if (liquefy && !r->moving && state.replay && state.replay->liquefy &&
        !state.replay->done.load() && state.replay->request.same_view(view,w,h)
        && frame.same_view(view,w,h) && state.replay->bg==bg && !presenter.opening) {
        r->tile_root=nullptr;
        return true;
    }
    // Coalesce wheel events before rebuilding the immutable stroke list.
    // Only reuse a full-screen projection during active camera motion.
    if (state.rebased_preview) {
        if ((r->flags & RenderBackendFlags_CANVAS_TRANSFORMING) &&
            (r->flags & RenderBackendFlags_NAVIGATION_PREVIEW) &&
            !(r->flags & RenderBackendFlags_HISTORY_CHANGED) &&
            !r->moving && !m->working_stroke.num_points && !liquefy &&
            frame.width==w && frame.height==h && state.background==bg &&
            frame.view.units_per_pixel<=2*view.units_per_pixel &&
            PortableHistory::project(frame,presenter.current(),view) &&
            presenter.projections.back().covers_screen) {
            r->tile_root=nullptr;
            return true;
        }
        presenter.projections.clear();
        state.rebased_preview=false;
    }
    auto scene = state.snapshot(m,r->moving);
    if (overview.rebased) {
        if (r->moving || m->working_stroke.num_points || liquefy ||
            (r->flags & RenderBackendFlags_HISTORY_CHANGED)) overview.clear();
        else {
            for (auto* image : {overview.local.get(),overview.world.get()})
                if (image) image->frame.source=scene;
        }
        overview.rebased=false;
    }
    if (allow_overview) overview.poll(scene,view,w,h,bg);
    if (margin.job) {
        bool discard=!enabled || margin.job->pad!=pad || !frame.matches(scene,view,w,h) || state.background!=bg
            || m->working_stroke.num_points || r->preview_background || state.incomplete
            || (r->flags & RenderBackendFlags_LIQUEFY_DRAG);
        if (!margin.poll(discard) && (discard || margin.job->stop.load())) {
            r->portable_pending=true;
            r->tile_root=nullptr;
            if (!frame.same_view(view,w,h)) {
                overview.project(view);
                PortableHistory::project(frame,presenter.current(),view);
            }
            return true;
        }
        r->portable_pending=false;
    }
    if (!enabled) {
        margin.image.reset();
        margin.armed=false;
    }
    if (presenter.opening && r->opening.replay_pending) {
        if (state.replay) {
            auto job = std::move(state.replay);
            job->join();
            auto& loaded = job->frame;
            if (job->success && loaded.same_view(view,w,h) && job->bg==bg
                && PortableHistory::same_scene(loaded,scene)) {
                auto* pixels = static_cast<u8*>(realloc(r->sampling_pixels,size_t(w)*h*4));
                if (!pixels) return false;
                r->sampling_pixels = pixels;
                if (job->gpu) {
                    if (!state.compute.publish(presenter.compute_target())) return false;
                } else {
                    portable_composite(loaded,pixels,bg,1,{0,0,w,h});
                    if (!SDL_UpdateTexture(presenter.canvas,nullptr,pixels,w*4)) return false;
                }
                frame = std::move(loaded);
                frame.source = scene;
                state.background = bg;
                state.gpu = state.sample_pending = job->gpu;
            } else if (!job->success) {
                gpu_cancel_open_preview(r);
            }
        } else {
            if (state.start(r,scene,view,w,h,bg,true)) return true;
        }
        r->opening.replay_pending = false;
        if (frame.width==w && frame.height==h) presenter.waiting_for_canvas=false;
    }
    if (state.incomplete) {
        ImGui::GetForegroundDrawList()->AddText({12,40},IM_COL32(255,64,32,255),loc(TXT_incomplete_canvas));
    }
    bool resized = w != frame.width || h != frame.height || !r->sampling_pixels;
    bool changed = !frame.matches(scene,view,w,h);
    bool full = resized || state.background != bg;
    if (resized) {
        auto* pixels = static_cast<u8*>(realloc(r->sampling_pixels,size_t(w)*h*4));
        if (!pixels) return false;
        r->sampling_pixels = pixels;
    }
    const bool stable = !liquefy && !m->working_stroke.num_points && !r->preview_background && !state.incomplete;
    const bool navigating = !resized && !frame.same_view(view,w,h) && state.stable
        && state.background==bg && scene.scene==frame.source.scene;
    int mx=0,my=0;
    bool covered=navigating && margin.covers(view,w,h,mx,my);
    // A zoom cannot crop a native strip, but the old camera and its
    // strips remain valid projections until the replacement is published.
    if (margin.image && (margin.image->pad!=pad || !stable || !state.gpu || resized || state.background!=bg
        || frame.source.scene.get()!=scene.scene.get()
        || frame.view.rotation!=view.rotation || frame.view.mirrored!=view.mirrored)) {
        margin.image.reset();
        covered=false;
    }
    auto project = [&]() {
        if (resized) return;
        // Keep drawing the old camera while a newer snapshot is prepared.
        // The presentation texture is independent of the worker's storage.
        overview.project(view);
        for (const auto& image : state.navigation.images)
            if (image->background==bg && PortableHistory::unaffected(image->frame,scene))
                PortableHistory::project(image->frame,image->texture,view);
        if (margin.image) for (int i=0;i<4;++i) {
            const auto& a=margin.image->areas[i];
            mlt::Frame strip{a.w,a.h,{},margin.image->frame.source,margin.image->frame.view};
            strip.view.anchor.x-=a.x;
            strip.view.anchor.y-=a.y;
            PortableHistory::project(strip,margin.image->textures[i],view);
        }
        PortableHistory::project(frame,presenter.current(),view);
        auto& layers=presenter.projections;
        canvas_order_views(layers,[](const auto& a,const auto& b) {
            return a.scale_error>b.scale_error;
        });
        for (size_t i=layers.size();i>1;--i) {
            if (layers[i-1].covers_screen) {
                layers.erase(layers.begin(),layers.begin()+i-1);
                break;
            }
        }
        r->tile_root = nullptr;
    };
    std::unique_ptr<PortableCanvas::Replay> completed;
    bool retry_sync = false;
    bool intermediate = false;
    const bool async = !presenter.opening;
    if (state.replay) {
        auto& task = *state.replay;
        bool same_camera = task.request.same_view(view,w,h) && task.bg==bg;
        bool current = same_camera && PortableHistory::same_scene(task.request,scene);
        // Let a growing stroke finish its previous samples. Otherwise a
        // continuous stream of pen packets could starve presentation.
        if (!current && same_camera && async && task.working.value && state.working.value) {
            auto& old = *task.request.source.scene;
            auto& next = *scene.scene;
            mlt::Bounds ignored;
            intermediate = old.strokes.size()==next.strokes.size()
                && task.working.prefix(m->working_stroke,state.working.value->layer)
                && mlt::raster::changes(old,next,ignored);
            for (size_t i=0;intermediate && i<old.strokes.size();++i)
                intermediate = old.strokes[i]==next.strokes[i]
                    || (old.strokes[i]==task.working.value && next.strokes[i]==state.working.value);
        }
        if (!current && same_camera && async && task.liquefy && liquefy) {
            mlt::Bounds ignored;
            intermediate = task.request.source.scene->strokes.size()==scene.scene->strokes.size()
                && mlt::raster::changes(*task.request.source.scene,*scene.scene,ignored);
        }
        if (!current && !intermediate) task.stop.store(true);
        if (!task.done.load() && async) {
            if (!frame.same_view(view,w,h)) project();
            return true;
        }
        bool cancelled=task.stop.load();
        task.join();
        r->portable_pending = false;
        if ((current || intermediate) && task.success && !cancelled) completed = std::move(state.replay);
        else {
            intermediate = false;
            retry_sync = current && !cancelled;
            state.replay.reset();
        }
    }
    if (!changed && margin.image && margin.image->projection_only) {
        margin.image.reset();
        margin.armed=false;
        covered=false;
    }
    if (covered && margin.image->crop(state.compute,presenter.computed,mx,my)) {
        frame={w,h,{},scene,view};
        state.sample_pending=state.restored_gpu=true;
    } else if (full || changed) {
        auto cached = stable ? state.navigation.take(scene,view,bg,w,h) : nullptr;
        if (stable && !cached) cached = state.history.take(scene,view,bg,w,h);
        if (async && !cached && !completed && !retry_sync && state.start(r,scene,view,w,h,bg)) {
            if (!frame.same_view(view,w,h)) project();
            return true;
        }
        margin.image.reset();
        if (state.stable && !resized && !r->preview_background && state.background==bg) {
            auto& cache = navigating ? state.navigation : state.history;
            if (cache.store(frame,state.gpu,state.background,
                            navigating ? navigation_budget : r->stroke_budget)) full = true;
        }
        state.restored_gpu = false;
        if (cached) {
            frame = std::move(cached->frame);
            frame.source = scene;
            state.gpu = state.sample_pending = state.restored_gpu = cached->gpu;
            std::swap(cached->texture,state.gpu ? presenter.computed : presenter.canvas);
            if (!state.gpu) portable_composite(frame,r->sampling_pixels,bg,1,{0,0,w,h});
        } else if (completed) {
            frame = std::move(completed->frame);
            state.gpu = state.sample_pending = completed->gpu;
            if (state.gpu) {
                if (!state.compute.publish(presenter.compute_target())) return false;
            } else {
                portable_composite(frame,r->sampling_pixels,bg,1,{0,0,w,h});
                if (!SDL_UpdateTexture(presenter.canvas,nullptr,r->sampling_pixels,w*4)) return false;
            }
        } else if (state.init_compute(r->portable_precision)
            && state.compute.draw(presenter.compute_target(),scene,view,framework_rgba(bg.r,bg.g,bg.b,1))) {
            frame = {w,h,{},scene,view};
            state.gpu = state.sample_pending = true;
        } else {
            if (state.gpu) {
                frame = {};
                full = true;
            }
            state.gpu = state.sample_pending = false;
            if (!mlt::render(scene,view,w,h,frame,nullptr,128,r->portable_precision)) {
                r->tile_root = nullptr;
                free(r->sampling_pixels);
                r->sampling_pixels = nullptr;
                ImGui::GetForegroundDrawList()->AddText({12,65},IM_COL32(255,64,32,255),loc(TXT_canvas_limit));
                return true;
            }
            if (full || frame.rendered_tiles) {
                auto u = frame.update;
                SDL_Rect area = full ? SDL_Rect{0,0,w,h} : SDL_Rect{u.left,u.top,u.right-u.left,u.bottom-u.top};
                portable_composite(frame,r->sampling_pixels,bg,1,area);
                auto* source = r->sampling_pixels + 4*(size_t(area.y)*w+area.x);
                if (!SDL_UpdateTexture(presenter.canvas,&area,source,w*4)) return false;
            }
        }
    }
    if (hold_warp) gpu_clear_liquefy_preview(r);
    if (r->moving) {
        if (!portable_draw_selection(m,view)) return false;
        r->moving_visible=true;
    } else if (state.piece) portable_clear_selection(r);
    if (enabled && stable && state.gpu && !intermediate && !(r->flags & RenderBackendFlags_LIQUEFY_DRAG)) {
        if (allow_overview && !m->working_stroke.num_points)
            overview.idle(m,frame,bg,changed || full || !state.stable,r->portable_precision);
        margin.idle(m,state.compute,frame,bg,changed || full || !state.stable,pad);
        if (margin.job) state.navigation.trim(navigation_budget-cost);
    }
    // A cut background is a transient presentation surface, never an undo
    // or navigation target once the complete stroke list returns.
    state.stable = stable && !r->moving;
    presenter.waiting_for_canvas=false;
    presenter.show_computed = state.gpu;
    state.background = bg;
    r->tile_root = state.incomplete ? nullptr : m->canvas->root_layer;
    r->tile_view = r->sampling_view = *m->view;
    r->sampling_view.screen_size = {w,h};
    r->sampling_view.scale = scale;
    if (intermediate) {
        if (state.start(r,scene,view,w,h,bg)) return true;
        // A failed thread launch uses the synchronous path on retry.
        return render_portable_canvas(m,scale);
    }
    return true;
}

// Overlap pipeline creation with file I/O and the saved preview. A failed
// launch or compile leaves the normal on-demand initialization available.
void VulkanPresenter::prewarm(bool precision)
{
    if (warmer || !pipelines.device) return;
    warm_precision=precision;
    warmer=SDL_CreateThread([](void* ptr) -> int {
        auto* v=static_cast<VulkanPresenter*>(ptr);
        PortableCanvas temp;
        return temp.init_compute(v->warm_precision,true,v->pipelines.device) ? 0 : 1;
    },"Canvas pipelines",this);
}
