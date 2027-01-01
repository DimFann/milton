// ---- Erased-stroke cleanup

// Radius of a stroke at point i, in canvas units. `reach` grows it to cover a rectangle tip's corners.
static double
sel_radius_at(Stroke* st, i32 i, b32 reach)
{
    const Brush& b = st->brush;
    double size = 1.0;
    if ( b.pressure_size ) {
        double smin = (double)b.pressure_size_min;
        smin = smin < 0.0 ? 0.0 : (smin > 1.0 ? 1.0 : smin);
        size = smin + (1.0 - smin) * (double)st->pressures[i];
    }
    double r = (double)b.radius * size;
    if ( reach && b.shape == BrushShape_RECTANGLE ) {
        r *= sqrt(1.0 + (double)b.shape_aspect * (double)b.shape_aspect);
    }
    return r;
}

static double
sel_dist_to_seg(double px, double py, double ax, double ay, double bx, double by)
{
    double dx = bx - ax, dy = by - ay;
    double l2 = dx * dx + dy * dy;
    double t = l2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0.0;
    t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
    double qx = ax + t * dx - px, qy = ay + t * dy - py;
    return sqrt(qx * qx + qy * qy);
}

// Only a fully opaque, hard, round eraser hides everything beneath it.
static b32
sel_eraser_is_opaque(Stroke* e)
{
    return (e->flags & StrokeFlag_ERASER)
        && !e->mask
        && !(e->flags & (StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY))
        && e->brush.alpha >= 0.999f
        && e->brush.shape == BrushShape_ROUND
        && e->num_points > 0;
}

// Conservative: true only if every segment of `s` (with its thickness) lies inside a single
// capsule of the eraser path. Strokes that merely leave a small visible sliver return false.
static b32
sel_stroke_covered_by(Stroke* s, Stroke* e, double margin)
{
    Rect sb = s->bounding_rect, eb = e->bounding_rect;
    if ( sb.left < eb.left || sb.right > eb.right || sb.top < eb.top || sb.bottom > eb.bottom ) {
        return false;
    }
    i32 m = e->num_points;
    i32 ns = s->num_points;
    if ( ns <= 0 ) { return false; }
    i32 segs = max(m - 1, 1);
    i32 hint = 0;
    i32 pairs = max(ns - 1, 1);
    for ( i32 i = 0; i < pairs; ++i ) {
        i32 j = min(i + 1, ns - 1);
        double pix = (double)s->points[i].x, piy = (double)s->points[i].y;
        double pjx = (double)s->points[j].x, pjy = (double)s->points[j].y;
        double ri = sel_radius_at(s, i, true), rj = sel_radius_at(s, j, true);
        b32 ok = false;
        for ( i32 t = 0; t < segs && !ok; ++t ) {
            i32 k = (hint + t) % segs;
            i32 k2 = min(k + 1, m - 1);
            double R = min(sel_radius_at(e, k, false), sel_radius_at(e, k2, false)) - margin;
            if ( R <= 0 ) { continue; }
            double ax = (double)e->points[k].x, ay = (double)e->points[k].y;
            double bx = (double)e->points[k2].x, by = (double)e->points[k2].y;
            if ( sel_dist_to_seg(pix, piy, ax, ay, bx, by) + ri <= R
                 && sel_dist_to_seg(pjx, pjy, ax, ay, bx, by) + rj <= R ) {
                ok = true;
                hint = k;
            }
        }
        if ( !ok ) { return false; }
    }
    return true;
}

// A capsule using the smaller endpoint radius lies inside a tapered
// eraser. Its convexity proves coverage of a paint segment when both full
// endpoint disks fit. Use sparse products to avoid rounding at tangencies.
static bool
sel_frame_covered(const InfiniteCanvas& world, Stroke* s, Stroke* e, i64 margin,
                  std::vector<u8>* coverage=nullptr)
{
    if (!sel_eraser_is_opaque(e) || !(e->brush.alpha == 1) || e->bristles ||
        (e->flags & (StrokeFlag_OPACITY_SMOOTH | StrokeFlag_BLUR)) ||
        s->num_points <= 0 || s->brush.shape != BrushShape_ROUND || s->bristles ||
        (s->flags & (StrokeFlag_ERASER | StrokeFlag_BLUR | StrokeFlag_FILL))) return false;

    auto* a = world.lookup(s->points,s->num_points,s->brush.radius);
    auto* b = world.lookup(e->points,e->num_points,e->brush.radius);
    const auto& paint = world.frames[a ? a->frame : world.current];
    const auto& erase = world.frames[b ? b->frame : world.current];
    const auto* points = a ? a->original.data() : s->points;
    const auto* centers = b ? b->original.data() : e->points;
    i64 r = a ? a->radius : s->brush.radius;
    i64 R = b ? b->radius : e->brush.radius;
    if (r <= 0 || R <= 0) return false;
    InfiniteCanvas::Axis radius, padding;
    radius.add(erase.level,R);
    padding.add(paint.level,r);
    padding.add(world.frames[world.current].level,margin);
    using Axis = InfiniteCanvas::Axis;
    int pairs = max(1,s->num_points-1);
    std::vector<u8> own;
    if (!coverage) coverage=&own;
    if (coverage->empty()) coverage->resize(pairs);
    auto pressure = [&](int k) {
        return mlt::pressure_factor(e->pressures[k],e->brush.pressure_size_min,e->brush.pressure_size);
    };
    int budget=32768;
    for (int k=0;k<e->num_points;++k) {
        int next=min(k+1,e->num_points-1);
        double strength=min(pressure(k),pressure(next));
        if (!(strength>0 && strength<=1)) continue;
        Axis available=radius.scaled(strength)-padding;
        if (available.sign()<=0) continue;
        Axis square=available.squared();
        auto start=erase.at({centers[k].x,centers[k].y});
        auto end=erase.at({centers[next].x,centers[next].y});
        Axis u=end.x-start.x,v=end.y-start.y;
        Axis length=u.squared()+v.squared();
        auto inside = [&](int i) {
            auto p=paint.at({points[i].x,points[i].y});
            Axis x=p.x-start.x,y=p.y-start.y;
            Axis dot=x*u+y*v;
            if (dot.sign()<=0) return (x.squared()+y.squared()-square).sign()<0;
            if ((dot-length).sign()>=0)
                return ((x-u).squared()+(y-v).squared()-square).sign()<0;
            return ((x*v-y*u).squared()-square*length).sign()<0;
        };
        bool all=true;
        for (int i=0;i<pairs;++i) {
            if (--budget<0) return false;
            if (!(*coverage)[i]) (*coverage)[i]=inside(i) && inside(min(i+1,s->num_points-1));
            all &= (*coverage)[i]!=0;
        }
        if (all) return true;
    }
    return false;
}

static bool
sel_cleanup_covered(Milton* milton, Stroke* s, Stroke* e, double margin)
{
    auto* world = milton->canvas->infinite;
    if (s->cel != e->cel) return false;
    return world ? sel_frame_covered(*world,s,e,i64(ceil(margin))) : sel_stroke_covered_by(s,e,margin);
}

static void
sel_toast(Milton* milton, i32 n)
{
    milton->selection->toast_n = n;
    milton->selection->toast_until = SDL_GetTicks() + 3000;
}

static bool
layer_has_replay_dependencies(Layer* layer)
{
    if ( layer->groups ) { return true; }
    for ( i64 i = 0; i < layer->strokes.count; ++i ) {
        if ( get(&layer->strokes, i)->flags
             & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH) ) { return true; }
    }
    return false;
}

// Removes strokes hidden by a later opaque eraser. Recorded as a normal undo step.
static void
sel_cleanup_layer(Milton* milton, Layer* l)
{
    if ( !l || l->strokes.count < 2 ) { sel_toast(milton, 0); return; }
    if ( layer_has_replay_dependencies(l) ) {
        platform_dialog(loc(TXT_dialog_cleanup_could_change_the_appearance_of_blur_strokes), loc(TXT_dialog_cannot_clean_up_layer));
        return;
    }
    i64 count = l->strokes.count;
    u8* covered = (u8*)calloc((size_t)count, 1);
    double margin = (double)milton->view->scale * 2.0;
    i32 n = 0;
    for ( i64 j = 1; j < count; ++j ) {
        Stroke* e = get(&l->strokes, j);
        if ( !l->shows(*e) || !sel_eraser_is_opaque(e) ) { continue; }
        for ( i64 i = 0; i < j; ++i ) {
            if ( covered[i] ) { continue; }
            if ( sel_cleanup_covered(milton, get(&l->strokes, i), e, margin) ) {
                covered[i] = 1;
                ++n;
            }
        }
    }
    if ( n > 0 ) {
        SelOp op = {};
        op.kind = SelOp_DELETE;
        op.layer_id = l->id;
        op.n = n;
        op.items = (SelOpItem*)calloc((size_t)n, sizeof(SelOpItem));
        i32 k = 0;
        for ( i64 i = 0; i < count; ++i ) {
            if ( covered[i] ) { op.items[k++].index = (i32)i; }
        }
        list_remove(milton, l, op.items, op.n);
        sel_push_op(milton, op);
        milton->render_settings.do_full_redraw = true;
    }
    free(covered);
    sel_toast(milton, n);
}

void
selection_auto_cleanup(Milton* milton, Layer* l)
{
    Selection* s = milton->selection;
    if ( !milton->settings->auto_cleanup_erased || !l || l->strokes.count < 2 ) { return; }
    // Selected strokes are tracked by index, which a removal would shift.
    if ( s->active && s->layer_id == l->id ) { return; }
    i64 ei = l->strokes.count - 1;
    Stroke* e = get(&l->strokes, ei);
    if ( !sel_eraser_is_opaque(e) ) { return; }
    // Blur strokes and merged groups depend on paint that may no longer be visible.
    if ( layer_has_replay_dependencies(l) ) { return; }

    double margin = (double)milton->view->scale * 2.0;
    i32 n = 0, cap = 0;
    SelOpItem* items = NULL;
    for ( i64 i = 0; i < ei; ++i ) {
        if ( !sel_cleanup_covered(milton, get(&l->strokes, i), e, margin) ) { continue; }
        if ( n == cap ) {
            cap = cap ? cap * 2 : 32;
            items = (SelOpItem*)realloc(items, sizeof(SelOpItem) * (size_t)cap);
        }
        items[n] = {};
        items[n].index = (i32)i;
        ++n;
    }
    if ( n == 0 ) { return; }

    SelOp op = {};
    op.kind = SelOp_DELETE;
    op.layer_id = l->id;
    op.n = n;
    op.items = items;
    list_remove(milton, l, op.items, op.n);

    AutoOp ao = {};
    ao.op = op;
    ao.hist_pos = (i64)milton->canvas->history.count;
    push(&s->auto_undo, ao);
    s->dirty = true;
    milton->render_settings.do_full_redraw = true;
}

void
selection_auto_undo(Milton* milton, i64 hist_pos)
{
    Selection* s = milton->selection;
    // Drop anything newer than the entry being undone.
    while ( s->auto_undo.count > 0 && peek(&s->auto_undo)->hist_pos > hist_pos ) {
        AutoOp stale = pop(&s->auto_undo);
        sel_op_free(&stale.op);
    }
    if ( s->auto_undo.count == 0 || peek(&s->auto_undo)->hist_pos != hist_pos ) { return; }
    AutoOp ao = pop(&s->auto_undo);
    Layer* l = layer::get_by_id(milton->canvas->root_layer, ao.op.layer_id);
    if ( l ) { list_insert(l, ao.op.items, ao.op.n); }
    push(&s->auto_redo, ao);
    milton->render_settings.do_full_redraw = true;
}

void
selection_auto_redo(Milton* milton, i64 hist_pos)
{
    Selection* s = milton->selection;
    if ( s->auto_redo.count == 0 || peek(&s->auto_redo)->hist_pos != hist_pos ) { return; }
    AutoOp ao = pop(&s->auto_redo);
    Layer* l = layer::get_by_id(milton->canvas->root_layer, ao.op.layer_id);
    if ( l ) { list_remove(milton, l, ao.op.items, ao.op.n); }
    push(&s->auto_undo, ao);
    milton->render_settings.do_full_redraw = true;
}

// ---- Merge down

// Only source-over paint can cross an isolation boundary without reading
// the lower layer. A masked fill is still source-over paint.
static bool
merge_plain_paint(const Stroke& stroke)
{
    return !(stroke.flags & (StrokeFlag_ERASER | StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH
                           | StrokeFlag_PRESERVE_OPACITY | StrokeFlag_CUT));
}

static bool
merge_appendable(Layer* up, Layer* dn)
{
    if (up->groups || up->effects || dn->effects || up->alpha != 1 || dn->alpha != 1) return false;
    StrokeIterator it = {};
    for (Stroke* s = stroke_iter_init(&up->strokes, &it); s; s = stroke_iter_next(&it))
        if (!merge_plain_paint(*s)) return false;
    return true;
}

#include "../merge_program.cc"

b32
layer_merge_down(Milton* milton)
{
    Layer* up = milton->canvas->working_layer;
    Layer* dn = up ? up->prev : NULL;
    if ( !dn || !(up->flags & LayerFlags_VISIBLE) || !(dn->flags & LayerFlags_VISIBLE) ) {
        platform_dialog(loc(TXT_dialog_merge_down_requires_two_visible_layers), loc(TXT_dialog_cannot_merge_layers));
        return false;
    }
    if (up->animated() || dn->animated()) return false;
    selection_finish(milton);
    bool append = merge_appendable(up,dn);
    // Isolated ranges carry their own paint order. A long upper chain
    // can retain its buckets even though the lower layer owns the result.
    bool retain_upper = !append && up->groups && up->strokes.count > dn->strokes.count;
    if (!append) merge_programs(milton,dn,up);
    Layer* result = retain_upper ? up : dn;
    Layer* detached = retain_upper ? dn : up;
    StrokeIterator it = {};
    for (auto* s = stroke_iter_init(&detached->strokes,&it); s; s = stroke_iter_next(&it)) {
        if (!detached->shows(*s)) continue;
        s->layer_id = dn->id;
        s->cel = result->static_cel;
        push(&result->strokes,*s);
    }
    if (retain_upper) {
        result->id = dn->id;
        memcpy(result->name,dn->name,sizeof(dn->name));
        result->flags = dn->flags;
        result->groups = dn->groups;
        result->alpha = dn->alpha;
        result->effects = dn->effects;
    }
    result->prev = dn->prev;
    result->next = up->next;
    if (result->prev) result->prev->next = result;
    else milton->canvas->root_layer = result;
    if (result->next) result->next->prev = result;
    detached->groups = nullptr;
    reset(&detached->strokes);
    detached->next = milton->canvas->merged_free;
    milton->canvas->merged_free = detached;
    milton_set_working_layer(milton,result);

    CanvasState* canvas = milton->canvas;
    reset(&canvas->history);
    reset(&canvas->redo_stack);
    reset(&canvas->background_changes);
    reset(&canvas->stroke_graveyard);
    selection_reset(milton);
    milton->selection->dirty = true;
    milton->flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
    milton->render_settings.do_full_redraw = true;
    milton->persist->mlt_binary_version = max(milton->persist->mlt_binary_version, (u32)MILTON_MINOR_VERSION);
    gpu_clear_tile_cache(milton->renderer);
    return true;
}

struct CutPoints
{
    v2l* p;
    f32* q;
    f32* angle;
    i32  n, cap;
};

static f32
sel_angle_at(Stroke* stroke, i32 i, f32 t)
{
    if ( !stroke->angles ) { return 0.0f; }
    f32 a = stroke->angles[i], b = stroke->angles[min(i + 1, stroke->num_points - 1)];
    if ( stroke->bristles ) { return a + remainderf(b - a, 6.28318530718f) * t; }
    f32 delta = fmodf(b - a + 1.570796327f, 3.14159265f);
    if ( delta < 0 ) { delta += 3.14159265f; }
    delta -= 1.570796327f;
    return a + delta * t;
}

static void
cut_points_push(CutPoints* b, v2l p, f32 q, f32 angle)
{
    if ( b->n == b->cap ) {
        b->cap = b->cap ? b->cap * 2 : 64;
        b->p = (v2l*)realloc(b->p, sizeof(v2l) * (size_t)b->cap);
        b->q = (f32*)realloc(b->q, sizeof(f32) * (size_t)b->cap);
        b->angle = (f32*)realloc(b->angle, sizeof(f32) * (size_t)b->cap);
        if ( !b->p || !b->q || !b->angle ) { milton_die_gracefully(loc(TXT_fatal_cut_samples)); }
    }
    b->p[b->n] = p;
    b->q[b->n] = q;
    b->angle[b->n] = angle;
    ++b->n;
}

#include "../optimize.cc"

