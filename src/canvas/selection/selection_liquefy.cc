struct LiquefyDab
{
    v2l center;
    double dx, dy;
};

struct LiquefySample
{
    v2l point;
    f32 pressure;
    f32 angle;
    i32 segment;
    double parameter;
};

static void
liquefy_swap_geometry(Milton* milton, SelOp* op)
{
#if MILTON_SAVE_ASYNC
    if ( milton->save_mutex ) { SDL_LockMutex(milton->save_mutex); }
#endif
    for ( Layer* layer = milton->canvas->root_layer; layer; layer = layer->next ) {
        if ( op->layer_id != -1 && layer->id != op->layer_id ) { continue; }
        bool changed = false;
        for ( i32 i = 0; i < op->n; ++i ) {
            SelOpItem& item = op->items[i];
            if ( item.stroke.layer_id != layer->id || item.index >= layer->strokes.count ) { continue; }
            Stroke* stroke = get(&layer->strokes, item.index);
            if ( stroke->id != item.stroke.id ) { continue; }
            std::swap(stroke->points, item.stroke.points);
            std::swap(stroke->pressures, item.stroke.pressures);
            std::swap(stroke->angles, item.stroke.angles);
            std::swap(stroke->num_points, item.stroke.num_points);
            std::swap(stroke->mask, item.stroke.mask);
            std::swap(stroke->large_dab,item.stroke.large_dab);
            std::swap(stroke->brush.radius, item.stroke.brush.radius);
#if STROKE_DEBUG_VIZ
            std::swap(stroke->debug_flags, item.stroke.debug_flags);
#endif
            std::swap(stroke->bounding_rect, item.stroke.bounding_rect);
            gpu_free_strokes(stroke, 1, milton->renderer);
            changed = true;
        }
        if ( changed ) { list_refresh_bounds(layer); }
    }
#if MILTON_SAVE_ASYNC
    if ( milton->save_mutex ) { SDL_UnlockMutex(milton->save_mutex); }
#endif
}

bool
liquefy_active(const Milton* milton)
{
    return milton->selection->liquefy_dragging;
}

u64
liquefy_refresh_deadline(const Milton* milton)
{
    return liquefy_active(milton) ? milton->selection->liquefy_refresh_at : 0;
}

bool
liquefy_target_valid(const Milton* milton)
{
    const Layer* layer = milton->canvas->working_layer;
    if ( milton->liquefy_all_layers ) {
        return !liquefy_active(milton) || milton->selection->liquefy_layer_id == -1;
    }
    return layer && (layer->flags & LayerFlags_VISIBLE)
           && (!liquefy_active(milton) || layer->id == milton->selection->liquefy_layer_id);
}

static void
liquefy_adopt_masks(Milton* milton)
{
    auto* masks = &milton->selection->liquefy_masks;
    for ( i64 i = 0; i < masks->count; ++i ) { push(&milton->canvas->masks, masks->data[i]); }
    reset(masks);
}

bool
liquefy_finish(Milton* milton)
{
    Selection* state = milton->selection;
    state->liquefy_dragging = false;
    state->liquefy_refresh_at = 0;
    state->liquefy_defer_refresh = false;
    liquefy_adopt_masks(milton);
    if ( state->liquefy_edits.count == 0 ) { return false; }

    SelOp op = {};
    op.kind = SelOp_LIQUEFY;
    op.layer_id = state->liquefy_layer_id;
    op.n = (i32)state->liquefy_edits.count;
    op.items = (SelOpItem*)calloc((size_t)op.n, sizeof(SelOpItem));
    if ( !op.items ) { milton_die_gracefully(loc(TXT_fatal_liquefy_history)); }
    for ( i32 i = 0; i < op.n; ++i ) { op.items[i] = state->liquefy_edits.data[i].item; }
    if (auto* world=milton->canvas->infinite) {
        milton_flush_save(milton);
        for (int i=0;i<op.n;++i) {
            auto& item=op.items[i];
            auto* layer=layer::get_by_id(milton->canvas->root_layer,item.stroke.layer_id);
            if (!layer || item.index<0 || item.index>=layer->strokes.count) continue;
            auto* changed=get(&layer->strokes,item.index);
            if (changed->id==item.stroke.id) world->commit_warp(item.stroke,*changed);
        }
        world->warp_parameters.clear();
    }
    reset(&state->liquefy_edits);
    sel_push_op(milton, op);
    return true;
}

// Only use the solid footprint of paint and filter tips. Broad erasers
// can reveal distant paint when pushed by their edge, and the empty space
// between bristles is not a solid tip. Both retain centerline editing.
static double
liquefy_tip_reach(const Stroke& stroke, double radius)
{
    if (stroke.bristles || (stroke.flags & StrokeFlag_ERASER)) return 0.;
    const auto& b=stroke.brush;
    double extent=b.shape==BrushShape_RECTANGLE ? hypot(1.,b.shape_aspect) : 1.;
    // Limit leverage on very large tips when zoomed in on a small area.
    return min(radius*2.,extent*double(b.radius));
}

// Sample the part of each segment that crosses the brush. This lets the tool bend
// a two-point line without adding points along its entire length.
static bool
liquefy_deform(const Stroke& stroke, v2l center, double radius, double dx, double dy,
               std::vector<LiquefySample>& samples, bool closed = false,
               i32 begin=0, i32 end=-1)
{
    samples.clear();
    if ( radius <= 0 || (dx == 0 && dy == 0) ) { return false; }
    const auto& brush=stroke.brush;
    const double extra=closed ? 0. : liquefy_tip_reach(stroke,radius);
    const double tip=extra>0 ? double(brush.radius) : 0.;
    const bool rect=tip>0 && brush.shape==BrushShape_RECTANGLE;
    const double reach=radius+extra;
    const double fixedAngle=rect ? atan2(brush.shape_axis_y,brush.shape_axis_x) : 0.;
    const double radius_sq = reach * reach;
    if (end<0) end=stroke.num_points;
    // A succession of short pen packets can bend a segment as far as
    // one large motion. Resolve the brush falloff independently of speed.
    const double spacing=max(1.,reach/18.);
    const double spacing_sq=spacing*spacing;
    i32 available = (closed ? MAX_STROKE_MASK_POINTS : STROKE_EDIT_POINTS) - stroke.num_points;
    bool moved = false;

    auto add_sample = [&](i32 index, i32 next, double t, double x, double y) {
        v2l point = stroke.points[index];
        f32 pressure = stroke.pressures ? stroke.pressures[index] : 0.0f;
        f32 angle = stroke.angles ? stroke.angles[index] : 0.0f;
        if ( t > 0 ) {
            if ( !sel_add_local_coordinate(center.x, x, &point.x)
                 || !sel_add_local_coordinate(center.y, y, &point.y)
                 || point == stroke.points[index] || point == stroke.points[next] ) { return; }
            if ( stroke.pressures ) { pressure += (f32)(t * (stroke.pressures[next] - pressure)); }
            if ( stroke.angles ) {
                const double angle_delta = remainder((double)stroke.angles[next] - angle,
                                                     6.283185307179586);
                angle += (f32)(t * angle_delta);
            }
        }
        const double distance_sq = x*x + y*y;
        if ( distance_sq < radius_sq ) {
            // Measure falloff from the nearest point on the actual tip.
            // A rectangular stroke can reach the drag even when its
            // centerline is entirely outside the liquefy circle.
            double distance=sqrt(distance_sq);
            double size=tip*mlt::pressure_factor(pressure,brush.pressure_size_min,brush.pressure_size);
            double dist=distance-size;
            if (rect) {
                double axis=stroke.angles ? angle : fixedAngle;
                double cs=cos(axis),sn=sin(axis),minor=size*brush.shape_aspect;
                double corner=minor*brush.corner_radius;
                dist=hypot(max(0.,fabs(x*cs+y*sn)-size+corner),
                           max(0.,fabs(y*cs-x*sn)-minor+corner))-corner;
            }
            const double u=std::clamp(1.-max(dist,distance-extra)/radius,0.,1.);
            const double weight = u*u*(3.0 - 2.0*u);
            v2l displaced;
            if ( sel_add_local_coordinate(point.x, dx * weight, &displaced.x)
                 && sel_add_local_coordinate(point.y, dy * weight, &displaced.y) ) {
                moved = moved || !(point == displaced);
                point = displaced;
            }
        }
        samples.push_back({point,pressure,angle,index,t});
    };

    for ( i32 i = begin; i < end; ++i ) {
        const v2l a = stroke.points[i];
        const double x = canvas_coordinate_difference(a.x, center.x);
        const double y = canvas_coordinate_difference(a.y, center.y);
        const i32 next = i + 1 == end ? 0 : i + 1;
        add_sample(i, next, 0, x, y);
        if ( (!closed && next == 0) || available <= 0 ) { continue; }

        const v2l b = stroke.points[next];
        const double vx = canvas_coordinate_difference(b.x, a.x);
        const double vy = canvas_coordinate_difference(b.y, a.y);
        if (vx*vx+vy*vy<=spacing_sq ||
            (x>reach && x+vx>reach) || (x< -reach && x+vx< -reach) ||
            (y>reach && y+vy>reach) || (y< -reach && y+vy< -reach)) continue;
        const double length = sqrt(vx*vx+vy*vy);
        const double ux = vx / length, uy = vy / length;
        const double projection = -(x*ux + y*uy);
        const double perpendicular = x*uy - y*ux;
        if ( fabs(perpendicular) >= reach ) { continue; }
        const double half_chord = sqrt(radius_sq - perpendicular*perpendicular);
        const double first = max(0.0, projection - half_chord);
        const double last = min(length, projection + half_chord);
        if ( first >= last ) { continue; }

        auto insert=[&](double offset) {
            if (!available || offset<=0 || offset>=length) return;
            double along=offset-projection;
            auto n=samples.size();
            add_sample(i,next,offset/length,along*ux+perpendicular*uy,along*uy-perpendicular*ux);
            if (samples.size()!=n) --available;
        };
        // Keep a stationary support point just beyond the rim. Reusing
        // it across nearby packets avoids inserting a point for every
        // tiny change to the brush/segment intersection.
        const double lo=max(0.,first-spacing*.5);
        const double hi=min(length,last+spacing*.5);
        // Include the peak explicitly, even for a grazing intersection.
        const double pivot=std::clamp(projection,first,last);
        auto subdivide=[&](double a,double b) {
            const int parts=int(ceil((b-a)/spacing));
            for (int j=1;j<parts && available>0;++j) insert(a+(b-a)*j/parts);
        };
        insert(lo);
        subdivide(lo,pivot);
        if (pivot>lo && pivot<hi) insert(pivot);
        subdivide(pivot,hi);
        insert(hi);
    }
    return moved;
}

static bool
liquefy_intersects(Rect bounds, v2l center, double radius)
{
    return canvas_coordinate_difference(bounds.left, center.x) <= radius
           && canvas_coordinate_difference(center.x, bounds.right) <= radius
           && canvas_coordinate_difference(bounds.top, center.y) <= radius
           && canvas_coordinate_difference(center.y, bounds.bottom) <= radius;
}

// Only centerlines and contour edges deform. A large filled region can
// contain the entire gesture without any of its vertices needing a copy.
struct LiquefySweep {
    Rect box;
    LiquefySweep(const std::vector<LiquefyDab>& dabs,double radius) {
        box={dabs.front().center,dabs.front().center};
        for (auto& d:dabs) {
            box.left=min(box.left,d.center.x);
            box.right=max(box.right,d.center.x);
            box.top=min(box.top,d.center.y);
            box.bottom=max(box.bottom,d.center.y);
        }
        box=rect_enlarge(box,i64(ceil(radius)));
    }
    bool overlaps(Rect bounds) const {
        return bounds.right>=box.left && bounds.bottom>=box.top &&
               bounds.left<=box.right && bounds.top<=box.bottom;
    }
    bool touches(Rect bounds,const v2l* points,i32 count,bool closed,i32* begin=nullptr,i32* end=nullptr) const {
        if (!count || !overlaps(bounds)) return false;
        auto outside=[&](v2l p) {
            return (p.x<box.left) | ((p.x>box.right)<<1) |
                   ((p.y<box.top)<<2) | ((p.y>box.bottom)<<3);
        };
        int prior=closed ? outside(points[count-1]) : 15;
        for (int i=0;i<count;++i) {
            int next=outside(points[i]);
            if (!(prior & next)) {
                if (begin && end) {
                    // Include both endpoints of the first and last candidate
                    // segments, even if the brush lies between two samples.
                    *begin=max(0,i-1);
                    *end=count;
                    while (*end>i+1 && (outside(points[*end-1]) & outside(points[*end-2]))) --*end;
                }
                return true;
            }
            prior=next;
        }
        return false;
    }
};

// Estimate the cost of refreshing a paused warp in the existing stroke pass.
// A filter can cover the edit even if its own centerline never moves.
struct LiquefyPreviewCost {
    int filters=0, strokes=0;

    bool dense() const { return filters>=4 || strokes>=128; }

    void include(const Stroke& stroke) {
        ++strokes;
        if (stroke.flags & StrokeFlag_SPECTRAL_BLUR) filters+=4;
        else if (stroke.flags & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH)) ++filters;
    }

    static bool blurred(const Layer* layer) {
        auto enabled=[](const LayerEffect* effects) {
            for (auto* fx=effects;fx;fx=fx->next)
                if (fx->enabled && fx->type==LayerEffectType_BLUR) return true;
            return false;
        };
        if (enabled(layer->effects)) return true;
        for (auto* group=layer->groups;group;group=group->next)
            if (enabled(group->effects)) return true;
        return false;
    }
};

using LiquefyIndex = std::unordered_map<u64,i64>;
static u64 liquefy_key(i32 layer,i64 index) { return (u64(u32(layer))<<32)|u32(index); }

static LiquefyEdit*
liquefy_record_edit(Milton* milton, Layer* layer, i64 index, const Stroke& stroke,LiquefyIndex& lookup)
{
    auto* edits = &milton->selection->liquefy_edits;
    auto found=lookup.emplace(liquefy_key(layer->id,index),edits->count);
    if (!found.second) return &edits->data[found.first->second];
    LiquefyEdit edit = {};
    edit.item.index = (i32)index;
    edit.item.stroke = stroke;
    edit.item.stroke.layer_id = layer->id;
    push(edits, edit);
    return &edits->data[edits->count - 1];
}

static bool
liquefy_batch(Milton* milton, Layer* layer, const std::vector<LiquefyDab>& dabs, double radius, LiquefyIndex& lookup,
              std::vector<LiquefySample>& samples, LiquefyPreviewCost* cost=nullptr,
              std::vector<i64>* masks=nullptr)
{
    bool changed = false;
    LiquefySweep sweep(dabs,radius);
    Arena* arena = &milton->canvas->arena;
    std::vector<i64> candidates;
    bool indexed=false;
    // Once a drag changes points the native bounds are stale until commit.
    if (auto* world=milton->canvas->infinite; world && lookup.empty()) {
        auto found=world->indices.find(&layer->strokes);
        if (found!=world->indices.end() && found->second->revision==layer->strokes.revision) {
            candidates=found->second->query(*world,world->current,{sweep.box});
            indexed=true;
        }
    }
    i64 total=indexed ? i64(candidates.size()) : layer->strokes.count;
    for (i64 position=0;position<total;++position) {
        i64 i=indexed ? candidates[position] : position;
        Stroke* stroke = get(&layer->strokes, i);
        if (!layer->shows(*stroke)) continue;
        if (stroke->mask) {
            Rect contact=sweep.box;
            if (!sel_clip_area(contact,stroke->mask)) continue;
            if (masks) masks->push_back(i);
        }
        if (cost && !cost->dense() && sweep.overlaps(stroke->bounding_rect)) cost->include(*stroke);
        // Fill geometry is regenerated from the deformed mask.
        i32 begin=0,end=0;
        if ((stroke->flags & StrokeFlag_FILL) || stroke->num_points<=0) continue;
        Rect bounds=sel_paint_box(stroke);
        if (!sweep.overlaps(bounds)) continue;
        auto hit=sweep;
        double extra=ceil(liquefy_tip_reach(*stroke,radius));
        if (extra>0) hit.box=rect_enlarge(hit.box,extra>=double(INT64_MAX) ? INT64_MAX : i64(extra));
        if (!hit.touches(bounds,stroke->points,stroke->num_points,false,&begin,&end)) continue;
        LiquefyEdit* edit=nullptr;
        for (auto& dab:dabs) {
            if ((!edit && !liquefy_intersects(bounds,dab.center,radius)) ||
                !liquefy_deform(*stroke,dab.center,radius,dab.dx,dab.dy,samples,false,begin,end)) continue;
            if (!edit) edit=liquefy_record_edit(milton,layer,i,*stroke,lookup);
            const i32 tail=stroke->num_points-end;
            const i32 next=begin+i32(samples.size());
            const i32 count=next+tail;
            // Track the original segment through successive subdivision
            // passes. Geometry and pressure stay in the normal edit buffer.
            if (auto* world=milton->canvas->infinite; world && next!=end &&
                world->sources.count(edit->item.stroke.points)) {
                auto& parameters=world->warp_parameters[edit->item.stroke.points];
                if (parameters.empty()) {
                    parameters.resize(stroke->num_points);
                    for (int j=0;j<stroke->num_points;++j) parameters[j]=j;
                }
                std::vector<double> inserted;
                inserted.reserve(samples.size());
                for (auto& sample:samples) {
                    auto j=sample.segment;
                    double t=parameters[j];
                    if (sample.parameter>0) t+=(parameters[j+1]-t)*sample.parameter;
                    inserted.push_back(t);
                }
                parameters.erase(parameters.begin()+begin,parameters.begin()+end);
                parameters.insert(parameters.begin()+begin,inserted.begin(),inserted.end());
            }
            bool grow=count>edit->capacity;
            if (grow) edit->capacity=min(STROKE_EDIT_POINTS,max(count,edit->capacity*2));
            // The first write preserves undo's original arrays. Subsequent
            // dabs only shift the tail if subdivision added samples.
            auto resize=[&](auto* old) {
                using T=std::remove_pointer_t<decltype(old)>;
                T* dst=grow ? arena_alloc_array(arena,edit->capacity,T) : old;
                if (grow && begin) memcpy(dst,old,sizeof(T)*begin);
                if (tail && (grow || end!=next)) memmove(dst+next,old+end,sizeof(T)*tail);
                return dst;
            };
            stroke->points=resize(stroke->points);
            stroke->pressures=resize(stroke->pressures);
            if (stroke->angles) stroke->angles=resize(stroke->angles);
#if STROKE_DEBUG_VIZ
            stroke->debug_flags=resize(stroke->debug_flags);
#endif
            stroke->num_points=count;
            end=next;
            for (i32 p=begin;p<end;++p) {
                const auto& sample=samples[p-begin];
                stroke->points[p]=sample.point;
                stroke->pressures[p]=sample.pressure;
                if (stroke->angles) stroke->angles[p]=sample.angle;
#if STROKE_DEBUG_VIZ
                stroke->debug_flags[p]=Stroke::NONE;
#endif
            }
        }
        if (!edit) continue;
        stroke->bounding_rect = bounding_box_for_stroke(stroke);
        gpu_free_strokes(stroke, 1, milton->renderer);
        changed = true;
    }
    return changed;
}

struct LiquefyMaskFrame
{
    LiquefySweep sweep;
    std::unordered_map<StrokeMask*, StrokeMask*> replacements;
    std::unordered_map<u64, u64> shapes;
    std::vector<v2l> points;
    std::vector<LiquefySample> samples;
    bool created = false;
};

static StrokeMask*
liquefy_deform_mask(Milton* milton, StrokeMask* mask, double radius,
                    const std::vector<LiquefyDab>& dabs, LiquefyMaskFrame& frame)
{
    if ( !mask ) { return nullptr; }
    auto existing = frame.replacements.find(mask);
    if ( existing != frame.replacements.end() ) { return existing->second; }
    StrokeMask* parent = liquefy_deform_mask(milton, mask->parent, radius, dabs, frame);

    Stroke outline = {};
    outline.points = mask->points;
    outline.num_points = mask->count;
    Rect bounds = mask->bounds;
    bool moved = false;
    if (frame.sweep.touches(bounds,outline.points,outline.num_points,true)) {
        for ( const LiquefyDab& dab : dabs ) {
            if ( !liquefy_intersects(bounds, dab.center, radius)
                 || !liquefy_deform(outline, dab.center, radius, dab.dx, dab.dy, frame.samples, true) ) {
                continue;
            }
            frame.points.resize(frame.samples.size());
            for ( size_t i = 0; i < frame.samples.size(); ++i ) { frame.points[i] = frame.samples[i].point; }
            outline.points = frame.points.data();
            outline.num_points = (i32)frame.points.size();
            bounds = bounding_rect_for_points(outline.points, outline.num_points);
            moved = true;
        }
    }

    StrokeMask* result = mask;
    if ( moved || parent != mask->parent ) {
        result = stroke_mask_create(outline.points, outline.num_points);
        result->inverted = mask->inverted;
        result->parent = parent;
        result->depth = mask->depth;
        // Preserve shared polygon identity for a clip and its inverse.
        result->shape = moved ? frame.shapes.emplace(mask->shape, result->shape).first->second : mask->shape;
        push(&milton->selection->liquefy_masks, result);
        frame.created = true;
    }
    frame.replacements.emplace(mask, result);
    return result;
}

static const StrokeMask*
liquefy_fill_mask(const StrokeMask* mask)
{
    const StrokeMask* boundary = nullptr;
    for ( ; mask; mask = mask->parent ) {
        if ( !mask->inverted ) { boundary = mask; }
    }
    return boundary;
}

static bool
liquefy_update_layer_masks(Milton* milton, Layer* layer, double radius,LiquefyIndex& lookup,
                           const std::vector<LiquefyDab>& dabs, LiquefyMaskFrame& frame,
                           const std::vector<i64>& masks)
{
    bool changed = false;
    for (i64 i : masks) {
        Stroke* stroke = get(&layer->strokes, i);
        StrokeMask* mask = liquefy_deform_mask(milton, stroke->mask, radius, dabs, frame);
        if ( mask == stroke->mask ) { continue; }

        const StrokeMask* boundary = (stroke->flags & StrokeFlag_FILL) && stroke->num_points == 2
                                     ? liquefy_fill_mask(mask) : nullptr;
        const bool rebuild_fill = boundary && boundary != liquefy_fill_mask(stroke->mask);
        v2l points[2];
        i64 fill_radius;
        if ( rebuild_fill && !sel_fill_geometry(milton, boundary->bounds, points, &fill_radius) ) { continue; }

        LiquefyEdit* edit = liquefy_record_edit(milton, layer, i, *stroke,lookup);
        if ( rebuild_fill ) {
            if ( edit->capacity == 0 ) {
                stroke->points = arena_alloc_array(&milton->canvas->arena, 2, v2l);
                edit->capacity = 2;
            }
            stroke->points[0] = points[0];
            stroke->points[1] = points[1];
            stroke->brush.radius = fill_radius;
            stroke->bounding_rect = bounding_box_for_stroke(stroke);
        }
        stroke->mask = mask;
        gpu_free_strokes(stroke, 1, milton->renderer);
        changed = true;
    }
    return changed;
}

// The renderer snapshots masks independently. Keep only preview versions still
// referenced by the canvas or the original geometry recorded for this drag.
static void
liquefy_prune_masks(Milton* milton)
{
    auto* state = milton->selection;
    std::unordered_set<StrokeMask*> live;
    auto mark = [&](StrokeMask* mask) {
        while ( mask && live.insert(mask).second ) { mask = mask->parent; }
    };
    for ( Layer* layer = milton->canvas->root_layer; layer; layer = layer->next ) {
        for ( i64 i = 0; i < layer->strokes.count; ++i ) { mark(get(&layer->strokes, i)->mask); }
    }
    for ( i64 i = 0; i < state->liquefy_edits.count; ++i ) {
        mark(state->liquefy_edits.data[i].item.stroke.mask);
    }
    i64 kept = 0;
    for ( i64 i = 0; i < state->liquefy_masks.count; ++i ) {
        StrokeMask* mask = state->liquefy_masks.data[i];
        if ( live.count(mask) ) { state->liquefy_masks.data[kept++] = mask; }
        else { stroke_mask_free(mask); }
    }
    state->liquefy_masks.count = kept;
}

void
liquefy_input(Milton* milton, const MiltonInput* input)
{
    if ( !liquefy_target_valid(milton) ) { return; }

    Selection* state = milton->selection;
    const i64 scale = milton_render_scale(milton);
    const double radius = (double)milton_get_brush_radius(milton) * scale;
    const double strength = milton->liquefy_strength / 100.0;
    std::vector<LiquefyDab> dabs;
    std::vector<LiquefyPreviewDab> preview_dabs;
    LiquefyIndex lookup;
    auto flush=[&]() {
        if ( dabs.empty() ) { return; }
        if (lookup.empty() && state->liquefy_edits.count) {
            lookup.reserve(state->liquefy_edits.count);
            for (i64 j=0;j<state->liquefy_edits.count;++j) {
                auto& item=state->liquefy_edits.data[j].item;
                lookup.emplace(liquefy_key(item.stroke.layer_id,item.index),j);
            }
        }
        LiquefyPreviewCost cost;
        bool estimate=!state->liquefy_defer_refresh && !preview_dabs.empty();

        const bool all_layers = state->liquefy_layer_id == -1;
        std::vector<LiquefySample> samples;
        LiquefyMaskFrame mask_frame{LiquefySweep(dabs,radius)};
        bool canvas_changed = false;
        // The async writer reads both stroke geometry and its mask chain directly.
#if MILTON_SAVE_ASYNC
        if ( milton->save_mutex ) { SDL_LockMutex(milton->save_mutex); }
#endif
        for ( Layer* layer = all_layers ? milton->canvas->root_layer : milton->canvas->working_layer;
              layer; layer = all_layers ? layer->next : nullptr ) {
            if ( !(layer->flags & LayerFlags_VISIBLE) ) { continue; }
            std::vector<i64> masks;
            bool changed=liquefy_batch(milton,layer,dabs,radius,lookup,samples,estimate ? &cost : nullptr,&masks);
            changed |= liquefy_update_layer_masks(milton,layer,radius,lookup,dabs,mask_frame,masks);
            if ( changed ) {
                if (estimate && LiquefyPreviewCost::blurred(layer)) cost.filters+=4;
                list_refresh_bounds(layer);
                milton->render_settings.do_full_redraw = true;
                canvas_changed = true;
            }
        }
        if ( mask_frame.created ) { liquefy_prune_masks(milton); }
#if MILTON_SAVE_ASYNC
        if ( milton->save_mutex ) { SDL_UnlockMutex(milton->save_mutex); }
#endif
        if ( canvas_changed ) {
            // Stationary pen packets must not postpone the exact frame.
            // Once expensive, stay on the cached composite until release.
            // Leaving the dense area cannot make earlier edits cheap to replay.
            state->liquefy_defer_refresh |= cost.dense();
            if (state->liquefy_defer_refresh) state->liquefy_refresh_at = 0;
            else if (!preview_dabs.empty()) state->liquefy_refresh_at = SDL_GetTicks() + 150;
            for ( const LiquefyPreviewDab& dab : preview_dabs ) {
                gpu_queue_liquefy_preview(milton->renderer, dab.center, dab.delta, dab.radius);
            }
        }
        dabs.clear();
        preview_dabs.clear();
    };
    for ( i32 i = 0; i < input->input_count; ++i ) {
        v2l point;
        if ( !try_raster_to_canvas_with_scale(milton->view, input->points[i], scale, &point) ) { continue; }
        if ( !state->liquefy_dragging ) {
            state->liquefy_dragging = true;
            state->liquefy_defer_refresh = false;
            state->liquefy_refresh_at = 0;
            state->liquefy_layer_id = milton->liquefy_all_layers ? -1 : milton->canvas->working_layer->id;
            state->liquefy_previous = point;
            continue;
        }
        const v2l previous = state->liquefy_previous;
        state->liquefy_previous = point;
        const double dx = canvas_coordinate_difference(point.x, previous.x);
        const double dy = canvas_coordinate_difference(point.y, previous.y);
        const double distance = hypot(dx, dy);
        if ( distance == 0 || strength == 0 ) { continue; }
        // Preserve spacing across packet boundaries without a giant dab array.
        const double intervals=ceil(distance/max(1.,radius*.25));
        if (!(intervals>=1 && intervals<0x1p63)) continue;
        const i64 steps=i64(intervals);
        v2l raster_previous = {};
        const bool preview = milton->renderer && milton->settings->liquefy_fast_preview
                             && try_canvas_to_raster_with_scale(milton->view, previous, scale, &raster_previous);
        const double raster_dx = preview ? canvas_coordinate_difference(input->points[i].x, raster_previous.x) : 0;
        const double raster_dy = preview ? canvas_coordinate_difference(input->points[i].y, raster_previous.y) : 0;
        for ( i64 step = 0; step < steps; ++step ) {
            const double t = (double)step / steps;
            v2l center;
            if ( sel_add_local_coordinate(previous.x, t * dx, &center.x)
                 && sel_add_local_coordinate(previous.y, t * dy, &center.y) ) {
                dabs.push_back({center, strength * dx / steps, strength * dy / steps});
                double px=raster_previous.x+t*raster_dx,py=raster_previous.y+t*raster_dy;
                if (preview && px>=-radius/scale && py>=-radius/scale &&
                    px<milton->view->screen_size.w+radius/scale &&
                    py<milton->view->screen_size.h+radius/scale) {
                    preview_dabs.push_back({{(f32)px,(f32)py},
                                            {(f32)(strength * raster_dx / steps), (f32)(strength * raster_dy / steps)},
                                            (f32)(radius / scale)});
                }
                if (dabs.size()==128) flush();
            }
        }
    }
    flush();
}
