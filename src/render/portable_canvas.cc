#include "integration/sdl3/compute_canvas.h"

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
    };
    std::vector<Entry> entries;
    mlt::Frame frame;
    mlt::ComputeCanvas compute;
    bool gpu = false, sample_pending = false;
    v3f background{};
    bool incomplete = false;

    mlt::Snapshot snapshot(Milton* m)
    {
        auto scene = std::make_shared<mlt::Scene>();
        scene->layers.clear();
        incomplete = false;
        size_t index = 0;
        auto append = [&](const Stroke& stroke, unsigned layer, bool live) {
            if (!stroke.num_points || (stroke.flags & StrokeFlag_CUT)) return;
            if (index == entries.size()) entries.emplace_back();
            auto& e = entries[index++];
            if (live || !e.matches(stroke,layer)) {
                auto value = std::make_shared<mlt::Stroke>();
                value->layer = layer;
                if (!framework_stroke(*value,stroke)) {
                    incomplete = true;
                    e = {};
                    return;
                }
                e = {live ? Stroke{} : stroke,std::move(value)};
            }
            scene->strokes.push_back(e.value);
        };
        for (auto* l=m->canvas->root_layer; l; l=l->next) {
            if (!(l->flags & LayerFlags_VISIBLE) || !l->alpha) continue;
            auto emit = [&](auto&& self, LayerGroup* children, int group, float alpha,
                            LayerEffect* effects, unsigned depth) -> void {
                if (depth > 64) { incomplete = true; return; }
                for (auto* g=children; g; g=g->next)
                    self(self,g->children,g->id,g->alpha,g->effects,depth+1);
                const unsigned id = unsigned(scene->layers.size());
                mlt::Layer layer{id,{},alpha,true};
                layer.depth = depth;
                for (auto* fx=effects; fx; fx=fx->next) if (fx->enabled) {
                    if (fx->type != LayerEffectType_BLUR) { incomplete = true; continue; }
                    auto radius = std::int64_t(fx->blur.original_scale)*fx->blur.kernel_size/2;
                    if (!layer.blur) layer.blur = radius;
                    else layer.extra_blurs.push_back(radius);
                }
                scene->layers.push_back(std::move(layer));
                StrokeIterator iter{};
                for (auto* s=stroke_iter_init(&l->strokes,&iter); s; s=stroke_iter_next(&iter))
                    if (s->group_id == group) append(*s,id,false);
                if (!group && l == m->canvas->working_layer) append(m->working_stroke,id,true);
            };
            emit(emit,l->groups,0,l->alpha,l->effects,0);
        }
        entries.resize(index);
        if (frame.source.scene && scene->strokes == frame.source.scene->strokes) {
            mlt::Bounds dirty;
            if (mlt::raster::changes(*scene,*frame.source.scene,dirty)) return frame.source;
        }
        return {scene,0,scene};
    }
};

static void portable_invalidate(RenderBackend* r)
{
    delete r->portable;
    r->portable = nullptr;
}

static bool portable_sample(RenderBackend* r)
{
    if (!r->portable || !r->sampling_pixels) return false;
    auto& state = *r->portable;
    if (state.sample_pending && !state.compute.read(r->sampling_pixels)) return false;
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
            float a = src[3]/255.f, b = (1-a)*alpha;
            for (int c=0; c<3; ++c)
                out[c] = a+b > 0 ? u8((a*src[c]+b*bg.d[c]*255)/(a+b)+0.5f) : 0;
            out[3] = u8((a+b)*255+0.5f);
        }
    }
}

static bool portable_export(Milton* m, u8* dst, const CanvasView& view, float alpha)
{
    PortableCanvas state;
    auto scene = state.snapshot(m);
    v2i size = view.screen_size;
    if (state.incomplete || !mlt::render(scene,canvas_viewport(view,view.scale),size.w,size.h,state.frame))
        return false;
    portable_composite(state.frame,dst,view.background_color,alpha,{0,0,size.w,size.h});
    return true;
}

static bool render_portable_canvas(Milton* m, i64 scale)
{
    auto* r = m->renderer;
    auto& presenter = vulkan_presenter;
    int w = presenter.width, h = presenter.height;
    if (w <= 0 || h <= 0) return true;
    if (!r->portable) r->portable = new PortableCanvas;
    auto& state = *r->portable;
    auto scene = state.snapshot(m);
    auto view = canvas_viewport(*m->view,scale);
    auto bg = r->preview_background ? r->preview_background_to : m->view->background_color;
    if (state.incomplete) {
        ImGui::GetForegroundDrawList()->AddText({12,40},IM_COL32(255,64,32,255),loc(TXT_incomplete_canvas));
    }
    auto& frame = state.frame;
    bool resized = w != frame.width || h != frame.height || !r->sampling_pixels;
    bool changed = !frame.matches(scene,view,w,h);
    bool full = resized || state.background != bg;
    if (resized) {
        auto* pixels = static_cast<u8*>(realloc(r->sampling_pixels,size_t(w)*h*4));
        if (!pixels) return false;
        r->sampling_pixels = pixels;
    }
    if (full || changed) {
        if (state.compute.init(presenter.renderer,g_compute_canvas_spv,sizeof(g_compute_canvas_spv))
            && state.compute.draw(presenter.compute_target(),scene,view,framework_rgba(bg.r,bg.g,bg.b,1))) {
            frame = {w,h,{},scene,view};
            state.gpu = state.sample_pending = true;
        } else {
            if (state.gpu) {
                frame = {};
                full = true;
            }
            state.gpu = state.sample_pending = false;
            if (!mlt::render(scene,view,w,h,frame)) {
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
    presenter.show_computed = state.gpu;
    state.background = bg;
    r->tile_root = state.incomplete ? nullptr : m->canvas->root_layer;
    r->tile_view = r->sampling_view = *m->view;
    r->sampling_view.screen_size = {w,h};
    r->sampling_view.scale = scale;
    return true;
}
