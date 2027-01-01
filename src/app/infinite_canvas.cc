// SPDX-License-Identifier: GPL-3.0-or-later
#include "canvas/viewport/scale_frame.h"
#include "canvas/viewport/large_dab.cc"
#include "canvas/viewport/large_mask.cc"

struct FrameIndex;

// The editor and GPU both work on an integer window into the document.
// A point buffer identifies geometry across layer moves, cut and undo.
// Keep its unrounded coordinates until an edit changes the window copy.
struct InfiniteCanvas {
    using Frame = mlt::experimental::ScaleFrame;
    using Axis = mlt::experimental::Axis;
    // Long paths carry a sparse hierarchy over contiguous sample ranges.
    // Equal projected endpoints of a range's bounding box prove that every
    // sample in the range rounds to the same location. This also handles
    // geometry entirely beyond one corner of the local coordinate window.
    struct Range {
        Rect bounds;
        i32 left = -1, right = -1;
    };
    // A camera step usually maps the entire source grid to integer target
    // coordinates. Split the origin once per grid, keeping the pivot in
    // source units so a far-away center cancels before multiplication.
    struct Projection {
        v2l pivot{};
        double scale = 1, offset_x = 0, offset_y = 0;
        bool ready = false, integral = false;
        u32 source = 0, target = 0;

        Projection() = default;
        Projection(const Frame& a,const Frame& b) {
            i64 gap = i64(a.level)-b.level;
            if (gap < -4) return; // Use range collapse for distant overviews.
            // At five or more levels of magnification, one source unit
            // already exceeds the entire local window. Only the sample at
            // the pivot can be in range, so saturate scale and offset.
            scale = gap>=5 ? 0x1p60 : factor(a.level,b.level);
            auto split = [&](Axis delta,i64& center,double& offset) {
                for (auto [power,digit] : delta.components()) {
                    i64 shift = power-a.level;
                    if (shift < 0) continue;
                    if (shift > 4) return false;
                    center += i64(digit)*(i64(1)<<(12*shift));
                }
                delta.add(a.level,-center);
                offset = clamp(delta.relative(b.level),-double(limit),double(limit));
                return true;
            };
            ready = split(b.origin.x-a.origin.x,pivot.x,offset_x)
                 && split(b.origin.y-a.origin.y,pivot.y,offset_y);
            integral = gap>=0 && trunc(offset_x)==offset_x && trunc(offset_y)==offset_y;
        }

        v2l apply(v2l point) const {
            auto axis = [&](i64 p,i64 center,double offset) {
                double value = mlt::distance_axis(p,center)*scale-offset;
                return integral ? i64(clamp(value,-double(limit),double(limit))) : bounded(value);
            };
            return {axis(point.x,pivot.x,offset_x),axis(point.y,pivot.y,offset_y)};
        }
    };
    Projection projection;

    struct Source {
        u32 frame = 0;
        u64 pass = 0;
        i64 radius = 0, displayed_radius = 0;
        std::vector<v2l> original, displayed;
        std::vector<Range> ranges;

        i32 index(i32 start, i32 count) {
            i32 node = (i32)ranges.size();
            ranges.emplace_back();
            if (count<=64) ranges[node].bounds=bounding_rect_for_points(original.data()+start,count);
            else {
                i32 left=index(start,count/2), right=index(start+count/2,count-count/2);
                ranges[node]={rect_union(ranges[left].bounds,ranges[right].bounds),left,right};
            }
            return node;
        }

        void project_range(v2l* p,i32 start,i32 n,i32 node,const Frame& a,const Frame& b,const Projection& map) const {
            if (node>=0) {
                const auto& entry=ranges[node];
                Rect box=entry.bounds;
                auto endpoint=[&](v2l q) { return map.ready ? map.apply(q) : convert(q,a,b); };
                v2l lo=endpoint({box.left,box.top}), hi=endpoint({box.right,box.bottom});
                if (lo==hi) {
                    std::fill_n(p+start,n,lo);
                    return;
                }
                if (entry.left>=0) {
                    project_range(p,start,n/2,entry.left,a,b,map);
                    project_range(p,start+n/2,n-n/2,entry.right,a,b,map);
                    return;
                }
            }
            for (int i=start; i<start+n; ++i) p[i]=map.ready ? map.apply(original[i]) : convert(original[i],a,b);
        }

        bool matches(v2l* points, i32 n, i64 r) const {
            return displayed_radius == r && displayed.size() == size_t(n)
                && !memcmp(displayed.data(),points,sizeof(v2l)*n);
        }
    };
    std::map<StrokeList*, std::shared_ptr<struct FrameIndex>> indices;
    std::map<v2l*, Source> sources;
    std::map<v2l*, LargeDab> dabs;
    std::map<v2l*, LargeMask> clips;
    std::vector<Frame> frames{Frame{}};
    u32 current = 0;
    u64 pass = 0;
    static constexpr i64 limit = i64(1)<<52;

    static i64 bounded(double n) {
        if (std::isnan(n)) return 0;
        return n >= limit ? limit : n <= -limit ? -limit : (i64)llround(n);
    }

    static double factor(i32 from, i32 to) {
        i64 gap = i64(from)-to;
        return std::ldexp(1.0, int(clamp(gap, i64(-84), i64(84))*12));
    }

    static v2l convert(v2l p, const Frame& from, const Frame& to) {
        auto pos = from.at({p.x,p.y});
        return {bounded((pos.x-to.origin.x).relative(to.level)),
                bounded((pos.y-to.origin.y).relative(to.level))};
    }

    const Source* lookup(v2l* p, i32 n, i64 radius) const {
        auto it = sources.find(p);
        return it != sources.end() && it->second.matches(p,n,radius) ? &it->second : nullptr;
    }

    // One affine map for the whole selection. A rounded preview point is
    // unsuitable as an anchor: a half-unit error here spans 2048 units one
    // grid down. Keep both handle centers exact in sparse world coordinates.
    struct Transform {
        using Position=mlt::experimental::Position;
        Position center, destination;
        double xx,xy,yx,yy,radial;
        struct Grid { v2l pivot; u32 target; };
        std::map<u32,Grid> grids;

        Transform(const Frame& view,v2l base,double x0,double y0,double x,double y,
                  double a,double b,double c,double d,double scale)
            : xx(a),xy(b),yx(c),yy(d),radial(scale) {
            Axis unit;
            unit.add(view.level,1);
            auto p=view.at({base.x,base.y});
            center={p.x+unit.scaled(x0),p.y+unit.scaled(y0)};
            destination={p.x+unit.scaled(x),p.y+unit.scaled(y)};
        }

        Position apply(const Position& p) const {
            auto dx=p.x-center.x,dy=p.y-center.y;
            return {destination.x+dx.scaled(xx)+dy.scaled(xy),
                    destination.y+dx.scaled(yx)+dy.scaled(yy)};
        }
    };

    void commit_transform(v2l* live,v2l* before,v2l* after,int n,i64 r0,i64 r1,Transform& t) {
        auto it=sources.find(live);
        if (it==sources.end() || !it->second.matches(before,n,r0)) return;
        indices.clear();
        Source s=it->second;
        if (before!=live) sources[before]=s;
        bool translation=t.xx==1 && t.yy==1 && !t.xy && !t.yx;
        if (frames[s.frame].level>frames[current].level && !translation) return;

        // Reuse a single transformed origin per source grid, including for
        // clip polygons. Only the final sample offsets round to native units.
        auto [grid,inserted]=t.grids.try_emplace(s.frame);
        if (inserted) {
            const auto& a=frames[s.frame];
            v2l pivot=translation ? v2l{} : s.original[0];
            auto origin=t.apply(a.at({pivot.x,pivot.y}));
            grid->second={pivot,intern({origin,a.level})};
        }
        auto [pivot,target]=grid->second;
        if (!translation) {
            for (auto& point:s.original) {
                double x=canvas_coordinate_difference(point.x,pivot.x);
                double y=canvas_coordinate_difference(point.y,pivot.y);
                double u=x*t.xx+y*t.xy,v=x*t.yx+y*t.yy;
                if (!(fabs(u)<0x1p63 && fabs(v)<0x1p63)) return;
                point={i64(llround(u)),i64(llround(v))};
            }
            if (s.radius) {
                if (!(s.radius*t.radial<0x1p63)) return;
                s.radius=max(i64(1),i64(llround(s.radius*t.radial)));
            }
        }
        s.ranges.clear();
        s.frame=target;
        s.displayed.assign(after,after+n);
        s.displayed_radius=r1;
        sources[after]=s;
        if (before!=live) sources[live]=std::move(s);
    }

    std::map<v2l*,std::vector<double>> warp_parameters;

    // Restore the displacement lost to rounding, interpolating that
    // residual along the original segment for every inserted sample.
    void commit_warp(const Stroke& before,Stroke& after) {
        if (!before.num_points || before.points==after.points) return;
        auto* source=lookup(before.points,before.num_points,before.brush.radius);
        if (!source || source->frame==current) return;
        auto& native=frames[source->frame];
        auto& view=frames[current];
        if (native.level>view.level) return;
        auto& params=warp_parameters[before.points];
        if (params.empty() ? before.num_points!=after.num_points : params.size()!=size_t(after.num_points)) return;
        auto origin=native.origin;
        auto shift=[&](Axis& axis,i64 p,i64 q) {
            Axis delta;
            delta.add(view.level,p);
            axis.add(view.level,q);
            axis=axis-delta;
        };
        shift(origin.x,before.points[0].x,after.points[0].x);
        shift(origin.y,before.points[0].y,after.points[0].y);
        Source result;
        result.original.resize(after.num_points);
        for (int i=0;i<after.num_points;++i) {
            double parameter=params.empty() ? double(i) : params[i];
            int j=int(parameter);
            double t=parameter-j;
            if (j<0 || j>=before.num_points || (t && j+1>=before.num_points)) return;
            auto axis=[&](bool vertical,i64& value) {
                auto at=[&](v2l p) { return vertical ? p.y : p.x; };
                Axis delta;
                delta.add(view.level,at(after.points[i]));
                auto residual=[&](int k) {
                    Axis exact,displayed;
                    exact.add(native.level,at(source->original[k]));
                    displayed.add(view.level,at(before.points[k]));
                    return exact-displayed;
                };
                auto d=residual(j);
                if (t) d=d+(residual(j+1)-d).scaled(t);
                Axis old;
                old.add(native.level,at(source->original[j]));
                auto offset=delta+d-old+(vertical ? native.origin.y-origin.y : native.origin.x-origin.x);
                return canvas_add_integral_offset(at(source->original[j]),round(offset.relative(native.level)),&value);
            };
            if (!axis(false,result.original[i].x) || !axis(true,result.original[i].y)) return;
        }
        result.radius=source->radius;
        result.displayed_radius=after.brush.radius;
        result.displayed.assign(after.points,after.points+after.num_points);
        result.frame=intern({origin,native.level});
        indices.clear();
        sources[after.points]=std::move(result);
        after.large_dab=nullptr;
    }

    void restore_transform(v2l* live, v2l* saved, int n, i64 r) {
        indices.clear();
        if (auto* s=lookup(saved,n,r)) sources[live] = *s;
        else sources.erase(live);
    }

    static void effects(LayerEffect* e,i32 from,i32 to) {
        for (; e; e=e->next) {
            if (e->type!=LayerEffectType_BLUR) continue;
            if (!e->source_scale) {
                e->source_scale = e->blur.original_scale;
                e->source_level = from;
            }
            double size = e->source_scale*factor(e->source_level,to);
            e->blur.original_scale = i32(llround(clamp(size,1.0,double(INT32_MAX))));
        }
    }

    bool projected(Layer* l) const {
        StrokeIterator it{};
        for (auto* st=stroke_iter_init(&l->strokes,&it); st; st=stroke_iter_next(&it)) {
            auto* s = lookup(st->points,st->num_points,st->brush.radius);
            if (s && s->frame!=current) return true;
            for (auto* mask=st->mask; mask; mask=mask->parent) {
                auto* shape = lookup(mask->points,mask->count,0);
                if (shape && shape->frame!=current) return true;
            }
        }
        return false;
    }

    void project(v2l* p, i32 n, i64& r, u32 from, u32 to) {
        if (!p || n<=0) return;
        Source& s = sources[p];
        // A cut can leave both a live stroke and a history item referencing
        // the same sample array. Rebase that array exactly once per traversal.
        if (pass && s.pass==pass) {
            r = s.displayed_radius;
            return;
        }
        s.pass = pass;
        if (!s.matches(p,n,r)) {
            s.frame = from;
            s.original.assign(p,p+n);
            s.ranges.clear();
            s.radius = r;
        }
        auto& a = frames[s.frame];
        auto& b = frames[to];
        if (s.frame == to) {
            memcpy(p,s.original.data(),sizeof(v2l)*n);
            r = s.radius;
        } else {
            if (projection.source!=s.frame || projection.target!=to) {
                projection = Projection(a,b);
                projection.source = s.frame;
                projection.target = to;
            }
            if (projection.ready && (projection.scale>=1 || n<128)) {
                for (i32 i=0;i<n;++i) p[i]=projection.apply(s.original[i]);
            } else {
                if (n>=128 && s.ranges.empty()) s.index(0,n);
                s.project_range(p,0,n,s.ranges.empty() ? -1 : 0,a,b,projection);
            }
            r = s.radius ? max(i64(1),bounded(s.radius*factor(a.level,b.level))) : 0;
        }
        s.displayed.assign(p,p+n);
        s.displayed_radius = r;
    }

    void stroke(Stroke& st, u32 from, u32 to) {
        if (!st.num_points) return;
        project(st.points,st.num_points,st.brush.radius,from,to);
        st.bounding_rect = bounding_box_for_stroke(&st);
        st.large_dab = nullptr;
        bool isolated=st.bristles && st.num_points==1 && (st.flags & StrokeFlag_BRISTLE_ISOLATED)
            && !(st.flags & (StrokeFlag_DISTANCE_TO_OPACITY|StrokeFlag_PRESERVE_OPACITY));
        if ((!st.mask || st.mask->depth < STROKE_MASK_MAX_DEPTH) &&
            !(st.flags & StrokeFlag_FILL) &&
            (st.bristles || st.brush.shape==BrushShape_ROUND ||
             (st.num_points==1 && st.brush.shape==BrushShape_RECTANGLE && st.brush.shape_aspect>0)) &&
            !(st.flags & (StrokeFlag_BLUR|StrokeFlag_OPACITY_SMOOTH)) &&
            st.brush.radius >= (i64(1)<<49)) {
            double pressure = mlt::pressure_factor(st.pressures[0],st.brush.pressure_size_min,st.brush.pressure_size);
            if (st.num_points==1 && pressure*st.brush.radius < (i64(1)<<49)) return;
            auto& s = sources[st.points];
            bool soft=(st.flags & StrokeFlag_DISTANCE_TO_OPACITY) && st.brush.hardness<k_max_hardness;
            bool rounded=st.brush.shape==BrushShape_RECTANGLE && st.brush.corner_radius>0;
            bool replay=(st.bristles && !isolated) || (st.num_points>1 && soft);
            if (!replay && (soft || rounded)) {
                double reach=pressure*s.radius*factor(frames[s.frame].level,frames[to].level);
                if (st.brush.shape==BrushShape_RECTANGLE) reach*=st.brush.shape_aspect;
                if (rounded) reach*=st.brush.corner_radius;
                if (st.num_points!=1 || reach<0x1p78) return;
            }
            auto& dab = dabs[st.points];
            dab.replay.clear();
            dab.opacity=1;
            dab.expected.assign(st.points,st.points+st.num_points);
            dab.radius = st.brush.radius;
            if (!replay) {
                auto& a=frames[s.frame];
                auto& b=frames[to];
                if (isolated) replay=!dab.bristle(s.original[0],s.radius,pressure,st,a,b);
                else if (st.num_points==1) dab.prepare(s.original[0],s.radius,pressure,st,a,b);
                else replay=!dab.path(s.original,s.radius,st,a,b);
            }
            if (replay) {
                if (s.radius*factor(frames[s.frame].level,frames[to].level)<limit) return;
                dab.rescale(s.original,s.radius,frames[s.frame],frames[to]);
            }
            // The derived tip intersects the document mask. The temporary
            // chain borrows its parent and is never serialized.
            if (dab.crossing && st.mask) {
                dab.boundary.parent = st.mask->render_clip ? st.mask->render_clip : st.mask;
                dab.boundary.depth = 1 + st.mask->depth;
            }
            st.large_dab = &dab;
            Stroke local{};
            st.bounding_rect = local_dab_geometry(st,local).bounding_rect;
        }
    }

    static bool guide_unchanged(const PerspectiveState& state) {
        return state.initialized && state.have_source &&
               !memcmp(state.points,state.displayed,sizeof(state.points)) &&
               state.five_point_radius==state.displayed[3];
    }

    void guide(PerspectiveState& state,u32 from,u32 to) const {
        if (!state.initialized) { state.have_source=false; return; }
        if (!guide_unchanged(state)) {
            state.source_frame=from;
            memcpy(state.original,state.points,sizeof(state.points));
            state.original[3]=state.five_point_radius;
            state.have_source=true;
        }
        for (int i=0;i<4;++i)
            state.displayed[i]=state.source_frame==to ? state.original[i] :
                convert(state.original[i],frames[state.source_frame],frames[to]);
        memcpy(state.points,state.displayed,sizeof(state.points));
        state.five_point_radius=state.displayed[3];
    }

    void mask(StrokeMask& m, u32 from, u32 to) {
        i64 zero = 0;
        project(m.points,m.count,zero,from,to);
        m.bounds = bounding_rect_for_points(m.points,m.count);
        m.render_clip=nullptr;
        bool clipped=m.bounds.left<=-limit || m.bounds.top<=-limit ||
                     m.bounds.right>=limit || m.bounds.bottom>=limit;
        if (clipped || (m.parent && m.parent->render_clip)) {
            auto& s=sources[m.points];
            clips[m.points].prepare(m,s.original,frames[s.frame],frames[to],clipped);
        } else clips.erase(m.points);
    }

    u32 intern(const Frame& target) {
        for (size_t i=0; i<frames.size(); ++i)
            if (frames[i].level==target.level && frames[i].origin==target.origin) return u32(i);
        frames.push_back(target);
        return u32(frames.size()-1);
    }
};

#include "frame_index.cc"

i32 milton_frame_level(const CanvasState* c)
{
    return c->infinite ? c->infinite->frames[c->infinite->current].level : 0;
}

static u32 canvas_frame(CanvasState* c) { return c->infinite ? c->infinite->current : 0; }
static u32 bookmark_frame(const ViewBookmark& b) {
    return b.reserved[0] | (u32(b.reserved[1])<<8) | (u32(b.reserved[2])<<16);
}
static InfiniteCanvas::Frame flight_sample_frame(const InfiniteCanvas& world,const FlightPathKeyframe& sample)
{
    auto frame = world.frames[sample.frame_id];
    if (sample.transient) {
        frame.origin = frame.at({sample.sampled_origin.x,sample.sampled_origin.y});
        frame.level = sample.sampled_level;
    }
    return frame;
}

bool flight_local_view(const CanvasState* canvas,const FlightPathKeyframe& sample,v2l* center,double* scale)
{
    *center = sample.center;
    *scale = double(sample.scale);
    if (auto* world = canvas->infinite) {
        if (sample.frame_id>=world->frames.size()) return false;
        auto from = flight_sample_frame(*world,sample);
        auto& to = world->frames[world->current];
        *center = InfiniteCanvas::convert(sample.center,from,to);
        *scale *= InfiniteCanvas::factor(from.level,to.level);
        if (!std::isfinite(*scale) || *scale>0x1p52) return false;
    }
    return true;
}

static bool selection_frame_ready(Milton*);
static void selection_change_frame(Milton*,u32,u32);

static bool canvas_enter_frame(Milton* m, u32 target, bool zoom=false)
{
    auto* c = m->canvas;
    auto* world = c->infinite;
    if (!world) return target==0;
    u32 old = world->current;
    if (old==target) return true;
    if (target>=world->frames.size() || m->working_stroke.num_points || !selection_frame_ready(m)) return false;
    milton_flush_save(m);
    if (m->selection) selection_prepare_history(m);
    m->save_frame.pending = false;
    double ratio = InfiniteCanvas::factor(world->frames[old].level,world->frames[target].level);
    gpu_clear_onions(m->renderer); // Projection replaces borrowed samples and large dabs.
    if (zoom) gpu_rebase_zoom(m->renderer,c,m->view->pan_center,ratio);
    else gpu_free_strokes(m->renderer,c);
    ++world->pass;
    world->guide(c->perspective,old,target);
    for (auto& mode : c->perspective_mode_states) world->guide(mode,old,target);
    for (auto& guide : c->perspective_guides) world->guide(guide.state,old,target);
    for (auto* mask : c->masks) world->mask(*mask,old,target);
    for (Layer* l=c->root_layer; l; l=l->next) {
        auto update = [&](LayerEffect* e) {
            world->effects(e,world->frames[old].level,world->frames[target].level);
        };
        update(l->effects);
        for (auto* g=l->groups; g; g=g->next) update(g->effects);
        auto& index=world->indices[&l->strokes];
        if (!index) index=std::make_shared<FrameIndex>();
        index->project(*world,l->strokes,old,target);
    }
    for (auto it=world->indices.begin();it!=world->indices.end();) {
        if (it->second->pass!=world->pass) it=world->indices.erase(it);
        else ++it;
    }
    for (auto& st : c->stroke_graveyard) {
        gpu_free_strokes(&st,1,m->renderer);
        world->stroke(st,old,target);
    }
    selection_change_frame(m,old,target);
    for (auto it=world->sources.begin(); it!=world->sources.end();) {
        if (it->second.pass!=world->pass) {
            world->dabs.erase(it->first);
            world->clips.erase(it->first);
            it=world->sources.erase(it);
        } else ++it;
    }
    for (int i=0; i<BrushEnum_COUNT; ++i) {
        if (m->brush_ref_size[i]) m->brush_ref_radius[i] = clamp(m->brush_ref_radius[i]*ratio,1e-80,1e80);
    }
    world->current = target;
    c->continuous_units = 0;
    m->render_settings.wheel = {};
    m->render_settings.have_previous_view = false;
    m->render_settings.navigation_preview = false;
    m->render_settings.do_full_redraw = true;
    return true;
}

bool canvas_infinite_enabled(Milton* m)
{
    auto* c=m->canvas;
    if (!c) return false;
    if (c->infinite) return true;
    if (c->infinite_disabled || milton_coordinate_resolution(m)!=MLT_RESOLUTION_DEEP) return false;
    if (c->infinite_requested) return true;
    if (!m->settings) return false;
    auto policy=m->settings->infinite_zoom_policy;
    return SDL_GetHintBoolean("MILTON_INFINITE_CANVAS",
        policy!=ZoomBounded && !(c->loaded_drawing && policy==ZoomNewOnly));
}

// The first rebase changes the format on the next save, including autosave.
// Do not prompt for ordinary navigation or when opening an existing frame file.
enum FrameChoice { FrameKeep, FrameAllow, FrameAlways, FrameNewOnly };

static FrameChoice canvas_confirm_frames(Milton* m)
{
    if (!m->platform || !m->platform->window) return FrameKeep;
    SDL_MessageBoxButtonData buttons[]={
        {0,FrameAllow,loc(TXT_frames_allow)},
        {0,FrameAlways,loc(TXT_frames_always_button)},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT,
            FrameKeep,loc(TXT_frames_keep)},
        {0,FrameNewOnly,loc(TXT_frames_new_button)}
    };
    SDL_MessageBoxData box{};
    box.flags=SDL_MESSAGEBOX_WARNING;
    box.window=m->platform->window;
    box.title=loc(TXT_frames_title);
    box.message=loc(TXT_frames_warning);
    box.numbuttons=4;
    box.buttons=buttons;
    platform_cursor_show();
    SDL_CaptureMouse(false);
    int answer=FrameKeep;
    if (!SDL_ShowMessageBox(&box,&answer) || answer<0) return FrameKeep;
    return FrameChoice(answer);
}

static bool canvas_begin_frames(Milton* m)
{
    auto* c=m->canvas;
    if (!c->infinite && c->loaded_drawing && m->settings->infinite_zoom_policy!=ZoomAlways) {
        auto choice=canvas_confirm_frames(m);
        if (choice==FrameAlways || choice==FrameNewOnly) {
            m->settings->infinite_zoom_policy=choice==FrameAlways ? ZoomAlways : ZoomNewOnly;
            milton_settings_save(m->settings);
        }
        if (choice!=FrameAllow && choice!=FrameAlways) {
            c->infinite_requested=false;
            c->infinite_disabled=true;
            return false;
        }
    }
    milton_flush_save(m);
    if (!c->infinite) c->infinite=new InfiniteCanvas;
    return true;
}

// The pan center is the cursor anchor, including for rotated/mirrored views.
static bool canvas_normalize_zoom(Milton* m, double requested)
{
    if (!canvas_infinite_enabled(m) || !std::isfinite(requested) || requested<=0) return false;
    CanvasView& v = *m->view;
    if (requested>=1024 && requested<4194304) {
        m->canvas->continuous_units = requested;
        v.scale = (i64)llround(requested);
        return true;
    }
    if (m->working_stroke.num_points || !selection_frame_ready(m)) return false;
    if (!canvas_begin_frames(m)) return false;
    auto& world = *m->canvas->infinite;
    auto base = world.frames[world.current];
    i64 level = base.level;
    while (requested<1024) { requested *= 4096; --level; }
    while (requested>=4194304) { requested /= 4096; ++level; }
    if (level<INT32_MIN || level>INT32_MAX || world.frames.size()>=0xffffff) return false;
    auto center = base.at({v.pan_center.x,v.pan_center.y});
    u32 target = world.intern({center,i32(level)});
    if (!canvas_enter_frame(m,target,true)) return false;
    m->canvas->continuous_units = requested;
    v.pan_center = {};
    v.scale = (i64)llround(requested);
    gpu_update_canvas(m->renderer,m->canvas,&v);
    return true;
}
