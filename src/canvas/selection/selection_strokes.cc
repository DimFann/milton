#include <optional>
// ---- Stroke list helpers

static Layer*
sel_layer(Milton* milton)
{
    Selection* s = milton->selection;
    return layer::get_by_id(milton->canvas->root_layer, s->layer_id);
}

// Pushing re-computes the bucket bounds, which culling relies on.
static void
list_refresh_bounds(Layer* l)
{
    i64 n = l->strokes.count;
    reset(&l->strokes);
    for ( i64 i = 0; i < n; ++i ) {
        Stroke copy = *get(&l->strokes, i);
        push(&l->strokes, copy);
    }
}

static void
list_remove(Milton* milton, Layer* l, SelOpItem* items, i32 n)
{
    i64 cnt = l->strokes.count;
    Stroke* tmp = (Stroke*)calloc((size_t)(cnt > 0 ? cnt : 1), sizeof(Stroke));
    i64 k = 0;
    i32 j = 0;
    for ( i64 i = 0; i < cnt; ++i ) {
        Stroke* st = get(&l->strokes, i);
        if ( j < n && items[j].index == i ) {
            items[j].stroke = *st;
            gpu_free_strokes(st, 1, milton->renderer);
            ++j;
            continue;
        }
        tmp[k++] = *st;
    }
    reset(&l->strokes);
    for ( i64 i = 0; i < k; ++i ) {
        push(&l->strokes, tmp[i]);
    }
    free(tmp);
}

static void
list_insert(Layer* l, SelOpItem* items, i32 n)
{
    i64 cnt = l->strokes.count;
    i64 total = cnt + n;
    Stroke* tmp = (Stroke*)calloc((size_t)(total > 0 ? total : 1), sizeof(Stroke));
    i64 old_i = 0;
    i32 j = 0;
    for ( i64 k = 0; k < total; ++k ) {
        if ( j < n && items[j].index == k ) {
            tmp[k] = items[j].stroke;
            ++j;
        } else {
            tmp[k] = *get(&l->strokes, old_i++);
        }
    }
    reset(&l->strokes);
    for ( i64 k = 0; k < total; ++k ) {
        push(&l->strokes, tmp[k]);
    }
    free(tmp);
}

static void
sel_op_free(SelOp* op)
{
    for ( i32 i = 0; i < op->n; ++i ) {
        free(op->items[i].old_pts);
        free(op->items[i].new_pts);
        free(op->items[i].old_angles);
        free(op->items[i].new_angles);
    }
    free(op->items);
    free(op->items2);
    *op = {};
}

static Stroke
sel_copy_clipped(Milton* milton, Stroke* st, StrokeMask* mask)
{
    Stroke copy = *st;
    copy.points = arena_alloc_array(&milton->canvas->arena, st->num_points, v2l);
    copy.pressures = arena_alloc_array(&milton->canvas->arena, st->num_points, f32);
    memcpy(copy.points, st->points, sizeof(v2l) * (size_t)st->num_points);
    memcpy(copy.pressures, st->pressures, sizeof(f32) * (size_t)st->num_points);
    if ( st->angles ) {
        copy.angles = arena_alloc_array(&milton->canvas->arena, st->num_points, f32);
        memcpy(copy.angles, st->angles, sizeof(f32) * (size_t)st->num_points);
    }
    // Both halves still represent the complete native stroke. The
    // displayed points alone can all coincide at an overview zoom.
    if (auto* world=milton->canvas->infinite) {
        if (auto* source=world->lookup(st->points,st->num_points,st->brush.radius))
            world->sources[copy.points]=*source;
    }
    copy.mask = mask;
    copy.render_handle = 0;
    copy.id = milton->canvas->stroke_id_count++;
    return copy;
}

static void
sel_materialize_cut(Milton* milton,Layer* l)
{
    auto* s=milton->selection;
    auto& op=s->pending_cut;
    if (!op.n || s->cut_applied) return;
    for (i32 i=0;i<op.n2;++i) {
        auto* original=get(&l->strokes,op.items[i/2].index);
        auto& piece=op.items2[i].stroke;
        piece=sel_copy_clipped(milton,original,piece.mask);
    }
    i32 cut=0;
    for (i32 i=0;i<s->n;++i) {
        auto& index=s->items[i].index;
        while (cut<op.n && op.items[cut].index<=index) ++cut;
        index+=cut;
    }
    list_remove(milton,l,op.items,op.n);
    list_insert(l,op.items2,op.n2);
    s->cut_applied=true;
}

static void
sel_discard_cut(Milton* milton)
{
    auto* s=milton->selection;
    auto& op=s->pending_cut;
    if (s->cut_applied) {
        if (auto* l=sel_layer(milton)) {
            list_remove(milton,l,op.items2,op.n2);
            list_insert(l,op.items,op.n);
            milton->render_settings.do_full_redraw=true;
        }
    }
    s->cut_applied=false;
    sel_op_free(&op);
    for (auto* mask:s->pending_masks) stroke_mask_free(mask);
    release(&s->pending_masks);
    s->pending_masks={};
}

static void
sel_adopt_temps(Milton* milton)
{
    Selection* s = milton->selection;
    for ( i64 i = 0; i < s->temps.count; ++i ) { push(&milton->canvas->masks, s->temps.data[i]); }
    reset(&s->temps);
}

static void
sel_free_items(Milton* milton)
{
    Selection* s = milton->selection;
    sel_discard_cut(milton);
    // Strokes may still reference transformed masks, so the canvas takes ownership of them.
    sel_adopt_temps(milton);
    s->region_orig = s->region;
    for ( i32 i = 0; i < s->n; ++i ) {
        free(s->items[i].orig_pts);
        free(s->items[i].orig_angles);
    }
    free(s->items);
    s->items = NULL;
    s->n = 0;
    s->active = false;
    if ( s->xform_mode && s->resume_lasso ) { s->armed = true; }
    s->resume_lasso = false;
    s->xform_mode = false;
}

static void
sel_clear_stack(DArray<SelOp>* stack)
{
    while ( stack->count > 0 ) {
        SelOp op = pop(stack);
        sel_op_free(&op);
    }
}

static void
sel_push_op(Milton* milton, SelOp op)
{
    Selection* s = milton->selection;
    push(&s->undo, op);
    HistoryElement h = { HistoryElement_SELECTION_OP, -1 };
    push(&milton->canvas->history, h);
    clear_stroke_redo(milton);
    s->dirty = true;
}

static void
sel_commit_cut(Milton* milton)
{
    auto* s=milton->selection;
    if (!s->cut_applied) return;
    for (auto* mask:s->pending_masks) push(&milton->canvas->masks,mask);
    release(&s->pending_masks);
    s->pending_masks={};
    sel_push_op(milton,s->pending_cut);
    s->pending_cut={};
    s->cut_applied=false;
}

// Records a change of the marching-ants area so Ctrl+Z restores the previous one.
static void
sel_push_region_op(Milton* milton, StrokeMask* old_region)
{
    Selection* s = milton->selection;
    if ( s->region == old_region ) { return; }
    SelOp op = {};
    op.kind = SelOp_REGION;
    op.layer_id = -1;
    op.old_region = old_region;
    op.new_region = s->region;
    sel_push_op(milton, op);
}

// ---- Snapshot and transform

// Whether p passes every level of the clip chain (the pixels a masked stroke can paint).
static b32
sel_mask_contains(StrokeMask* mask, v2l p)
{
    for ( StrokeMask* level = mask; level; level = level->parent ) {
        b32 inside = false;
        Rect b = level->bounds;
        if ( level->count >= 3 && p.x >= b.left && p.x <= b.right && p.y >= b.top && p.y <= b.bottom ) {
            v2l o = level->points[0];
            double x = canvas_coordinate_difference(p.x, o.x), y = canvas_coordinate_difference(p.y, o.y);
            for ( i32 i = 0, j = level->count - 1; i < level->count; j = i++ ) {
                double xi = canvas_coordinate_difference(level->points[i].x, o.x);
                double yi = canvas_coordinate_difference(level->points[i].y, o.y);
                double xj = canvas_coordinate_difference(level->points[j].x, o.x);
                double yj = canvas_coordinate_difference(level->points[j].y, o.y);
                if ( ((yi > y) != (yj > y)) && (x < (xj - xi) * (y - yi) / (yj - yi) + xi) ) { inside = !inside; }
            }
        }
        if ( inside == level->inverted ) { return false; }
    }
    return true;
}

// A fine polygon can project to a line or a single point. Its lack of
// area on the active grid is not evidence that it clips out the stroke.
static bool sel_fine_mask(const InfiniteCanvas* world,StrokeMask* mask)
{
    if (!world) return false;
    for (;mask;mask=mask->parent) {
        auto* source=world->lookup(mask->points,mask->count,0);
        if (source && world->frames[source->frame].level<world->frames[world->current].level) return true;
    }
    return false;
}

// Take the current strokes as the new original and reset the box around them.
static void
sel_snapshot(Milton* milton)
{
    Selection* s = milton->selection;
    Layer* l = sel_layer(milton);
    if ( !l ) { return; }

    s->origin = {};
    for ( i32 i = 0; i < s->n; ++i ) {
        Stroke* st = get(&l->strokes, s->items[i].index);
        if ( st->num_points > 0 ) { s->origin = st->points[0]; break; }
    }
    s->box_angle = s->region && milton->view && milton->settings && !milton->settings->lasso_whole
                 ? milton->view->angle : 0;
    SelExtent box{s->origin,cos(s->box_angle),sin(s->box_angle)};
    i32 cut=0;
    for ( i32 i = 0; i < s->n; ++i ) {
        SelItem* it = &s->items[i];
        Stroke* st = get(&l->strokes, it->index);
        free(it->orig_pts);
        free(it->orig_angles);
        it->orig_angles = NULL;
        it->num_points = st->num_points;
        it->orig_pts = (v2l*)malloc(sizeof(v2l) * (size_t)(st->num_points > 0 ? st->num_points : 1));
        memcpy(it->orig_pts, st->points, sizeof(v2l) * (size_t)st->num_points);
        if ( st->angles ) {
            it->orig_angles = (f32*)malloc(sizeof(f32) * (size_t)st->num_points);
            if ( !it->orig_angles ) { milton_die_gracefully(loc(TXT_fatal_selection_angles)); }
            memcpy(it->orig_angles, st->angles, sizeof(f32) * (size_t)st->num_points);
        }
        it->orig_radius = st->brush.radius;
        it->orig_ax = st->brush.shape_axis_x;
        it->orig_ay = st->brush.shape_axis_y;
        it->orig_mask = st->mask;
        auto& op=s->pending_cut;
        while (cut<op.n && op.items[cut].index<it->index) ++cut;
        if (cut<op.n && op.items[cut].index==it->index)
            it->orig_mask=op.items2[2*cut+1].stroke.mask;

        Rect visible=sel_paint_box(st);
        SelExtent part{box.origin,box.cs,box.sn};
        if (it->orig_mask && !sel_clip_area(visible,it->orig_mask,nullptr,false,&part)) {
            if (!sel_fine_mask(milton->canvas->infinite,it->orig_mask)) continue;
            visible=sel_paint_box(st);
        }
        if (part.left>part.right) {
            for (i64 x:{visible.left,visible.right})
                for (i64 y:{visible.top,visible.bottom}) part.include({x,y});
        }
        box.left=min(box.left,part.left);
        box.right=max(box.right,part.right);
        box.top=min(box.top,part.top);
        box.bottom=max(box.bottom,part.bottom);
    }
    if (box.left>box.right || box.top>box.bottom) {
        sel_free_items(milton);
        return;
    }
    double u=(box.left+box.right)*.5,v=(box.top+box.bottom)*.5;
    s->c0x=u*box.cs-v*box.sn;
    s->c0y=u*box.sn+v*box.cs;
    s->h0x=max((box.right-box.left)*.5,1.);
    s->h0y=max((box.bottom-box.top)*.5,1.);
    s->cx = s->c0x; s->cy = s->c0y;
    s->theta = 0; s->sx = 1; s->sy = 1;
    s->region_orig = s->region;
}

static b32
sel_is_dirty(Selection* s)
{
    return s->cx != s->c0x || s->cy != s->c0y || s->theta != 0 || s->sx != 1 || s->sy != 1;
}

static b32
sel_round_coordinate(double value, i64* result)
{
    double rounded = floor(value + 0.5);
    if ( !(rounded >= -9223372036854775808.0 && rounded < 9223372036854775808.0) ) {
        return false;
    }
    *result = (i64)rounded;
    return true;
}

static b32
sel_add_local_coordinate(i64 origin, double value, i64* result)
{
    return canvas_add_integral_offset(origin, floor(value + 0.5), result);
}

// Scale along the two handle axes, then apply the user's rotation.
static void
sel_scale_vector(Selection* s,double& x,double& y)
{
    if (s->box_angle==0 || s->sx==s->sy) {
        x*=s->sx;
        y*=s->sy;
        return;
    }
    double cs=cos(s->box_angle),sn=sin(s->box_angle);
    double u=(x*cs+y*sn)*s->sx,v=(y*cs-x*sn)*s->sy;
    x=u*cs-v*sn;
    y=u*sn+v*cs;
}

static b32
sel_transformed_point(Selection* s, v2l original, double cs, double sn, v2l* point)
{
    double dx = (canvas_coordinate_difference(original.x, s->origin.x) - s->c0x);
    double dy = (canvas_coordinate_difference(original.y, s->origin.y) - s->c0y);
    sel_scale_vector(s,dx,dy);
    double px = s->cx + dx * cs - dy * sn;
    double py = s->cy + dx * sn + dy * cs;
    return sel_add_local_coordinate(s->origin.x, px, &point->x)
           && sel_add_local_coordinate(s->origin.y, py, &point->y);
}

static b32
sel_transformed_radius(i64 original, double rs, i64* radius)
{
    if ( original < 0 ) { return false; }
    if ( rs == 1.0 ) {
        *radius = max(original, (i64)1);
        return true;
    }
    if ( !sel_round_coordinate((double)original * rs, radius) ) { return false; }
    *radius = max(*radius, (i64)1);
    return true;
}

static StrokeMask*
sel_transformed_mask(Selection* s, StrokeMask* mask, double cs, double sn,
                     DArray<StrokeMask*>* from, DArray<StrokeMask*>* to, b32* ok)
{
    if ( !mask || !*ok ) { return mask; }
    for ( i64 i = 0; i < from->count; ++i ) {
        if ( from->data[i] == mask ) { return to->data[i]; }
    }
    StrokeMask* parent = sel_transformed_mask(s, mask->parent, cs, sn, from, to, ok);
    if ( !*ok ) { return NULL; }
    v2l* points = (v2l*)malloc(sizeof(v2l) * (size_t)mask->count);
    if ( !points ) { milton_die_gracefully(loc(TXT_fatal_selection_mask)); }
    for ( i32 p = 0; p < mask->count && *ok; ++p ) {
        *ok = sel_transformed_point(s, mask->points[p], cs, sn, &points[p]);
    }
    StrokeMask* result = *ok ? stroke_mask_create(points, mask->count) : NULL;
    free(points);
    if ( result ) {
        result->inverted = mask->inverted;
        result->parent = parent;
        result->depth = mask->depth;
        // Keep masks cut from the same polygon (e.g. the region and its inverse) recognizable after the move.
        for ( i64 i = 0; i < from->count; ++i ) {
            if ( from->data[i]->shape == mask->shape ) { result->shape = to->data[i]->shape; break; }
        }
        push(from, mask);
        push(to, result);
    }
    return result;
}

// A selection fill is a round hard capsule along the long axis of its mask's bounds, wide enough to cover
// the whole rectangle; the mask clips it to the area. Transforms regenerate it from the moved mask.
static b32
sel_fill_geometry(Milton* milton, Rect b, v2l* points, i64* radius)
{
    double w = canvas_coordinate_difference(b.right, b.left);
    double h = canvas_coordinate_difference(b.bottom, b.top);
    if ( !(w >= 0 && h >= 0) ) { return false; }
    double half = min(w, h) * 0.5;
    // The margin keeps the antialiased capsule rim and float precision away from the clip edge.
    double r = ceil(half + half * 0.25 + 4.0);
    i64 limit = milton->persist && milton->persist->mlt_binary_version < MLT_VERSION_WIDE_BRUSH
                ? (i64)INT32_MAX : ((i64)1 << 62);
    if ( !(r <= (double)limit) ) { return false; }
    i64 mid;
    if ( w >= h ) {
        if ( !canvas_add_integral_offset(b.top, floor(h * 0.5), &mid) ) { return false; }
        points[0] = {b.left, mid};
        points[1] = {b.right, mid};
    } else {
        if ( !canvas_add_integral_offset(b.left, floor(w * 0.5), &mid) ) { return false; }
        points[0] = {mid, b.top};
        points[1] = {mid, b.bottom};
    }
    for ( i32 i = 0; i < 2; ++i ) {
        i64 t;
        if ( !canvas_add_integral_offset(points[i].x, -r, &t) || !canvas_add_integral_offset(points[i].x, r, &t)
             || !canvas_add_integral_offset(points[i].y, -r, &t) || !canvas_add_integral_offset(points[i].y, r, &t) ) {
            return false;
        }
    }
    *radius = (i64)r;
    return true;
}

static StrokeMask*
sel_mask_root(StrokeMask* mask)
{
    while ( mask && mask->parent ) { mask = mask->parent; }
    return mask;
}

static b32
sel_apply(Milton* milton)
{
    Selection* s = milton->selection;
    Layer* l = sel_layer(milton);
    if ( !l ) { return false; }

    double cs = cos(s->theta), sn = sin(s->theta);
    double rs = sqrt(fabs(s->sx * s->sy));
    b32 identity = !sel_is_dirty(s);
    if (identity && s->pending_cut.n && !s->cut_applied) return true;

    for ( i32 i = 0; i < s->n; ++i ) {
        SelItem* it = &s->items[i];
        i64 radius;
        if ( !sel_transformed_radius(it->orig_radius, rs, &radius) ) {
            s->toast_n = -1;
            s->toast_until = SDL_GetTicks() + 3000;
            return false;
        }
        if ( !identity ) {
            for ( i32 p = 0; p < it->num_points; ++p ) {
                v2l point;
                Stroke* stroke = get(&l->strokes, it->index);
                if ( !sel_transformed_point(s, it->orig_pts[p], cs, sn, &point)
                     || (stroke->bristles && !bristle_point_fits(point, radius)) ) {
                    s->toast_n = -1;
                    s->toast_until = SDL_GetTicks() + 3000;
                    return false;
                }
            }
        }
    }

    DArray<StrokeMask*> mask_from = {};
    DArray<StrokeMask*> mask_to = {};
    b32 masks_ok = true;
    StrokeMask* region = s->region_orig;
    if ( !identity ) {
        region = sel_transformed_mask(s, s->region_orig, cs, sn, &mask_from, &mask_to, &masks_ok);
        for ( i32 i = 0; i < s->n && masks_ok; ++i ) {
            sel_transformed_mask(s, s->items[i].orig_mask, cs, sn, &mask_from, &mask_to, &masks_ok);
        }
    }
    if ( !masks_ok ) {
        for ( i64 i = 0; i < mask_to.count; ++i ) { stroke_mask_free(mask_to.data[i]); }
        release(&mask_from);
        release(&mask_to);
        s->toast_n = -1;
        s->toast_until = SDL_GetTicks() + 3000;
        return false;
    }
    auto new_mask_for = [&](StrokeMask* orig) {
        for ( i64 m = 0; m < mask_from.count; ++m ) {
            if ( mask_from.data[m] == orig ) { return mask_to.data[m]; }
        }
        return orig;
    };
    // Scaling a capsule cannot follow a non-uniform transform, so fills are rebuilt around their moved mask.
    auto fill_geometry = [&](SelItem* it, v2l* points, i64* radius) {
        StrokeMask* root = sel_mask_root(new_mask_for(it->orig_mask));
        return root && !root->inverted && sel_fill_geometry(milton, root->bounds, points, radius);
    };
    for ( i32 i = 0; i < s->n && !identity; ++i ) {
        SelItem* it = &s->items[i];
        Stroke* st = get(&l->strokes, it->index);
        v2l points[2];
        i64 radius;
        if ( (st->flags & StrokeFlag_FILL) && st->num_points == 2 && !fill_geometry(it, points, &radius) ) {
            for ( i64 m = 0; m < mask_to.count; ++m ) { stroke_mask_free(mask_to.data[m]); }
            release(&mask_from);
            release(&mask_to);
            s->toast_n = -1;
            s->toast_until = SDL_GetTicks() + 3000;
            return false;
        }
    }
    sel_materialize_cut(milton,l);
    s->region = region;

    for ( i32 i = 0; i < s->n; ++i ) {
        SelItem* it = &s->items[i];
        Stroke* st = get(&l->strokes, it->index);
        st->mask = new_mask_for(it->orig_mask);
        for ( i32 p = 0; p < it->num_points; ++p ) {
            if ( identity ) {
                st->points[p] = it->orig_pts[p];
            } else {
                sel_transformed_point(s, it->orig_pts[p], cs, sn, &st->points[p]);
            }
            if ( st->angles ) {
                if ( identity ) {
                    st->angles[p] = it->orig_angles[p];
                } else {
                    double ax = cos(it->orig_angles[p]);
                    double ay = sin(it->orig_angles[p]);
                    sel_scale_vector(s,ax,ay);
                    st->angles[p] = (f32)atan2(ax * sn + ay * cs, ax * cs - ay * sn);
                }
            }
        }
        sel_transformed_radius(it->orig_radius, rs, &st->brush.radius);
        if ( !identity && (st->flags & StrokeFlag_FILL) && st->num_points == 2 ) {
            fill_geometry(it, st->points, &st->brush.radius);
        }

        if ( identity ) {
            st->brush.shape_axis_x = it->orig_ax;
            st->brush.shape_axis_y = it->orig_ay;
        } else {
            double ax = it->orig_ax;
            double ay = it->orig_ay;
            sel_scale_vector(s,ax,ay);
            double rx = ax * cs - ay * sn;
            double ry = ax * sn + ay * cs;
            double len = sqrt(rx*rx + ry*ry);
            if ( len > 1e-9 ) {
                st->brush.shape_axis_x = (f32)(rx / len);
                st->brush.shape_axis_y = (f32)(ry / len);
            }
        }
        st->bounding_rect = bounding_box_for_stroke(st);
        gpu_free_strokes(st, 1, milton->renderer);
    }
    // No stroke references the previous preview masks any more.
    for ( i64 i = 0; i < s->temps.count; ++i ) { stroke_mask_free(s->temps.data[i]); }
    release(&s->temps);
    s->temps = mask_to;
    release(&mask_from);
    list_refresh_bounds(l);
    milton->render_settings.do_full_redraw = true;
    return true;
}

static void
sel_commit_xform(Milton* milton)
{
    Selection* s = milton->selection;
    if ( !s->active || !sel_is_dirty(s) ) { return; }
    Layer* l = sel_layer(milton);
    if ( !l ) { return; }

    SelOp op = {};
    sel_commit_cut(milton);
    op.kind = SelOp_TRANSFORM;
    auto* world = milton->canvas->infinite;
    if (world) milton_flush_save(milton);
    double ax=1,ay=0,bx=0,by=1;
    sel_scale_vector(s,ax,ay);
    sel_scale_vector(s,bx,by);
    double cs=cos(s->theta),sn=sin(s->theta);
    std::optional<InfiniteCanvas::Transform> transform;
    if (world) transform.emplace(world->frames[world->current],s->origin,s->c0x,s->c0y,s->cx,s->cy,
        ax*cs-ay*sn,bx*cs-by*sn,ax*sn+ay*cs,bx*sn+by*cs,sqrt(fabs(s->sx*s->sy)));
    op.layer_id = s->layer_id;
    op.n = s->n;
    op.items = (SelOpItem*)calloc((size_t)s->n, sizeof(SelOpItem));
    for ( i32 i = 0; i < s->n; ++i ) {
        SelItem* it = &s->items[i];
        SelOpItem* oi = &op.items[i];
        Stroke* st = get(&l->strokes, it->index);
        oi->index = it->index;
        oi->num_points = it->num_points;
        oi->old_pts = it->orig_pts;  // Ownership moves to the op
        it->orig_pts = NULL;
        oi->old_angles = it->orig_angles;
        it->orig_angles = NULL;
        if ( st->angles ) {
            oi->new_angles = (f32*)malloc(sizeof(f32) * (size_t)it->num_points);
            if ( !oi->new_angles ) { milton_die_gracefully(loc(TXT_fatal_selection_angles)); }
            memcpy(oi->new_angles, st->angles, sizeof(f32) * (size_t)it->num_points);
        }
        oi->new_pts = (v2l*)malloc(sizeof(v2l) * (size_t)(it->num_points > 0 ? it->num_points : 1));
        memcpy(oi->new_pts, st->points, sizeof(v2l) * (size_t)it->num_points);
        oi->old_radius = it->orig_radius;
        oi->new_radius = st->brush.radius;
        if (world) {
            world->sources.erase(oi->old_pts);
            world->sources.erase(oi->new_pts);
            world->commit_transform(st->points,oi->old_pts,oi->new_pts,oi->num_points,oi->old_radius,oi->new_radius,*transform);
            auto* before = it->orig_mask;
            auto* after = st->mask;
            while (before && after && before!=after && before->count==after->count) {
                world->commit_transform(before->points,before->points,after->points,before->count,0,0,*transform);
                before = before->parent;
                after = after->parent;
            }
        }
        oi->old_ax = it->orig_ax; oi->old_ay = it->orig_ay;
        oi->new_ax = st->brush.shape_axis_x; oi->new_ay = st->brush.shape_axis_y;
        oi->old_mask = it->orig_mask;
        oi->new_mask = st->mask;
    }
    op.old_region = s->region_orig;
    op.new_region = s->region;
    sel_adopt_temps(milton);
    sel_push_op(milton, op);
    sel_snapshot(milton);
}

static void
sel_cancel_xform(Milton* milton)
{
    Selection* s = milton->selection;
    if ( !s->active ) { return; }
    s->cx = s->c0x; s->cy = s->c0y; s->theta = 0; s->sx = 1; s->sy = 1;
    sel_apply(milton);
}

static void
sel_deselect(Milton* milton)
{
    sel_commit_xform(milton);
    sel_free_items(milton);
}

static void
sel_do_delete(Milton* milton)
{
    Selection* s = milton->selection;
    sel_commit_xform(milton);
    Layer* l = sel_layer(milton);
    if ( !l || s->n == 0 ) { sel_free_items(milton); return; }

    SelOp op = {};
    sel_materialize_cut(milton,l);
    sel_commit_cut(milton);
    op.kind = SelOp_DELETE;
    op.layer_id = s->layer_id;
    op.n = s->n;
    op.items = (SelOpItem*)calloc((size_t)s->n, sizeof(SelOpItem));
    for ( i32 i = 0; i < s->n; ++i ) {
        op.items[i].index = s->items[i].index;
    }
    list_remove(milton, l, op.items, op.n);
    sel_push_op(milton, op);
    sel_free_items(milton);
    milton->render_settings.do_full_redraw = true;
}

