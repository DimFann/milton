// Marching-ants selection area, free transform of the strokes inside it, and erased-stroke cleanup. See selection.h.

#include "selection.h"
#include "milton.h"
#include "gui.h"

enum SelOpKind
{
    SelOp_DELETE,
    SelOp_TRANSFORM,
    SelOp_CUT,
    SelOp_REGION,  // Only the marching-ants area changed: old_region -> new_region.
};

struct SelItem
{
    i32     index;          // Index in the layer's stroke list
    i32     num_points;
    v2l*    orig_pts;       // Points as of the last committed state (malloc'd)
    f32*    orig_angles;
    i64     orig_radius;
    f32     orig_ax, orig_ay;
    StrokeMask* orig_mask;
};

struct SelOpItem
{
    i32     index;
    i32     num_points;
    v2l*    old_pts;        // TRANSFORM only (malloc'd)
    v2l*    new_pts;
    f32*    old_angles;
    f32*    new_angles;
    i64     old_radius, new_radius;
    f32     old_ax, old_ay, new_ax, new_ay;
    StrokeMask* old_mask;
    StrokeMask* new_mask;
    Stroke  stroke;         // DELETE only
};

struct SelOp
{
    i32         kind;
    i32         layer_id;
    i32         n;
    SelOpItem*  items;      // Ascending by index
    i32         n2;         // CUT only: the pieces that replace items
    SelOpItem*  items2;     // Ascending by index in the cut layer
    StrokeMask* old_region; // TRANSFORM and REGION only
    StrokeMask* new_region;
};

// An erased-stroke cleanup tied to the eraser stroke that caused it, so it undoes together with it.
struct AutoOp
{
    SelOp   op;
    i64     hist_pos;
};

enum SelState
{
    SelState_IDLE,
    SelState_LASSO,
    SelState_MOVE,
    SelState_XFORM_DRAG,
};

enum SelDrag
{
    SelDrag_TRANSLATE,
    SelDrag_ROTATE,
    SelDrag_SCALE,
};

enum SelLassoOp
{
    SelLasso_REPLACE,
    SelLasso_ADD,
    SelLasso_SUBTRACT,
};

struct Selection
{
    SelectionCommand pending;
    b32         armed;
    b32         resume_lasso;   // Re-arm the lasso when the Ctrl+T transform it was interrupted by ends.
    i32         lasso_op;       // SelLassoOp captured when the lasso drag starts.
    SelState    state;
    b32         prev_down;
    b32         dirty;
    b32         input_rejected;

    DArray<v2l> lasso;          // Canvas space
    v2f         last_lasso_raster;  // Filtered raster position of the last lasso point.
    SmoothFilter lasso_filter;      // Same position filter as brush strokes.

    // The marching-ants area. It clips new strokes and is the source for Ctrl+T and Delete.
    StrokeMask* region;         // Registered in CanvasState::masks, or one of 	emps during a transform.
    StrokeMask* region_orig;    // Region as of the last committed transform state.
    DArray<StrokeMask*> temps;  // Transformed masks owned by the selection until commit.
    u64         bridges_serial; // Mask serial that bridges describes.
    u8*         bridges;        // Per-edge flags for the region's outline bridges, or NULL.
    const u8*   lasso_bridges;  // Bridge flags for s->lasso while picking from the region.

    b32         active;
    i32         layer_id;
    i32         n;
    SelItem*    items;

    // Box and drag coordinates are relative to this canvas-space origin.
    v2l         origin;
    double      c0x, c0y, h0x, h0y;
    double      cx, cy, theta, sx, sy;
    b32         xform_mode;

    // Drag state
    i32         drag_kind;
    double      drag_mx, drag_my;
    double      s_cx, s_cy, s_theta, s_sx, s_sy;
    i32         hx, hy;
    double      anchor_x, anchor_y;
    double      rot_start;

    DArray<SelOp> undo;
    DArray<SelOp> redo;

    DArray<AutoOp> auto_undo;
    DArray<AutoOp> auto_redo;

    i32         toast_n;
    u32         toast_until;
    b32         overlay_precision_limited;
};

Selection*
selection_create(Arena* arena)
{
    Selection* s = arena_alloc_elem(arena, Selection);
    memset(s, 0, sizeof(*s));
    return s;
}

void
selection_command(Milton* milton, SelectionCommand cmd)
{
    milton->selection->pending = cmd;
}

b32
selection_transform_active(Milton* milton)
{
    Selection* s = milton->selection;
    return s->xform_mode || s->armed;
}

b32
selection_is_dragging(Milton* milton)
{
    Selection* s = milton->selection;
    return s->state == SelState_MOVE || s->state == SelState_XFORM_DRAG;
}

b32
selection_lasso_armed(Milton* milton)
{
    return milton->selection && milton->selection->armed;
}

StrokeMask*
selection_region(Milton* milton)
{
    Selection* s = milton->selection;
    // While transforming, the preview region is a temporary mask, so use the committed one.
    return s->xform_mode ? s->region_orig : s->region;
}

void
selection_warn_stroke_input(Milton* milton, b32 invalid_grid)
{
    milton->selection->toast_n = invalid_grid ? -4 : -3;
    milton->selection->toast_until = SDL_GetTicks() + 3000;
}

void
selection_warn_navigation_coordinate_limit(Milton* milton)
{
    milton->selection->toast_n = -5;
    milton->selection->toast_until = SDL_GetTicks() + 3000;
}

static b32
sel_canvas_point_in_box(Milton* milton, v2l m)
{
    Selection* s = milton->selection;
    double local_x = canvas_coordinate_difference(m.x, s->origin.x);
    double local_y = canvas_coordinate_difference(m.y, s->origin.y);
    if ( !(fabs(local_x) <= CANVAS_LOCAL_TRANSFORM_LIMIT
           && fabs(local_y) <= CANVAS_LOCAL_TRANSFORM_LIMIT) ) { return false; }
    double cs = cos(s->theta), sn = sin(s->theta);
    double rx = local_x - s->cx;
    double ry = local_y - s->cy;
    double lx = rx * cs + ry * sn;
    double ly = -rx * sn + ry * cs;
    return fabs(lx) <= s->h0x * s->sx && fabs(ly) <= s->h0y * s->sy;
}

static b32
sel_point_in_box(Milton* milton, v2l raster)
{
    v2l point;
    return try_raster_to_canvas_with_scale(milton->view, raster, milton->view->scale, &point)
           && sel_canvas_point_in_box(milton, point);
}

void
selection_disarm_lasso(Milton* milton)
{
    Selection* s = milton->selection;
    if ( s->armed && s->state == SelState_IDLE ) {
        s->armed = false;
    }
    s->resume_lasso = false;
}

i32
selection_cursor(Milton* milton)
{
    Selection* s = milton->selection;
    if ( s->state == SelState_LASSO || s->armed ) { return 1; }
    if ( s->state == SelState_MOVE || s->state == SelState_XFORM_DRAG ) { return 2; }
    if ( s->active ) {
        if ( s->xform_mode ) { return 2; }
        if ( !gui_point_hovers(milton->gui, milton->platform->pointer)
             && sel_point_in_box(milton, VEC2L(milton->platform->pointer)) ) {
            return 2;
        }
    }
    return 0;
}

b32
selection_take_dirty(Milton* milton)
{
    b32 d = milton->selection->dirty;
    milton->selection->dirty = false;
    return d;
}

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

// The part of a stroke's bounds its clip chain can show.
static Rect
sel_masked_bounds(Stroke* st)
{
    Rect r = st->bounding_rect;
    for ( StrokeMask* level = st->mask; level; level = level->parent ) {
        if ( level->inverted ) { continue; }
        // Paint is clipped exactly at the polygon.
        r.left = max(r.left, level->bounds.left);
        r.right = min(r.right, level->bounds.right);
        r.top = max(r.top, level->bounds.top);
        r.bottom = min(r.bottom, level->bounds.bottom);
    }
    if ( r.left > r.right || r.top > r.bottom ) { return st->bounding_rect; }
    return r;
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
    double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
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
            if ( !it->orig_angles ) { milton_die_gracefully("Cannot allocate selection angles."); }
            memcpy(it->orig_angles, st->angles, sizeof(f32) * (size_t)st->num_points);
        }
        it->orig_radius = st->brush.radius;
        it->orig_ax = st->brush.shape_axis_x;
        it->orig_ay = st->brush.shape_axis_y;
        it->orig_mask = st->mask;

        Rect visible = sel_masked_bounds(st);
        minx = min(minx, canvas_coordinate_difference(visible.left, s->origin.x));
        miny = min(miny, canvas_coordinate_difference(visible.top, s->origin.y));
        maxx = max(maxx, canvas_coordinate_difference(visible.right, s->origin.x));
        maxy = max(maxy, canvas_coordinate_difference(visible.bottom, s->origin.y));
    }
    s->c0x = (minx + maxx) * 0.5;
    s->c0y = (miny + maxy) * 0.5;
    s->h0x = max((maxx - minx) * 0.5, 1.0);
    s->h0y = max((maxy - miny) * 0.5, 1.0);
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

static b32
sel_transformed_point(Selection* s, v2l original, double cs, double sn, v2l* point)
{
    double dx = (canvas_coordinate_difference(original.x, s->origin.x) - s->c0x) * s->sx;
    double dy = (canvas_coordinate_difference(original.y, s->origin.y) - s->c0y) * s->sy;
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
    if ( !points ) { milton_die_gracefully("Cannot allocate selection mask."); }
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
                if ( !sel_transformed_point(s, it->orig_pts[p], cs, sn, &point) ) {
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
                    double ax = cos(it->orig_angles[p]) * s->sx;
                    double ay = sin(it->orig_angles[p]) * s->sy;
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
            double ax = it->orig_ax * s->sx;
            double ay = it->orig_ay * s->sy;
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
    op.kind = SelOp_TRANSFORM;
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
            if ( !oi->new_angles ) { milton_die_gracefully("Cannot allocate selection angles."); }
            memcpy(oi->new_angles, st->angles, sizeof(f32) * (size_t)it->num_points);
        }
        oi->new_pts = (v2l*)malloc(sizeof(v2l) * (size_t)(it->num_points > 0 ? it->num_points : 1));
        memcpy(oi->new_pts, st->points, sizeof(v2l) * (size_t)it->num_points);
        oi->old_radius = it->orig_radius;
        oi->new_radius = st->brush.radius;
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
        platform_dialog("Cleanup could change the appearance of Blur strokes or isolated merged groups on this layer.", "Cannot clean up layer");
        return;
    }
    i64 count = l->strokes.count;
    u8* covered = (u8*)calloc((size_t)count, 1);
    double margin = (double)milton->view->scale * 2.0;
    i32 n = 0;
    for ( i64 j = 1; j < count; ++j ) {
        Stroke* e = get(&l->strokes, j);
        if ( !sel_eraser_is_opaque(e) ) { continue; }
        for ( i64 i = 0; i < j; ++i ) {
            if ( covered[i] ) { continue; }
            if ( sel_stroke_covered_by(get(&l->strokes, i), e, margin) ) {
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
        if ( !sel_stroke_covered_by(get(&l->strokes, i), e, margin) ) { continue; }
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

static i32
merge_max_group_id(LayerGroup* groups)
{
    i32 maximum = 0;
    for ( LayerGroup* group = groups; group; group = group->next ) {
        maximum = max(maximum, group->id);
        maximum = max(maximum, merge_max_group_id(group->children));
    }
    return maximum;
}

static void
merge_shift_groups(LayerGroup* groups, i32 offset)
{
    for ( LayerGroup* group = groups; group; group = group->next ) {
        group->id += offset;
        merge_shift_groups(group->children, offset);
    }
}

b32
layer_merge_down(Milton* milton)
{
    Layer* up = milton->canvas->working_layer;
    Layer* dn = up ? up->prev : NULL;
    if ( !dn || !(up->flags & LayerFlags_VISIBLE) || !(dn->flags & LayerFlags_VISIBLE) ) {
        platform_dialog("Merge Down requires two visible layers.", "Cannot merge layers");
        return false;
    }
    if ( max(layer::group_depth(up->groups), layer::group_depth(dn->groups)) >= MAX_LAYER_GROUP_DEPTH
         || layer::group_count(up->groups) + layer::group_count(dn->groups) + 2 > MAX_LAYER_GROUP_COUNT ) {
        platform_dialog("This merge would exceed the isolated group nesting or count limit.", "Cannot merge layers");
        return false;
    }
    selection_finish(milton);
    i32 dn_max = merge_max_group_id(dn->groups);
    i32 up_max = merge_max_group_id(up->groups);
    i32 offset = dn_max + 1;
    LayerGroup* lower = arena_alloc_elem(&milton->canvas->arena, LayerGroup);
    LayerGroup* upper = arena_alloc_elem(&milton->canvas->arena, LayerGroup);
    *lower = {};
    *upper = {};
    lower->id = dn_max + 1;
    lower->alpha = dn->alpha;
    lower->effects = dn->effects;
    lower->children = dn->groups;
    lower->next = upper;
    upper->id = offset + up_max + 1;
    upper->alpha = up->alpha;
    upper->effects = up->effects;
    upper->children = up->groups;
    merge_shift_groups(up->groups, offset);
    for ( i64 i = 0; i < dn->strokes.count; ++i ) {
        Stroke* s = get(&dn->strokes, i);
        if ( !s->group_id ) { s->group_id = lower->id; }
    }
    i64 n = up->strokes.count;
    for ( i64 i = 0; i < n; ++i ) {
        Stroke s = *get(&up->strokes, i);
        s.layer_id = dn->id;
        s.group_id = s.group_id ? s.group_id + offset : upper->id;
        push(&dn->strokes, s);
    }
    dn->groups = lower;
    dn->alpha = 1;
    dn->effects = NULL;
    up->groups = NULL;
    reset(&up->strokes);
    dn->next = up->next;
    if ( up->next ) { up->next->prev = dn; }
    milton_set_working_layer(milton, dn);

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
        if ( !b->p || !b->q || !b->angle ) { milton_die_gracefully("Cannot allocate cut samples."); }
    }
    b->p[b->n] = p;
    b->q[b->n] = q;
    b->angle[b->n] = angle;
    ++b->n;
}

#include "optimize.cc"

// ---- Cutting eraser

struct CutCap
{
    double ax, ay, bx, by, R;
    double ux, uy, L;
    double minx, miny, maxx, maxy;  // Of the centre line
    // Rectangle brushes: convex hull (CCW) of the rectangle swept along the segment.
    b32 is_rect;
    i32 np;
    double hx[8], hy[8];
};

static void
sel_cap_build_rect_hull(CutCap* c, Stroke* cutter, i32 k, i32 k2)
{
    double axx = (double)cutter->brush.shape_axis_x, axy = (double)cutter->brush.shape_axis_y;
    double al = sqrt(axx * axx + axy * axy);
    if ( al < 1e-9 ) { axx = 1; axy = 0; al = 1; }
    axx /= al; axy /= al;
    double aspect = (double)cutter->brush.shape_aspect;
    double ends[2] = { sel_radius_at(cutter, k, false), sel_radius_at(cutter, k2, false) };
    double r = max(ends[0], ends[1]);
    double hl = r, hw = r * aspect;  // Half extents along the long axis and the short axis.
    double pts[16][2];
    i32 n = 0;
    for ( int e = 0; e < 2; ++e ) {
        if ( cutter->angles ) {
            double angle = cutter->angles[e ? k2 : k];
            axx = cos(angle);
            axy = sin(angle);
        }
        double pxx = -axy, pxy = axx;
        double cx = e ? c->bx : c->ax, cy = e ? c->by : c->ay;
        for ( int sx = -1; sx <= 1; sx += 2 ) {
            for ( int sy = -1; sy <= 1; sy += 2 ) {
                pts[n][0] = cx + axx * hl * sx + pxx * hw * sy;
                pts[n][1] = cy + axy * hl * sx + pxy * hw * sy;
                ++n;
            }
        }
    }
    // Monotone chain.
    i32 idx[8];
    for ( i32 i = 0; i < n; ++i ) { idx[i] = i; }
    for ( i32 i = 1; i < n; ++i ) {
        i32 v = idx[i]; i32 j = i - 1;
        while ( j >= 0 && (pts[idx[j]][0] > pts[v][0] || (pts[idx[j]][0] == pts[v][0] && pts[idx[j]][1] > pts[v][1])) ) { idx[j + 1] = idx[j]; --j; }
        idx[j + 1] = v;
    }
    auto cross = [&](i32 o, i32 a, i32 b) {
        return (pts[a][0] - pts[o][0]) * (pts[b][1] - pts[o][1]) - (pts[a][1] - pts[o][1]) * (pts[b][0] - pts[o][0]);
    };
    i32 hull[16]; i32 h = 0;
    for ( i32 i = 0; i < n; ++i ) {
        while ( h >= 2 && cross(hull[h - 2], hull[h - 1], idx[i]) <= 1e-9 ) { --h; }
        hull[h++] = idx[i];
    }
    i32 lower = h + 1;
    for ( i32 i = n - 2; i >= 0; --i ) {
        while ( h >= lower && cross(hull[h - 2], hull[h - 1], idx[i]) <= 1e-9 ) { --h; }
        hull[h++] = idx[i];
    }
    h -= 1;
    c->np = h > 8 ? 8 : h;
    for ( i32 i = 0; i < c->np; ++i ) { c->hx[i] = pts[hull[i]][0]; c->hy[i] = pts[hull[i]][1]; }
    c->is_rect = c->np >= 3;
}

// Parameter range [lo, hi] of segment A + tD (t in 0..1) that lies within `Rs` of the capsule.
// The capsule is convex, so the range is a single interval.
static b32
sel_cap_interval(const CutCap* c, double Rs, double Ax, double Ay, double Dx, double Dy, double* out_lo, double* out_hi)
{
    if ( c->is_rect ) {
        // Cyrus-Beck against the swept rectangle, with every edge pushed out by Rs.
        double t0 = 0.0, t1 = 1.0;
        for ( i32 i = 0; i < c->np; ++i ) {
            i32 j = (i + 1) % c->np;
            double ex = c->hx[j] - c->hx[i], ey = c->hy[j] - c->hy[i];
            double el = sqrt(ex * ex + ey * ey);
            if ( el < 1e-9 ) { continue; }
            double nx = ey / el, ny = -ex / el;  // Outward for CCW.
            double num = Rs - ((Ax - c->hx[i]) * nx + (Ay - c->hy[i]) * ny);  // Allowed: n.(P - v) <= Rs
            double den = Dx * nx + Dy * ny;
            if ( fabs(den) < 1e-12 ) {
                if ( num < 0.0 ) { return false; }
                continue;
            }
            double t = num / den;
            if ( den > 0 ) { if ( t < t1 ) { t1 = t; } }
            else { if ( t > t0 ) { t0 = t; } }
            if ( t0 > t1 ) { return false; }
        }
        *out_lo = t0;
        *out_hi = t1;
        return t0 <= t1;
    }
    double R = c->R + Rs;
    double lo = 2.0, hi = -1.0;
    auto add = [&](double a, double b) {
        if ( a <= b ) { lo = a < lo ? a : lo; hi = b > hi ? b : hi; }
    };
    auto disc = [&](double cx, double cy) {
        double fx = Ax - cx, fy = Ay - cy;
        double a = Dx * Dx + Dy * Dy;
        double b = 2.0 * (Dx * fx + Dy * fy);
        double cc = fx * fx + fy * fy - R * R;
        if ( a < 1e-12 ) {
            if ( cc <= 0 ) { add(0.0, 1.0); }
            return;
        }
        double dd = b * b - 4.0 * a * cc;
        if ( dd < 0 ) { return; }
        double sq = sqrt(dd);
        double t0 = (-b - sq) / (2.0 * a), t1 = (-b + sq) / (2.0 * a);
        add(t0 < 0.0 ? 0.0 : t0, t1 > 1.0 ? 1.0 : t1);
    };
    disc(c->ax, c->ay);
    disc(c->bx, c->by);
    if ( c->L > 0 ) {
        double fx = Ax - c->ax, fy = Ay - c->ay;
        double t0 = 0.0, t1 = 1.0;
        auto clip = [&](double al, double be, double l, double h) {
            if ( fabs(be) < 1e-12 ) {
                if ( al < l || al > h ) { t1 = -1.0; }
                return;
            }
            double ta = (l - al) / be, tb = (h - al) / be;
            if ( ta > tb ) { double tmp = ta; ta = tb; tb = tmp; }
            if ( ta > t0 ) { t0 = ta; }
            if ( tb < t1 ) { t1 = tb; }
        };
        clip(fx * c->ux + fy * c->uy, Dx * c->ux + Dy * c->uy, 0.0, c->L);
        clip(-fx * c->uy + fy * c->ux, -Dx * c->uy + Dy * c->ux, -R, R);
        if ( t0 <= t1 ) { add(t0, t1); }
    }
    *out_lo = lo;
    *out_hi = hi;
    return lo <= hi;
}

struct CutPiece
{
    v2l* p;
    f32* q;
    f32* angle;
    i32  n;
};

static void
sel_cut_impl(Milton* milton, Layer* l, Stroke* cutter, i64 limit, b32 push_undo, b32 cut_erasers)
{
    if ( !l || cutter->num_points <= 0 ) { return; }
    Selection* s = milton->selection;
    sel_deselect(milton);

    i32 m = cutter->num_points;
    i32 ncaps = max(m - 1, 1);
    CutCap* caps = (CutCap*)malloc(sizeof(CutCap) * (size_t)ncaps);
    for ( i32 k = 0; k < ncaps; ++k ) {
        i32 k2 = min(k + 1, m - 1);
        CutCap* c = &caps[k];
        c->ax = (double)cutter->points[k].x;  c->ay = (double)cutter->points[k].y;
        c->bx = (double)cutter->points[k2].x; c->by = (double)cutter->points[k2].y;
        c->is_rect = false;
        c->R = max(sel_radius_at(cutter, k, false), sel_radius_at(cutter, k2, false));
        double dx = c->bx - c->ax, dy = c->by - c->ay;
        c->L = sqrt(dx * dx + dy * dy);
        c->ux = c->L > 0 ? dx / c->L : 1.0;
        c->uy = c->L > 0 ? dy / c->L : 0.0;
        c->minx = min(c->ax, c->bx); c->maxx = max(c->ax, c->bx);
        c->miny = min(c->ay, c->by); c->maxy = max(c->ay, c->by);
        if ( cutter->brush.shape == BrushShape_RECTANGLE ) {
            c->R = max(sel_radius_at(cutter, k, true), sel_radius_at(cutter, k2, true));
            sel_cap_build_rect_hull(c, cutter, k, k2);
        }
    }
    Rect cb = bounding_box_for_stroke(cutter);
    if ( cutter->brush.shape == BrushShape_RECTANGLE ) { cb = rect_enlarge(cb, (i64)ceil((double)cutter->brush.radius * 0.5)); }

    SelOpItem* old_items = NULL; i32 n_old = 0, cap_old = 0;
    SelOpItem* new_items = NULL; i32 n_new = 0, cap_new = 0;
    double* iv = NULL; i32 iv_cap = 0;
    CutPoints cur = {};
    CutPiece* pieces = NULL; i32 n_pieces = 0, cap_pieces = 0;

    i64 count = l->strokes.count;
    i64 new_index = 0;
    for ( i64 si = 0; si < count; ++si ) {
        Stroke* st = get(&l->strokes, si);
        b32 touched = false;
        n_pieces = 0;
        cur.n = 0;

        Rect sb = st->bounding_rect;
        if ( st->brush.shape == BrushShape_RECTANGLE ) { sb = rect_enlarge(sb, (i64)ceil((double)st->brush.radius * 0.5)); }
        b32 overlaps = !(sb.right < cb.left || sb.left > cb.right || sb.bottom < cb.top || sb.top > cb.bottom);
        if ( si < limit && overlaps && (cut_erasers || !(st->flags & StrokeFlag_ERASER))
             && !(st->flags & StrokeFlag_FILL) && st->num_points > 0 ) {
            auto break_piece = [&]() {
                if ( cur.n == 0 ) { return; }
                if ( n_pieces == cap_pieces ) {
                    cap_pieces = cap_pieces ? cap_pieces * 2 : 8;
                    pieces = (CutPiece*)realloc(pieces, sizeof(CutPiece) * (size_t)cap_pieces);
                }
                CutPiece pc;
                pc.n = cur.n;
                pc.p = (v2l*)malloc(sizeof(v2l) * (size_t)cur.n);
                pc.q = (f32*)malloc(sizeof(f32) * (size_t)cur.n);
                pc.angle = NULL;
                memcpy(pc.p, cur.p, sizeof(v2l) * (size_t)cur.n);
                memcpy(pc.q, cur.q, sizeof(f32) * (size_t)cur.n);
                if ( st->angles ) {
                    pc.angle = (f32*)malloc(sizeof(f32) * (size_t)cur.n);
                    if ( !pc.angle ) { milton_die_gracefully("Cannot allocate cut angles."); }
                    memcpy(pc.angle, cur.angle, sizeof(f32) * (size_t)cur.n);
                }
                pieces[n_pieces++] = pc;
                cur.n = 0;
            };

            i32 ns = st->num_points;
            if ( ns == 1 ) {
                double Ax = (double)st->points[0].x, Ay = (double)st->points[0].y;
                double rs = sel_radius_at(st, 0, true);
                for ( i32 k = 0; k < ncaps; ++k ) {
                    double lo, hi;
                    if ( sel_cap_interval(&caps[k], rs, Ax, Ay, 0.0, 0.0, &lo, &hi) ) { touched = true; break; }
                }
            } else {
                for ( i32 i = 0; i < ns - 1; ++i ) {
                    double Ax = (double)st->points[i].x, Ay = (double)st->points[i].y;
                    double Bx = (double)st->points[i + 1].x, By = (double)st->points[i + 1].y;
                    double Dx = Bx - Ax, Dy = By - Ay;
                    double Rs = max(sel_radius_at(st, i, true), sel_radius_at(st, i + 1, true));
                    double sminx = min(Ax, Bx) - Rs, smaxx = max(Ax, Bx) + Rs;
                    double sminy = min(Ay, By) - Rs, smaxy = max(Ay, By) + Rs;
                    f32 qa = st->pressures[i], qb = st->pressures[i + 1];

                    i32 niv = 0;
                    for ( i32 k = 0; k < ncaps; ++k ) {
                        const CutCap* c = &caps[k];
                        if ( sminx > c->maxx + c->R || smaxx < c->minx - c->R
                             || sminy > c->maxy + c->R || smaxy < c->miny - c->R ) { continue; }
                        double lo, hi;
                        if ( sel_cap_interval(c, Rs, Ax, Ay, Dx, Dy, &lo, &hi) ) {
                            if ( (niv + 1) * 2 > iv_cap ) {
                                iv_cap = iv_cap ? iv_cap * 2 : 64;
                                iv = (double*)realloc(iv, sizeof(double) * (size_t)iv_cap);
                            }
                            iv[niv * 2] = lo;
                            iv[niv * 2 + 1] = hi;
                            ++niv;
                        }
                    }

                    auto point_at = [&](double t, v2l* p, f32* q) {
                        p->x = (i64)llround(Ax + Dx * t);
                        p->y = (i64)llround(Ay + Dy * t);
                        *q = qa + (qb - qa) * (f32)t;
                    };

                    if ( niv == 0 ) {
                        // Untouched segment: carry on the current piece.
                        if ( cur.n == 0 ) { cut_points_push(&cur, st->points[i], qa, sel_angle_at(st, i, 0)); }
                        cut_points_push(&cur, st->points[i + 1], qb, sel_angle_at(st, i, 1));
                        continue;
                    }
                    touched = true;

                    // Sort the removal intervals by start and walk the gaps between them.
                    for ( i32 a = 1; a < niv; ++a ) {
                        double lo = iv[a * 2], hi = iv[a * 2 + 1];
                        i32 b = a - 1;
                        while ( b >= 0 && iv[b * 2] > lo ) {
                            iv[(b + 1) * 2] = iv[b * 2];
                            iv[(b + 1) * 2 + 1] = iv[b * 2 + 1];
                            --b;
                        }
                        iv[(b + 1) * 2] = lo;
                        iv[(b + 1) * 2 + 1] = hi;
                    }
                    double kept_from = 0.0;
                    b32 first = true;
                    for ( i32 a = 0; a <= niv; ++a ) {
                        double rm_lo = a < niv ? iv[a * 2] : 2.0;
                        double rm_hi = a < niv ? iv[a * 2 + 1] : 2.0;
                        if ( a < niv && rm_lo <= kept_from ) {
                            kept_from = max(kept_from, rm_hi);
                            if ( first ) { break_piece(); }
                            first = false;
                            continue;
                        }
                        double k0 = kept_from;
                        double k1 = a < niv ? rm_lo : 1.0;
                        if ( k1 - k0 > 1e-9 ) {
                            v2l p; f32 q;
                            if ( k0 <= 0.0 ) {
                                if ( cur.n == 0 ) { cut_points_push(&cur, st->points[i], qa, sel_angle_at(st, i, 0)); }
                            } else {
                                break_piece();
                                point_at(k0, &p, &q);
                                cut_points_push(&cur, p, q, sel_angle_at(st, i, (f32)k0));
                            }
                            if ( k1 >= 1.0 ) {
                                cut_points_push(&cur, st->points[i + 1], qb, sel_angle_at(st, i, 1));
                            } else {
                                point_at(k1, &p, &q);
                                cut_points_push(&cur, p, q, sel_angle_at(st, i, (f32)k1));
                                break_piece();
                            }
                        } else if ( first && k0 <= 0.0 ) {
                            break_piece();
                        }
                        first = false;
                        if ( a < niv ) { kept_from = max(kept_from, rm_hi); }
                    }
                    if ( kept_from >= 1.0 ) { break_piece(); }
                }
                break_piece();
            }
        }

        if ( !touched ) {
            for ( i32 pi = 0; pi < n_pieces; ++pi ) {
                free(pieces[pi].p);
                free(pieces[pi].q);
                free(pieces[pi].angle);
            }
            ++new_index;
            continue;
        }

        if ( n_old == cap_old ) {
            cap_old = cap_old ? cap_old * 2 : 16;
            old_items = (SelOpItem*)realloc(old_items, sizeof(SelOpItem) * (size_t)cap_old);
        }
        old_items[n_old] = {};
        old_items[n_old].index = (i32)si;
        ++n_old;

        for ( i32 pi = 0; pi < n_pieces; ++pi ) {
            Stroke ns_ = *st;
            ns_.num_points = pieces[pi].n;
            ns_.points = arena_alloc_array(&milton->canvas->arena, pieces[pi].n, v2l);
            ns_.pressures = arena_alloc_array(&milton->canvas->arena, pieces[pi].n, f32);
            memcpy(ns_.points, pieces[pi].p, sizeof(v2l) * (size_t)pieces[pi].n);
            memcpy(ns_.pressures, pieces[pi].q, sizeof(f32) * (size_t)pieces[pi].n);
            if ( st->angles ) {
                ns_.angles = arena_alloc_array(&milton->canvas->arena, pieces[pi].n, f32);
                memcpy(ns_.angles, pieces[pi].angle, sizeof(f32) * (size_t)pieces[pi].n);
            }
            ns_.render_handle = 0;
            ns_.id = milton->canvas->stroke_id_count++;
            ns_.bounding_rect = bounding_box_for_stroke(&ns_);
            free(pieces[pi].p);
            free(pieces[pi].q);
            free(pieces[pi].angle);

            if ( n_new == cap_new ) {
                cap_new = cap_new ? cap_new * 2 : 16;
                new_items = (SelOpItem*)realloc(new_items, sizeof(SelOpItem) * (size_t)cap_new);
            }
            new_items[n_new] = {};
            new_items[n_new].index = (i32)new_index;
            new_items[n_new].stroke = ns_;
            ++n_new;
            ++new_index;
        }
    }

    free(caps);
    free(iv);
    free(cur.p);
    free(cur.q);
    free(cur.angle);
    free(pieces);

    if ( n_old == 0 ) {
        free(old_items);
        free(new_items);
        return;
    }

    SelOp op = {};
    op.kind = SelOp_CUT;
    op.layer_id = l->id;
    op.n = n_old;
    op.items = old_items;
    op.n2 = n_new;
    op.items2 = new_items;
    list_remove(milton, l, op.items, op.n);
    list_insert(l, op.items2, op.n2);
    if ( push_undo ) {
        sel_push_op(milton, op);
    } else {
        sel_op_free(&op);
    }
    milton->render_settings.do_full_redraw = true;
}

void
selection_cut(Milton* milton, Stroke* cutter)
{
    Layer* l = milton->canvas->working_layer;
    if ( !l || !(l->flags & LayerFlags_VISIBLE) ) { return; }
    sel_cut_impl(milton, l, cutter, INT64_MAX, true, true);
}

// ---- Undo / redo

static void
sel_op_apply_transform(Milton* milton, SelOp* op, b32 use_new)
{
    Layer* l = layer::get_by_id(milton->canvas->root_layer, op->layer_id);
    if ( !l ) { return; }
    for ( i32 i = 0; i < op->n; ++i ) {
        SelOpItem* oi = &op->items[i];
        if ( oi->index >= l->strokes.count ) { continue; }
        Stroke* st = get(&l->strokes, oi->index);
        v2l* pts = use_new ? oi->new_pts : oi->old_pts;
        memcpy(st->points, pts, sizeof(v2l) * (size_t)oi->num_points);
        if ( st->angles ) {
            f32* angles = use_new ? oi->new_angles : oi->old_angles;
            memcpy(st->angles, angles, sizeof(f32) * (size_t)oi->num_points);
        }
        st->brush.radius = use_new ? oi->new_radius : oi->old_radius;
        st->brush.shape_axis_x = use_new ? oi->new_ax : oi->old_ax;
        st->brush.shape_axis_y = use_new ? oi->new_ay : oi->old_ay;
        st->mask = use_new ? oi->new_mask : oi->old_mask;
        st->bounding_rect = bounding_box_for_stroke(st);
        gpu_free_strokes(st, 1, milton->renderer);
    }
    list_refresh_bounds(l);
    Selection* s = milton->selection;
    if ( !s->active ) { s->region = s->region_orig = use_new ? op->new_region : op->old_region; }
}

b32
selection_undo_op(Milton* milton)
{
    Selection* s = milton->selection;
    if ( s->undo.count == 0 ) { return false; }
    SelOp op = pop(&s->undo);
    Layer* l = layer::get_by_id(milton->canvas->root_layer, op.layer_id);
    if ( op.kind == SelOp_REGION ) {
        s->region = s->region_orig = op.old_region;
    } else if ( l ) {
        if ( op.kind == SelOp_DELETE ) {
            list_insert(l, op.items, op.n);
        } else if ( op.kind == SelOp_CUT ) {
            list_remove(milton, l, op.items2, op.n2);
            list_insert(l, op.items, op.n);
        } else {
            sel_op_apply_transform(milton, &op, false);
        }
    }
    push(&s->redo, op);
    milton->render_settings.do_full_redraw = true;
    return true;
}

b32
selection_redo_op(Milton* milton)
{
    Selection* s = milton->selection;
    if ( s->redo.count == 0 ) { return false; }
    SelOp op = pop(&s->redo);
    Layer* l = layer::get_by_id(milton->canvas->root_layer, op.layer_id);
    if ( op.kind == SelOp_REGION ) {
        s->region = s->region_orig = op.new_region;
    } else if ( l ) {
        if ( op.kind == SelOp_DELETE ) {
            list_remove(milton, l, op.items, op.n);
        } else if ( op.kind == SelOp_CUT ) {
            list_remove(milton, l, op.items, op.n);
            list_insert(l, op.items2, op.n2);
        } else {
            sel_op_apply_transform(milton, &op, true);
        }
    }
    push(&s->undo, op);
    milton->render_settings.do_full_redraw = true;
    return true;
}

static void
sel_clear_auto(DArray<AutoOp>* stack)
{
    while ( stack->count > 0 ) {
        AutoOp a = pop(stack);
        sel_op_free(&a.op);
    }
}

void
selection_clear_redo(Milton* milton)
{
    if ( milton->selection ) {
        sel_clear_stack(&milton->selection->redo);
        sel_clear_auto(&milton->selection->auto_redo);
    }
}

void
selection_reset(Milton* milton)
{
    Selection* s = milton->selection;
    if ( !s ) { return; }
    sel_free_items(milton);
    s->region = s->region_orig = NULL;
    release(&s->temps);
    sel_clear_stack(&s->undo);
    sel_clear_stack(&s->redo);
    sel_clear_auto(&s->auto_undo);
    sel_clear_auto(&s->auto_redo);
    s->state = SelState_IDLE;
    s->armed = false;
    s->resume_lasso = false;
    free(s->bridges);
    s->bridges = NULL;
    s->bridges_serial = 0;
    s->input_rejected = false;
    s->overlay_precision_limited = false;
    s->pending = SelCmd_NONE;
    reset(&s->lasso);
}

void
selection_finish(Milton* milton)
{
    Selection* s = milton->selection;
    if ( s->active ) {
        sel_deselect(milton);
    }
    s->state = SelState_IDLE;
    s->armed = false;
    s->resume_lasso = false;
}

void
selection_prepare_history(Milton* milton)
{
    Selection* s = milton->selection;
    if ( s->active ) { sel_deselect(milton); }
    // An unfinished lasso is dropped, but the lasso tool stays active.
    reset(&s->lasso);
    s->state = SelState_IDLE;
}

// ---- Lasso picking

struct SelEdgeKey { v2l p, q; };

static int
sel_compare_v2l(v2l a, v2l b)
{
    if ( a.x != b.x ) { return a.x < b.x ? -1 : 1; }
    if ( a.y != b.y ) { return a.y < b.y ? -1 : 1; }
    return 0;
}

static int
sel_compare_v2l_qsort(const void* l, const void* r)
{
    return sel_compare_v2l(*(const v2l*)l, *(const v2l*)r);
}

static int
sel_compare_edge_keys(const void* l, const void* r)
{
    const SelEdgeKey* a = (const SelEdgeKey*)l;
    const SelEdgeKey* b = (const SelEdgeKey*)r;
    int c = sel_compare_v2l(a->p, b->p);
    return c ? c : sel_compare_v2l(a->q, b->q);
}

// Combined areas join their separate outlines with bridge edges that are traversed once in each direction.
// They cancel out of the even-odd fill, so outline drawing and edge tests skip them. NULL when there are none.
static u8*
sel_polygon_bridges(const v2l* points, i64 n)
{
    if ( n < 3 ) { return NULL; }
    SelEdgeKey* keys = (SelEdgeKey*)malloc(sizeof(SelEdgeKey) * (size_t)n);
    if ( !keys ) { milton_die_gracefully("Cannot allocate selection outline."); }
    for ( i64 i = 0; i < n; ++i ) { keys[i] = SelEdgeKey{ points[i], points[(i + 1) % n] }; }
    qsort(keys, (size_t)n, sizeof(SelEdgeKey), sel_compare_edge_keys);
    u8* flags = NULL;
    for ( i64 i = 0; i < n; ++i ) {
        SelEdgeKey reverse = { points[(i + 1) % n], points[i] };
        if ( reverse.p == reverse.q ) { continue; }
        if ( bsearch(&reverse, keys, (size_t)n, sizeof(SelEdgeKey), sel_compare_edge_keys) ) {
            if ( !flags ) {
                flags = (u8*)calloc((size_t)n, 1);
                if ( !flags ) { milton_die_gracefully("Cannot allocate selection outline."); }
            }
            flags[i] = 1;
        }
    }
    free(keys);
    return flags;
}

static const u8*
sel_region_bridges(Selection* s, StrokeMask* mask)
{
    if ( !mask ) { return NULL; }
    if ( s->bridges_serial != mask->serial ) {
        free(s->bridges);
        s->bridges = sel_polygon_bridges(mask->points, mask->count);
        s->bridges_serial = mask->serial;
    }
    return s->bridges;
}

struct LassoGeometry
{
    v2l origin;
    Rect bounds;
    double minx, miny, maxx, maxy;
    const u8* bridges;  // Edges to ignore in boundary tests, or NULL.
};

static LassoGeometry
sel_lasso_geometry(DArray<v2l>* poly)
{
    LassoGeometry g = {};
    g.origin = poly->data[0];
    g.bounds.left = g.bounds.right = g.origin.x;
    g.bounds.top = g.bounds.bottom = g.origin.y;
    for ( i64 i = 1; i < poly->count; ++i ) {
        v2l p = poly->data[i];
        g.bounds.left = min(g.bounds.left, p.x);
        g.bounds.right = max(g.bounds.right, p.x);
        g.bounds.top = min(g.bounds.top, p.y);
        g.bounds.bottom = max(g.bounds.bottom, p.y);
    }
    g.minx = canvas_coordinate_difference(g.bounds.left, g.origin.x);
    g.miny = canvas_coordinate_difference(g.bounds.top, g.origin.y);
    g.maxx = canvas_coordinate_difference(g.bounds.right, g.origin.x);
    g.maxy = canvas_coordinate_difference(g.bounds.bottom, g.origin.y);
    return g;
}

static b32
sel_lasso_near_bounds(Rect bounds, Rect lasso)
{
    return !(bounds.right < lasso.left || bounds.left > lasso.right
             || bounds.bottom < lasso.top || bounds.top > lasso.bottom);
}

static b32
sel_lasso_local_point_safe(v2l point, v2l origin)
{
    // Keep interpolation well below double's unit-resolution limit.
    const double limit = (double)((i64)1 << 40);
    return fabs(canvas_coordinate_difference(point.x, origin.x)) <= limit
           && fabs(canvas_coordinate_difference(point.y, origin.y)) <= limit;
}

static b32
sel_lasso_precision_safe(Layer* layer, DArray<v2l>* poly, const LassoGeometry& g)
{
    for ( i64 i = 0; i < poly->count; ++i ) {
        if ( !sel_lasso_local_point_safe(poly->data[i], g.origin) ) { return false; }
    }
    for ( i64 i = 0; i < layer->strokes.count; ++i ) {
        Stroke* st = get(&layer->strokes, i);
        if ( st->num_points <= 0 || !sel_lasso_near_bounds(st->bounding_rect, g.bounds) ) { continue; }
        if ( st->num_points == 1 ) {
            v2l p = st->points[0];
            if ( p.x >= g.bounds.left && p.x <= g.bounds.right
                 && p.y >= g.bounds.top && p.y <= g.bounds.bottom
                 && !sel_lasso_local_point_safe(p, g.origin) ) { return false; }
            continue;
        }
        for ( i32 p = 0; p + 1 < st->num_points; ++p ) {
            v2l a = st->points[p], b = st->points[p + 1];
            if ( max(a.x, b.x) < g.bounds.left || min(a.x, b.x) > g.bounds.right
                 || max(a.y, b.y) < g.bounds.top || min(a.y, b.y) > g.bounds.bottom ) { continue; }
            if ( !sel_lasso_local_point_safe(a, g.origin) || !sel_lasso_local_point_safe(b, g.origin) ) {
                return false;
            }
        }
    }
    return true;
}

static b32
point_in_poly(DArray<v2l>* poly, v2l origin, double x, double y)
{
    b32 inside = false;
    i64 n = poly->count;
    for ( i64 i = 0, j = n - 1; i < n; j = i++ ) {
        double xi = canvas_coordinate_difference(poly->data[i].x, origin.x);
        double yi = canvas_coordinate_difference(poly->data[i].y, origin.y);
        double xj = canvas_coordinate_difference(poly->data[j].x, origin.x);
        double yj = canvas_coordinate_difference(poly->data[j].y, origin.y);
        if ( ((yi > y) != (yj > y)) && (x < (xj - xi) * (y - yi) / (yj - yi) + xi) ) {
            inside = !inside;
        }
    }
    return inside;
}

static b32
sel_lasso_round_coordinate(i64 origin, double offset, i64* result)
{
    if ( !sel_add_local_coordinate(origin, offset, result) ) { return false; }
    if ( offset - floor(offset) == 0.5 && *result <= 0 ) {
        if ( *result == INT64_MIN ) { return false; }
        --*result;
    }
    return true;
}

static b32
segments_cross(double ax, double ay, double bx, double by,
               double cx, double cy, double dx, double dy)
{
    double d1 = (bx-ax)*(cy-ay) - (by-ay)*(cx-ax);
    double d2 = (bx-ax)*(dy-ay) - (by-ay)*(dx-ax);
    double d3 = (dx-cx)*(ay-cy) - (dy-cy)*(ax-cx);
    double d4 = (dx-cx)*(by-cy) - (dy-cy)*(bx-cx);
    return ((d1 > 0) != (d2 > 0)) && ((d3 > 0) != (d4 > 0));
}

// +1 when the stroke's pixels are already clipped inside region, -1 when clipped outside it, 0 when unknown.
static i32
sel_mask_side(StrokeMask* mask, StrokeMask* region)
{
    if ( !region ) { return 0; }
    for ( ; mask; mask = mask->parent ) {
        if ( mask->shape == region->shape ) { return mask->inverted ? -1 : 1; }
    }
    return 0;
}

// +1 when the stroke's whole footprint (brush reach plus margin) is inside the polygon, -1 when it is
// entirely outside, 0 when it touches the edge.
static i32
sel_lasso_footprint_side(Stroke* st, DArray<v2l>* poly, const LassoGeometry& g, double margin)
{
    double reach = margin;
    for ( i32 i = 0; i < st->num_points; ++i ) { reach = max(reach, sel_radius_at(st, i, true) + margin); }
    double px = canvas_coordinate_difference(st->points[0].x, g.origin.x);
    double py = canvas_coordinate_difference(st->points[0].y, g.origin.y);
    b32 inside = point_in_poly(poly, g.origin, px, py);
    i32 nseg = st->num_points > 1 ? st->num_points - 1 : 1;
    for ( i32 i = 0; i < nseg; ++i ) {
        v2l pa = st->points[i], pb = st->points[st->num_points > 1 ? i + 1 : i];
        double ax = canvas_coordinate_difference(pa.x, g.origin.x), ay = canvas_coordinate_difference(pa.y, g.origin.y);
        double bx = canvas_coordinate_difference(pb.x, g.origin.x), by = canvas_coordinate_difference(pb.y, g.origin.y);
        double lox = min(ax, bx) - reach, hix = max(ax, bx) + reach;
        double loy = min(ay, by) - reach, hiy = max(ay, by) + reach;
        if ( hix < g.minx || lox > g.maxx || hiy < g.miny || loy > g.maxy ) { continue; }
        for ( i64 e = 0; e < poly->count; ++e ) {
            if ( g.bridges && g.bridges[e] ) { continue; }
            v2l c = poly->data[e], d = poly->data[(e + 1) % poly->count];
            double cx = canvas_coordinate_difference(c.x, g.origin.x), cy = canvas_coordinate_difference(c.y, g.origin.y);
            double dx = canvas_coordinate_difference(d.x, g.origin.x), dy = canvas_coordinate_difference(d.y, g.origin.y);
            if ( max(cx, dx) < lox || min(cx, dx) > hix || max(cy, dy) < loy || min(cy, dy) > hiy ) { continue; }
            if ( segments_cross(ax, ay, bx, by, cx, cy, dx, dy)
                 || sel_dist_to_seg(ax, ay, cx, cy, dx, dy) < reach
                 || sel_dist_to_seg(bx, by, cx, cy, dx, dy) < reach
                 || sel_dist_to_seg(cx, cy, ax, ay, bx, by) < reach
                 || sel_dist_to_seg(dx, dy, ax, ay, bx, by) < reach ) {
                return 0;
            }
        }
    }
    // No part of the centerline comes within reach of the edge, so the whole stroke is on one side.
    return inside ? 1 : -1;
}

// Splits every stroke of the layer at the lasso boundary and returns the new indices of the pieces inside.
// With a selection region, a stroke whose footprint crosses the edge becomes two copies clipped exactly to
// the inside and the outside of the region. Without one, or when a clip chain is too deep, the centerline is
// split instead. The split is recorded as one undoable CUT op. Caller frees the result.
static i32*
sel_lasso_split(Milton* milton, Layer* l, i32* out_n, const LassoGeometry& g)
{
    Selection* s = milton->selection;
    DArray<v2l>* poly = &s->lasso;
    i64 count = l->strokes.count;
    i32* picked = (i32*)malloc(sizeof(i32) * (size_t)(count > 0 ? count : 1));
    i32 npicked = 0, cap_picked = (i32)(count > 0 ? count : 1);
    // Antialiasing reaches about a pixel beyond the brush radius.
    double margin = 2.0 * (double)max(milton->view ? milton->view->scale : (i64)1, (i64)1);
    struct ChainKey { StrokeMask* parent; b32 inverted; StrokeMask* mask; };
    DArray<ChainKey> chains = {};
    auto chained = [&](StrokeMask* parent, b32 inverted) -> StrokeMask* {
        if ( !parent && !inverted ) { return s->region; }
        for ( i64 c = 0; c < chains.count; ++c ) {
            if ( chains.data[c].parent == parent && chains.data[c].inverted == inverted ) { return chains.data[c].mask; }
        }
        StrokeMask* mask = stroke_mask_chain(s->region, inverted, parent);
        if ( mask ) {
            push(&milton->canvas->masks, mask);
            push(&chains, ChainKey{ parent, inverted, mask });
        }
        return mask;
    };
    auto copy_stroke = [&](Stroke* st, StrokeMask* mask) -> Stroke {
        Stroke copy = *st;
        copy.points = arena_alloc_array(&milton->canvas->arena, st->num_points, v2l);
        copy.pressures = arena_alloc_array(&milton->canvas->arena, st->num_points, f32);
        memcpy(copy.points, st->points, sizeof(v2l) * (size_t)st->num_points);
        memcpy(copy.pressures, st->pressures, sizeof(f32) * (size_t)st->num_points);
        if ( st->angles ) {
            copy.angles = arena_alloc_array(&milton->canvas->arena, st->num_points, f32);
            memcpy(copy.angles, st->angles, sizeof(f32) * (size_t)st->num_points);
        }
        copy.mask = mask;
        copy.render_handle = 0;
        copy.id = milton->canvas->stroke_id_count++;
        return copy;
    };

    SelOpItem* old_items = NULL; i32 n_old = 0, cap_old = 0;
    SelOpItem* new_items = NULL; i32 n_new = 0, cap_new = 0;
    CutPoints cur = {};
    CutPiece* pieces = NULL; b32* piece_in = NULL; i32 n_pieces = 0, cap_pieces = 0;
    double* ts = NULL; i32 ts_cap = 0;
    i64 new_index = 0;
    i32 original_stroke_id_count = milton->canvas->stroke_id_count;
    b32 invalid = false;

    for ( i64 si = 0; si < count; ++si ) {
        Stroke* st = get(&l->strokes, si);
        n_pieces = 0;
        cur.n = 0;
        // Pad by the antialiasing margin and a rectangle tip's corners, which the bounding box omits.
        if ( st->num_points <= 0 ) { ++new_index; continue; }
        const Brush& bb = st->brush;
        double tip = bb.shape == BrushShape_RECTANGLE ? sqrt(1.0 + (double)bb.shape_aspect * (double)bb.shape_aspect) : 1.0;
        i64 pad = (i64)ceil(margin + (double)bb.radius * (tip - 1.0)) + 1;
        b32 in_bounds = sel_lasso_near_bounds(rect_enlarge(st->bounding_rect, pad), g.bounds);
        if ( !in_bounds ) { ++new_index; continue; }
        i32 side = sel_mask_side(st->mask, s->region);
        if ( side == 0 ) { side = sel_lasso_footprint_side(st, poly, g, margin); }
        if ( side != 0 ) {
            if ( side > 0 ) {
                if ( npicked == cap_picked ) { cap_picked *= 2; picked = (i32*)realloc(picked, sizeof(i32) * (size_t)cap_picked); }
                picked[npicked++] = (i32)new_index;
            }
            ++new_index;
            continue;
        }
        StrokeMask* inside_mask = s->region ? chained(st->mask, false) : NULL;
        StrokeMask* outside_mask = s->region ? chained(st->mask, true) : NULL;
        if ( inside_mask && outside_mask ) {
            if ( n_old == cap_old ) {
                cap_old = cap_old ? cap_old * 2 : 16;
                old_items = (SelOpItem*)realloc(old_items, sizeof(SelOpItem) * (size_t)cap_old);
            }
            old_items[n_old] = {};
            old_items[n_old].index = (i32)si;
            ++n_old;
            for ( i32 half = 0; half < 2; ++half ) {
                if ( n_new == cap_new ) {
                    cap_new = cap_new ? cap_new * 2 : 16;
                    new_items = (SelOpItem*)realloc(new_items, sizeof(SelOpItem) * (size_t)cap_new);
                }
                new_items[n_new] = {};
                new_items[n_new].index = (i32)new_index;
                new_items[n_new].stroke = copy_stroke(st, half ? inside_mask : outside_mask);
                ++n_new;
                if ( half ) {
                    if ( npicked == cap_picked ) { cap_picked *= 2; picked = (i32*)realloc(picked, sizeof(i32) * (size_t)cap_picked); }
                    picked[npicked++] = (i32)new_index;
                }
                ++new_index;
            }
            continue;
        }

        b32 cur_in = false;
        b32 touched = false;
        b32 any_in = false;
        auto break_piece = [&]() {
            if ( cur.n == 0 ) { return; }
            if ( cur.n >= 2 || st->num_points == 1 ) {
                if ( n_pieces == cap_pieces ) {
                    cap_pieces = cap_pieces ? cap_pieces * 2 : 8;
                    pieces = (CutPiece*)realloc(pieces, sizeof(CutPiece) * (size_t)cap_pieces);
                    piece_in = (b32*)realloc(piece_in, sizeof(b32) * (size_t)cap_pieces);
                }
                CutPiece pc;
                pc.n = cur.n;
                pc.p = (v2l*)malloc(sizeof(v2l) * (size_t)cur.n);
                pc.q = (f32*)malloc(sizeof(f32) * (size_t)cur.n);
                pc.angle = NULL;
                memcpy(pc.p, cur.p, sizeof(v2l) * (size_t)cur.n);
                memcpy(pc.q, cur.q, sizeof(f32) * (size_t)cur.n);
                if ( st->angles ) {
                    pc.angle = (f32*)malloc(sizeof(f32) * (size_t)cur.n);
                    if ( !pc.angle ) { milton_die_gracefully("Cannot allocate lasso angles."); }
                    memcpy(pc.angle, cur.angle, sizeof(f32) * (size_t)cur.n);
                }
                piece_in[n_pieces] = cur_in;
                pieces[n_pieces++] = pc;
            }
            cur.n = 0;
        };

        if ( st->num_points == 1 ) {
            b32 in = point_in_poly(poly, g.origin,
                                   canvas_coordinate_difference(st->points[0].x, g.origin.x),
                                   canvas_coordinate_difference(st->points[0].y, g.origin.y));
            if ( in ) {
                if ( npicked == cap_picked ) { cap_picked *= 2; picked = (i32*)realloc(picked, sizeof(i32) * (size_t)cap_picked); }
                picked[npicked++] = (i32)new_index;
            }
            ++new_index;
            continue;
        }

        for ( i32 i = 0; i + 1 < st->num_points; ++i ) {
            double Ax = canvas_coordinate_difference(st->points[i].x, g.origin.x);
            double Ay = canvas_coordinate_difference(st->points[i].y, g.origin.y);
            double Bx = canvas_coordinate_difference(st->points[i + 1].x, g.origin.x);
            double By = canvas_coordinate_difference(st->points[i + 1].y, g.origin.y);
            double Dx = Bx - Ax, Dy = By - Ay;
            double segment_extent = max(fabs(Dx), fabs(Dy));
            // A fixed parameter tolerance would discard small pieces of long segments.
            double t_epsilon = segment_extent > 0 ? min(1e-9, 0.25 / segment_extent) : 1e-9;
            f32 qa = st->pressures[i], qb = st->pressures[i + 1];

            i32 nts = 0;
            b32 seg_near = !(max(Ax, Bx) < g.minx || min(Ax, Bx) > g.maxx || max(Ay, By) < g.miny || min(Ay, By) > g.maxy);
            if ( (nts + 2) > ts_cap ) { ts_cap = ts_cap ? ts_cap * 2 : 64; ts = (double*)realloc(ts, sizeof(double) * (size_t)ts_cap); }
            ts[nts++] = 0.0;
            if ( seg_near ) {
                for ( i64 e = 0; e < poly->count; ++e ) {
                    if ( g.bridges && g.bridges[e] ) { continue; }
                    v2l c = poly->data[e];
                    v2l dd = poly->data[(e + 1) % poly->count];
                    double Cx = canvas_coordinate_difference(c.x, g.origin.x);
                    double Cy = canvas_coordinate_difference(c.y, g.origin.y);
                    double Sx = canvas_coordinate_difference(dd.x, c.x);
                    double Sy = canvas_coordinate_difference(dd.y, c.y);
                    double denom = Dx * Sy - Dy * Sx;
                    if ( fabs(denom) < 1e-12 ) { continue; }
                    double t = ((Cx - Ax) * Sy - (Cy - Ay) * Sx) / denom;
                    double u = ((Cx - Ax) * Dy - (Cy - Ay) * Dx) / denom;
                    if ( t > t_epsilon && t < 1.0 - t_epsilon && u >= 0.0 && u <= 1.0 ) {
                        if ( (nts + 2) > ts_cap ) { ts_cap *= 2; ts = (double*)realloc(ts, sizeof(double) * (size_t)ts_cap); }
                        ts[nts++] = t;
                    }
                }
            }
            ts[nts++] = 1.0;
            for ( i32 a = 1; a < nts; ++a ) {  // Insertion sort.
                double v = ts[a]; i32 b = a - 1;
                while ( b >= 0 && ts[b] > v ) { ts[b + 1] = ts[b]; --b; }
                ts[b + 1] = v;
            }

            for ( i32 a = 0; a + 1 < nts; ++a ) {
                double t0 = ts[a], t1 = ts[a + 1];
                if ( t1 - t0 < t_epsilon ) { continue; }
                b32 in = false;
                if ( seg_near ) {
                    double tm = (t0 + t1) * 0.5;
                    in = point_in_poly(poly, g.origin, Ax + Dx * tm, Ay + Dy * tm);
                }
                v2l p0 = st->points[i], p1 = st->points[i + 1];
                if ( (t0 > 0.0 && (!sel_lasso_round_coordinate(g.origin.x, Ax + Dx * t0, &p0.x)
                                   || !sel_lasso_round_coordinate(g.origin.y, Ay + Dy * t0, &p0.y)))
                     || (t1 < 1.0 && (!sel_lasso_round_coordinate(g.origin.x, Ax + Dx * t1, &p1.x)
                                      || !sel_lasso_round_coordinate(g.origin.y, Ay + Dy * t1, &p1.y))) ) {
                    invalid = true;
                    break;
                }
                f32 q0 = qa + (qb - qa) * (f32)t0, q1 = qa + (qb - qa) * (f32)t1;
                if ( cur.n > 0 && in != cur_in ) { break_piece(); touched = true; }
                if ( cur.n == 0 ) { cur_in = in; cut_points_push(&cur, p0, q0, sel_angle_at(st, i, (f32)t0)); }
                cut_points_push(&cur, p1, q1, sel_angle_at(st, i, (f32)t1));
                if ( in ) { any_in = true; }
            }
            if ( invalid ) { break; }
        }
        if ( invalid ) {
            for ( i32 pi = 0; pi < n_pieces; ++pi ) { free(pieces[pi].p); free(pieces[pi].q); free(pieces[pi].angle); }
            break;
        }
        break_piece();

        if ( n_pieces <= 1 && !touched ) {
            if ( any_in ) {
                if ( npicked == cap_picked ) { cap_picked *= 2; picked = (i32*)realloc(picked, sizeof(i32) * (size_t)cap_picked); }
                picked[npicked++] = (i32)new_index;
            }
            for ( i32 pi = 0; pi < n_pieces; ++pi ) { free(pieces[pi].p); free(pieces[pi].q); free(pieces[pi].angle); }
            ++new_index;
            continue;
        }

        if ( n_old == cap_old ) {
            cap_old = cap_old ? cap_old * 2 : 16;
            old_items = (SelOpItem*)realloc(old_items, sizeof(SelOpItem) * (size_t)cap_old);
        }
        old_items[n_old] = {};
        old_items[n_old].index = (i32)si;
        ++n_old;

        for ( i32 pi = 0; pi < n_pieces; ++pi ) {
            Stroke ns_ = *st;
            ns_.num_points = pieces[pi].n;
            ns_.points = arena_alloc_array(&milton->canvas->arena, pieces[pi].n, v2l);
            ns_.pressures = arena_alloc_array(&milton->canvas->arena, pieces[pi].n, f32);
            memcpy(ns_.points, pieces[pi].p, sizeof(v2l) * (size_t)pieces[pi].n);
            memcpy(ns_.pressures, pieces[pi].q, sizeof(f32) * (size_t)pieces[pi].n);
            if ( st->angles ) {
                ns_.angles = arena_alloc_array(&milton->canvas->arena, pieces[pi].n, f32);
                memcpy(ns_.angles, pieces[pi].angle, sizeof(f32) * (size_t)pieces[pi].n);
            }
            ns_.render_handle = 0;
            ns_.id = milton->canvas->stroke_id_count++;
            ns_.bounding_rect = bounding_box_for_stroke(&ns_);
            free(pieces[pi].p);
            free(pieces[pi].q);
            free(pieces[pi].angle);

            if ( n_new == cap_new ) {
                cap_new = cap_new ? cap_new * 2 : 16;
                new_items = (SelOpItem*)realloc(new_items, sizeof(SelOpItem) * (size_t)cap_new);
            }
            new_items[n_new] = {};
            new_items[n_new].index = (i32)new_index;
            new_items[n_new].stroke = ns_;
            ++n_new;
            if ( piece_in[pi] ) {
                if ( npicked == cap_picked ) { cap_picked *= 2; picked = (i32*)realloc(picked, sizeof(i32) * (size_t)cap_picked); }
                picked[npicked++] = (i32)new_index;
            }
            ++new_index;
        }
    }

    free(cur.p);
    free(cur.q);
    free(cur.angle);
    free(pieces);
    free(piece_in);
    free(ts);
    release(&chains);

    if ( invalid ) {
        milton->canvas->stroke_id_count = original_stroke_id_count;
        free(old_items);
        free(new_items);
        free(picked);
        *out_n = -1;
        return NULL;
    } else if ( n_old == 0 ) {
        free(old_items);
        free(new_items);
    } else {
        SelOp op = {};
        op.kind = SelOp_CUT;
        op.layer_id = l->id;
        op.n = n_old;
        op.items = old_items;
        op.n2 = n_new;
        op.items2 = new_items;
        list_remove(milton, l, op.items, op.n);
        list_insert(l, op.items2, op.n2);
        sel_push_op(milton, op);
        milton->render_settings.do_full_redraw = true;
    }
    *out_n = npicked;
    return picked;
}

static void
sel_pick_from_lasso(Milton* milton)
{
    Selection* s = milton->selection;
    sel_deselect(milton);

    Layer* l = milton->canvas->working_layer;
    if ( !l || !(l->flags & LayerFlags_VISIBLE) || s->lasso.count < 3 ) { return; }

    LassoGeometry g = sel_lasso_geometry(&s->lasso);
    g.bridges = s->lasso_bridges;
    if ( !sel_lasso_precision_safe(l, &s->lasso, g) ) {
        s->toast_n = -2;
        s->toast_until = SDL_GetTicks() + 3000;
        return;
    }

    i64 cnt = l->strokes.count;
    i32* picked = NULL;
    i32 npicked = 0;
    if ( !milton->settings->lasso_whole ) {
        picked = sel_lasso_split(milton, l, &npicked, g);
        if ( npicked < 0 ) {
            s->toast_n = -2;
            s->toast_until = SDL_GetTicks() + 3000;
            return;
        }
        cnt = 0;
    } else {
        picked = (i32*)calloc((size_t)(cnt > 0 ? cnt : 1), sizeof(i32));
    }
    for ( i64 si = 0; si < cnt; ++si ) {
        Stroke* st = get(&l->strokes, si);
        if ( st->num_points <= 0 ) { continue; }
        if ( !sel_lasso_near_bounds(st->bounding_rect, g.bounds) ) {
            continue;
        }
        i32 side = sel_mask_side(st->mask, s->region);
        if ( side < 0 ) { continue; }
        b32 hit = side > 0;
        // A fill's capsule extends past what it paints, so its area outline is tested instead.
        const b32 fill = (st->flags & StrokeFlag_FILL) != 0;
        for ( i32 p = 0; p < st->num_points && !hit && !fill; ++p ) {
            v2l point = st->points[p];
            if ( point.x < g.bounds.left || point.x > g.bounds.right
                 || point.y < g.bounds.top || point.y > g.bounds.bottom ) { continue; }
            double x = canvas_coordinate_difference(point.x, g.origin.x);
            double y = canvas_coordinate_difference(point.y, g.origin.y);
            hit = point_in_poly(&s->lasso, g.origin, x, y);
        }
        for ( i32 p = 0; p + 1 < st->num_points && !hit && !fill; ++p ) {
            v2l a = st->points[p], b = st->points[p + 1];
            if ( max(a.x, b.x) < g.bounds.left || min(a.x, b.x) > g.bounds.right
                 || max(a.y, b.y) < g.bounds.top || min(a.y, b.y) > g.bounds.bottom ) {
                continue;
            }
            double ax = canvas_coordinate_difference(a.x, g.origin.x);
            double ay = canvas_coordinate_difference(a.y, g.origin.y);
            double bx = canvas_coordinate_difference(b.x, g.origin.x);
            double by = canvas_coordinate_difference(b.y, g.origin.y);
            for ( i64 e = 0; e < s->lasso.count && !hit; ++e ) {
                if ( g.bridges && g.bridges[e] ) { continue; }
                v2l c = s->lasso.data[e];
                v2l d = s->lasso.data[(e + 1) % s->lasso.count];
                hit = segments_cross(ax, ay, bx, by,
                                     canvas_coordinate_difference(c.x, g.origin.x),
                                     canvas_coordinate_difference(c.y, g.origin.y),
                                     canvas_coordinate_difference(d.x, g.origin.x),
                                     canvas_coordinate_difference(d.y, g.origin.y));
            }
        }
        if ( fill && !hit ) {
            StrokeMask* root = sel_mask_root(st->mask);
            for ( i32 p = 0; root && p < root->count && !hit; ++p ) {
                v2l point = root->points[p];
                hit = point_in_poly(&s->lasso, g.origin, canvas_coordinate_difference(point.x, g.origin.x),
                                    canvas_coordinate_difference(point.y, g.origin.y))
                      && sel_mask_contains(st->mask, point);
            }
            for ( i64 e = 0; e < s->lasso.count && !hit; ++e ) {
                hit = sel_mask_contains(st->mask, s->lasso.data[e]);
            }
        }
        if ( hit ) { picked[npicked++] = (i32)si; }
    }

    if ( npicked > 0 ) {
        s->active = true;
        s->layer_id = l->id;
        s->n = npicked;
        s->items = (SelItem*)calloc((size_t)npicked, sizeof(SelItem));
        for ( i32 i = 0; i < npicked; ++i ) {
            s->items[i].index = picked[i];
        }
        sel_snapshot(milton);
    }
    free(picked);
}

// ---- Adding to and removing from the selection area

struct SelBoolVert { double x, y; v2l exact; b32 crossing; };
struct SelBoolSeg { i32 v0, v1; };
struct SelBoolCross { i64 seg; double t; i32 v; };

static int
sel_compare_bool_cross(const void* l, const void* r)
{
    const SelBoolCross* a = (const SelBoolCross*)l;
    const SelBoolCross* b = (const SelBoolCross*)r;
    if ( a->seg != b->seg ) { return a->seg < b->seg ? -1 : 1; }
    if ( a->t != b->t ) { return a->t < b->t ? -1 : 1; }
    return 0;
}

// The outline's undirected edges, with coincident pairs cancelled as they are in the even-odd fill.
static void
sel_bool_edges(const v2l* points, i64 n, DArray<SelEdgeKey>* out)
{
    reset(out);
    for ( i64 i = 0; i < n; ++i ) {
        v2l p = points[i], q = points[(i + 1) % n];
        if ( p == q ) { continue; }
        if ( sel_compare_v2l(q, p) < 0 ) { v2l t = p; p = q; q = t; }
        push(out, SelEdgeKey{ p, q });
    }
    if ( out->count == 0 ) { return; }
    qsort(out->data, (size_t)out->count, sizeof(SelEdgeKey), sel_compare_edge_keys);
    i64 kept = 0;
    for ( i64 i = 0; i < out->count; ) {
        i64 j = i;
        while ( j < out->count && sel_compare_edge_keys(&out->data[i], &out->data[j]) == 0 ) { ++j; }
        if ( (j - i) & 1 ) { out->data[kept++] = out->data[i]; }
        i = j;
    }
    out->count = kept;
}

static double
sel_bool_orient(const SelBoolVert& p, const SelBoolVert& q, const SelBoolVert& r)
{
    return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
}

static b32
sel_bool_inside(const SelBoolVert* verts, const SelBoolSeg* segs, i64 n, double x, double y)
{
    b32 inside = false;
    for ( i64 i = 0; i < n; ++i ) {
        const SelBoolVert& p = verts[segs[i].v0];
        const SelBoolVert& q = verts[segs[i].v1];
        if ( (p.y > y) != (q.y > y) && x < p.x + (y - p.y) * (q.x - p.x) / (q.y - p.y) ) { inside = !inside; }
    }
    return inside;
}

// One attempt at combining edge sets ea (the area) and eb (the lasso, offset by a tiny perturbation so that
// no vertex lies exactly on the other outline). Each lasso and area edge is split where they cross; a piece
// is kept when it separates selected from unselected space. Returns 1 on success, 0 when rounding made the
// arrangement inconsistent (retry with another perturbation) and -1 when the result is unrepresentable.
static i32
sel_bool_try(const SelEdgeKey* ea, i64 na, const SelEdgeKey* eb, i64 nb, v2l o, b32 subtract,
             double ex, double ey, DArray<v2l>* out)
{
    DArray<SelBoolVert> verts = {};
    SelBoolSeg* sa = (SelBoolSeg*)malloc(sizeof(SelBoolSeg) * (size_t)max(na, (i64)1));
    SelBoolSeg* sb = (SelBoolSeg*)malloc(sizeof(SelBoolSeg) * (size_t)max(nb, (i64)1));
    v2l* ends = (v2l*)malloc(sizeof(v2l) * (size_t)(2 * max(na, nb) + 1));
    if ( !sa || !sb || !ends ) { milton_die_gracefully("Cannot allocate selection area."); }
    auto add_vertices = [&](const SelEdgeKey* e, i64 n, double px, double py, SelBoolSeg* segs) {
        for ( i64 i = 0; i < n; ++i ) { ends[2 * i] = e[i].p; ends[2 * i + 1] = e[i].q; }
        qsort(ends, (size_t)(2 * n), sizeof(v2l), sel_compare_v2l_qsort);
        i64 unique = 0;
        for ( i64 i = 0; i < 2 * n; ++i ) {
            if ( unique == 0 || !(ends[unique - 1] == ends[i]) ) { ends[unique++] = ends[i]; }
        }
        i32 base = (i32)verts.count;
        for ( i64 i = 0; i < unique; ++i ) {
            push(&verts, SelBoolVert{ canvas_coordinate_difference(ends[i].x, o.x) + px,
                                      canvas_coordinate_difference(ends[i].y, o.y) + py, ends[i], false });
        }
        for ( i64 i = 0; i < n; ++i ) {
            const v2l* p = (const v2l*)bsearch(&e[i].p, ends, (size_t)unique, sizeof(v2l), sel_compare_v2l_qsort);
            const v2l* q = (const v2l*)bsearch(&e[i].q, ends, (size_t)unique, sizeof(v2l), sel_compare_v2l_qsort);
            segs[i].v0 = base + (i32)(p - ends);
            segs[i].v1 = base + (i32)(q - ends);
        }
    };
    add_vertices(ea, na, 0, 0, sa);
    i64 nva = verts.count;
    add_vertices(eb, nb, ex, ey, sb);
    i64 nv = verts.count;
    free(ends);

    DArray<SelBoolCross> xa = {}, xb = {};
    for ( i64 i = 0; i < na; ++i ) {
        SelBoolVert a0 = verts.data[sa[i].v0], a1 = verts.data[sa[i].v1];
        double alx = min(a0.x, a1.x), ahx = max(a0.x, a1.x), aly = min(a0.y, a1.y), ahy = max(a0.y, a1.y);
        for ( i64 j = 0; j < nb; ++j ) {
            const SelBoolVert& b0 = verts.data[sb[j].v0];
            const SelBoolVert& b1 = verts.data[sb[j].v1];
            if ( max(b0.x, b1.x) < alx || min(b0.x, b1.x) > ahx || max(b0.y, b1.y) < aly || min(b0.y, b1.y) > ahy ) { continue; }
            double d1 = sel_bool_orient(b0, b1, a0), d2 = sel_bool_orient(b0, b1, a1);
            if ( (d1 > 0) == (d2 > 0) ) { continue; }
            double d3 = sel_bool_orient(a0, a1, b0), d4 = sel_bool_orient(a0, a1, b1);
            if ( (d3 > 0) == (d4 > 0) ) { continue; }
            double ta = d1 / (d1 - d2), tb = d3 / (d3 - d4);
            i32 id = (i32)verts.count;
            push(&verts, SelBoolVert{ a0.x + (a1.x - a0.x) * ta, a0.y + (a1.y - a0.y) * ta, {}, true });
            push(&xa, SelBoolCross{ i, ta, id });
            push(&xb, SelBoolCross{ j, tb, id });
        }
    }
    if ( xa.count > 0 ) {
        qsort(xa.data, (size_t)xa.count, sizeof(SelBoolCross), sel_compare_bool_cross);
        qsort(xb.data, (size_t)xb.count, sizeof(SelBoolCross), sel_compare_bool_cross);
    }

    // Whether each original vertex lies inside the other outline.
    u8* in_other = (u8*)calloc((size_t)max(nv, (i64)1), 1);
    if ( !in_other ) { milton_die_gracefully("Cannot allocate selection area."); }
    double box[2][4] = { { DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX }, { DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX } };
    for ( i64 v = 0; v < nv; ++v ) {
        double* b = box[v < nva ? 0 : 1];
        b[0] = min(b[0], verts.data[v].x); b[1] = min(b[1], verts.data[v].y);
        b[2] = max(b[2], verts.data[v].x); b[3] = max(b[3], verts.data[v].y);
    }
    for ( i64 v = 0; v < nv; ++v ) {
        const double* b = box[v < nva ? 1 : 0];
        double x = verts.data[v].x, y = verts.data[v].y;
        if ( x < b[0] || y < b[1] || x > b[2] || y > b[3] ) { continue; }
        in_other[v] = v < nva ? (u8)sel_bool_inside(verts.data, sb, nb, x, y)
                              : (u8)sel_bool_inside(verts.data, sa, na, x, y);
    }

    DArray<SelBoolSeg> kept = {};
    // Walk each edge from its start, flipping inside/outside at every crossing. Disagreeing with the far
    // end's own test means rounding broke the arrangement.
    auto emit = [&](const SelBoolSeg* segs, i64 n, DArray<SelBoolCross>* xs, b32 from_lasso) -> b32 {
        i64 k = 0;
        for ( i64 i = 0; i < n; ++i ) {
            i32 cur = segs[i].v0;
            b32 in = in_other[cur];
            auto keep = [&](i32 v0, i32 v1, b32 inside) {
                b32 boundary = from_lasso && subtract ? inside : !inside;
                if ( boundary ) { push(&kept, SelBoolSeg{ v0, v1 }); }
            };
            for ( ; k < xs->count && xs->data[k].seg == i; ++k ) {
                keep(cur, xs->data[k].v, in);
                cur = xs->data[k].v;
                in = !in;
            }
            if ( in != (b32)in_other[segs[i].v1] ) { return false; }
            keep(cur, segs[i].v1, in);
        }
        return true;
    };
    i32 result = emit(sa, na, &xa, false) && emit(sb, nb, &xb, true) ? 1 : 0;
    free(in_other);
    free(sa);
    free(sb);
    release(&xa);
    release(&xb);

    // Chain the kept edges into closed outlines. Every vertex has even degree when the arrangement is sound.
    i64 nk = kept.count;
    i64 nvt = verts.count;
    i32* offsets = (i32*)calloc((size_t)(nvt + 1), sizeof(i32));
    i32* adjacency = (i32*)malloc(sizeof(i32) * (size_t)max(2 * nk, (i64)1));
    u8* used = (u8*)calloc((size_t)max(nk, (i64)1), 1);
    if ( !offsets || !adjacency || !used ) { milton_die_gracefully("Cannot allocate selection area."); }
    if ( result > 0 ) {
        for ( i64 e = 0; e < nk; ++e ) { ++offsets[kept.data[e].v0 + 1]; ++offsets[kept.data[e].v1 + 1]; }
        for ( i64 v = 0; v < nvt && result > 0; ++v ) {
            if ( offsets[v + 1] & 1 ) { result = 0; }
            offsets[v + 1] += offsets[v];
        }
    }
    DArray<v2l> contours = {};
    DArray<i64> starts = {};
    if ( result > 0 ) {
        i32* fill = (i32*)malloc(sizeof(i32) * (size_t)nvt);
        if ( !fill ) { milton_die_gracefully("Cannot allocate selection area."); }
        memcpy(fill, offsets, sizeof(i32) * (size_t)nvt);
        for ( i64 e = 0; e < nk; ++e ) {
            adjacency[fill[kept.data[e].v0]++] = (i32)e;
            adjacency[fill[kept.data[e].v1]++] = (i32)e;
        }
        memcpy(fill, offsets, sizeof(i32) * (size_t)nvt);  // Reused as each vertex's next unvisited edge.
        auto point_of = [&](i32 v, v2l* p) -> b32 {
            const SelBoolVert& vert = verts.data[v];
            if ( !vert.crossing ) { *p = vert.exact; return true; }
            return sel_add_local_coordinate(o.x, vert.x, &p->x) && sel_add_local_coordinate(o.y, vert.y, &p->y);
        };
        for ( i64 e0 = 0; e0 < nk && result > 0; ++e0 ) {
            if ( used[e0] ) { continue; }
            used[e0] = 1;
            i32 start = kept.data[e0].v0;
            i32 cur = kept.data[e0].v1;
            i64 first = contours.count;
            v2l p;
            if ( !point_of(start, &p) ) { result = -1; break; }
            push(&contours, p);
            while ( cur != start ) {
                if ( !point_of(cur, &p) ) { result = -1; break; }
                if ( !(contours.data[contours.count - 1] == p) ) { push(&contours, p); }
                i32 next = -1;
                while ( fill[cur] < offsets[cur + 1] ) {
                    i32 e = adjacency[fill[cur]++];
                    if ( !used[e] ) { next = e; break; }
                }
                if ( next < 0 ) { result = 0; break; }
                used[next] = 1;
                cur = kept.data[next].v0 == cur ? kept.data[next].v1 : kept.data[next].v0;
            }
            if ( result <= 0 ) { break; }
            while ( contours.count - first > 1 && contours.data[contours.count - 1] == contours.data[first] ) { --contours.count; }
            if ( contours.count - first < 3 ) { contours.count = first; continue; }
            push(&starts, first);
        }
        free(fill);
    }
    free(offsets);
    free(adjacency);
    free(used);
    release(&kept);
    release(&verts);

    // Join the outlines into one even-odd polygon: each extra outline hangs off the first one's start by a
    // bridge traversed out and back.
    reset(out);
    if ( result > 0 ) {
        for ( i64 c = 0; c < starts.count; ++c ) {
            i64 begin = starts.data[c];
            i64 end = c + 1 < starts.count ? starts.data[c + 1] : contours.count;
            for ( i64 i = begin; i < end; ++i ) { push(out, contours.data[i]); }
            if ( starts.count > 1 ) {
                push(out, contours.data[begin]);
                if ( c > 0 && c + 1 < starts.count ) { push(out, contours.data[0]); }
            }
        }
        if ( out->count > (i64)(INT32_MAX / 2) ) { result = -1; }
    }
    release(&contours);
    release(&starts);
    return result;
}

// Replaces out with the union of the area and the lasso, or with the area minus the lasso. Both outlines use
// the even-odd rule. An empty result means nothing remains selected. Fails when precision limits are exceeded.
static b32
sel_region_combine(const v2l* area, i64 na, const v2l* lasso, i64 nl, b32 subtract, DArray<v2l>* out)
{
    reset(out);
    if ( na < 3 ) { return false; }
    v2l o = area[0];
    for ( i64 i = 0; i < na; ++i ) { if ( !sel_lasso_local_point_safe(area[i], o) ) { return false; } }
    for ( i64 i = 0; i < nl; ++i ) { if ( !sel_lasso_local_point_safe(lasso[i], o) ) { return false; } }
    DArray<SelEdgeKey> ea = {}, eb = {};
    sel_bool_edges(area, na, &ea);
    sel_bool_edges(lasso, nl, &eb);
    static const double offsets[][2] = { { 0.0137, 0.0291 }, { -0.0213, 0.0119 }, { 0.0371, -0.0257 } };
    i32 result = 0;
    for ( i32 a = 0; a < 3 && result == 0; ++a ) {
        result = sel_bool_try(ea.data, ea.count, eb.data, eb.count, o, subtract, offsets[a][0], offsets[a][1], out);
    }
    release(&ea);
    release(&eb);
    if ( result <= 0 ) { reset(out); }
    return result > 0;
}

// Updates the marching-ants area from the finished lasso: replace it, or add or remove the outlined area.
// A click without an outline clears the area when replacing and leaves it unchanged otherwise.
static void
sel_replace_region_from_lasso(Milton* milton, i32 op)
{
    Selection* s = milton->selection;
    s->dirty = true;
    double area = 0;
    if ( s->lasso.count >= 3 ) {
        v2l o = s->lasso.data[0];
        for ( i64 i = 0; i < s->lasso.count; ++i ) {
            v2l a = s->lasso.data[i], b = s->lasso.data[(i + 1) % s->lasso.count];
            double ax = canvas_coordinate_difference(a.x, o.x), ay = canvas_coordinate_difference(a.y, o.y);
            double bx = canvas_coordinate_difference(b.x, o.x), by = canvas_coordinate_difference(b.y, o.y);
            area += ax * by - bx * ay;
        }
    }
    b32 outlined = fabs(area) >= 1.0;
    if ( op != SelLasso_REPLACE && (!outlined || !s->region) ) {
        // Nothing to remove from, or an empty outline: only adding to no area acts like a new selection.
        if ( !(op == SelLasso_ADD && outlined) ) { return; }
    }
    else if ( op != SelLasso_REPLACE ) {
        DArray<v2l> combined = {};
        if ( !sel_region_combine(s->region->points, s->region->count, s->lasso.data, s->lasso.count,
                                 op == SelLasso_SUBTRACT, &combined) ) {
            s->toast_n = -2;
            s->toast_until = SDL_GetTicks() + 3000;
            release(&combined);
            return;
        }
        StrokeMask* mask = combined.count >= 3 ? stroke_mask_create(combined.data, (i32)combined.count) : NULL;
        if ( mask ) { push(&milton->canvas->masks, mask); }
        s->region = s->region_orig = mask;
        release(&combined);
        return;
    }
    s->region = s->region_orig = NULL;
    if ( !outlined ) { return; }
    StrokeMask* mask = stroke_mask_create(s->lasso.data, (i32)s->lasso.count);
    push(&milton->canvas->masks, mask);
    s->region = s->region_orig = mask;
}

static void
sel_set_region_from_lasso(Milton* milton, i32 op = SelLasso_REPLACE)
{
    Selection* s = milton->selection;
    sel_deselect(milton);
    StrokeMask* before = s->region;
    sel_replace_region_from_lasso(milton, op);
    sel_push_region_op(milton, before);
}

// Select the working layer's strokes inside the region, honoring the whole/split setting.
static void
sel_pick_from_region(Milton* milton)
{
    Selection* s = milton->selection;
    StrokeMask* region = s->region;
    if ( !region ) { return; }
    reset(&s->lasso);
    for ( i32 i = 0; i < region->count; ++i ) { push(&s->lasso, region->points[i]); }
    s->lasso_bridges = sel_region_bridges(s, region);
    sel_pick_from_lasso(milton);
    s->lasso_bridges = NULL;
    reset(&s->lasso);
    s->region = s->region_orig = region;
}

// ---- Free transform handles

static void
box_to_canvas(Selection* s, double ux, double uy, double* ox, double* oy)
{
    double cs = cos(s->theta), sn = sin(s->theta);
    double lx = s->h0x * s->sx * ux;
    double ly = s->h0y * s->sy * uy;
    *ox = s->cx + lx * cs - ly * sn;
    *oy = s->cy + lx * sn + ly * cs;
}

struct SelOverlayPoint
{
    double x, y;
};

static b32 sel_overlay_project_local(CanvasView* view, Selection* selection, double x, double y,
                                     SelOverlayPoint* point);

static const i32 k_handle_u[8][2] = {
    {-1,-1}, {0,-1}, {1,-1}, {1,0}, {1,1}, {0,1}, {-1,1}, {-1,0},
};

static b32
sel_begin_drag(Milton* milton, v2l cur_raster, v2l m)
{
    Selection* s = milton->selection;
    CanvasView* view = milton->view;
    s->drag_mx = canvas_coordinate_difference(m.x, s->origin.x);
    s->drag_my = canvas_coordinate_difference(m.y, s->origin.y);
    s->s_cx = s->cx; s->s_cy = s->cy; s->s_theta = s->theta; s->s_sx = s->sx; s->s_sy = s->sy;

    double thresh = 12.0 * milton->gui->scale;
    i32 found = -1;
    double best = thresh * thresh;
    for ( i32 h = 0; h < 8; ++h ) {
        double wx, wy;
        box_to_canvas(s, k_handle_u[h][0], k_handle_u[h][1], &wx, &wy);
        SelOverlayPoint r;
        if ( !sel_overlay_project_local(view, s, wx, wy, &r) ) { return false; }
        double dx = (double)(f32)r.x - cur_raster.x, dy = (double)(f32)r.y - cur_raster.y;
        double d2 = dx*dx + dy*dy;
        if ( d2 < best ) { best = d2; found = h; }
    }

    if ( found >= 0 ) {
        s->drag_kind = SelDrag_SCALE;
        s->hx = k_handle_u[found][0];
        s->hy = k_handle_u[found][1];
        box_to_canvas(s, -s->hx, -s->hy, &s->anchor_x, &s->anchor_y);
        return true;
    }

    // Inside the box: translate. Outside: rotate.
    double cs = cos(s->theta), sn = sin(s->theta);
    double rx = s->drag_mx - s->cx, ry = s->drag_my - s->cy;
    double lx = rx * cs + ry * sn;
    double ly = -rx * sn + ry * cs;
    if ( fabs(lx) <= s->h0x * s->sx && fabs(ly) <= s->h0y * s->sy ) {
        s->drag_kind = SelDrag_TRANSLATE;
    } else {
        s->drag_kind = SelDrag_ROTATE;
        s->rot_start = atan2(ry, rx);
    }
    return true;
}

static b32
sel_update_drag(Milton* milton, v2l cur_raster)
{
    Selection* s = milton->selection;
    v2l m;
    if ( !try_raster_to_canvas_with_scale(milton->view, cur_raster, milton->view->scale, &m) ) {
        return false;
    }
    double mx = canvas_coordinate_difference(m.x, s->origin.x);
    double my = canvas_coordinate_difference(m.y, s->origin.y);
    if ( !(fabs(mx) <= CANVAS_LOCAL_TRANSFORM_LIMIT && fabs(my) <= CANVAS_LOCAL_TRANSFORM_LIMIT) ) {
        return false;
    }
    double previous_cx = s->cx, previous_cy = s->cy, previous_theta = s->theta;
    double previous_sx = s->sx, previous_sy = s->sy;

    if ( s->drag_kind == SelDrag_TRANSLATE ) {
        s->cx = s->s_cx + (mx - s->drag_mx);
        s->cy = s->s_cy + (my - s->drag_my);
    }
    else if ( s->drag_kind == SelDrag_ROTATE ) {
        double a = atan2(my - s->cy, mx - s->cx);
        s->theta = s->s_theta + (a - s->rot_start);
    }
    else {
        double cs = cos(s->theta), sn = sin(s->theta);
        double rx = mx - s->anchor_x, ry = my - s->anchor_y;
        double dx = rx * cs + ry * sn;
        double dy = -rx * sn + ry * cs;
        double nsx = s->s_sx, nsy = s->s_sy;
        if ( s->hx != 0 ) { nsx = max(0.02, s->hx * dx / (2.0 * s->h0x)); }
        if ( s->hy != 0 ) { nsy = max(0.02, s->hy * dy / (2.0 * s->h0y)); }
        if ( s->hx != 0 && s->hy != 0 && (SDL_GetModState() & KMOD_SHIFT) ) {
            double f = max(nsx / s->s_sx, nsy / s->s_sy);
            nsx = s->s_sx * f;
            nsy = s->s_sy * f;
        }
        s->sx = nsx;
        s->sy = nsy;
        // Keep the anchor fixed in the world.
        double alx = -s->hx * s->h0x * nsx;
        double aly = -s->hy * s->h0y * nsy;
        s->cx = s->anchor_x - (alx * cs - aly * sn);
        s->cy = s->anchor_y - (alx * sn + aly * cs);
    }
    if ( !sel_apply(milton) ) {
        s->cx = previous_cx; s->cy = previous_cy; s->theta = previous_theta;
        s->sx = previous_sx; s->sy = previous_sy;
    }
    return true;
}

static b32
sel_input_point_valid(Milton* milton, v2l raster, b32 selection_local, v2l* point)
{
    v2l checked;
    if ( !try_raster_to_canvas_with_scale(milton->view, raster, milton->view->scale, &checked) ) {
        return false;
    }
    if ( selection_local ) {
        const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
        if ( !(fabs(canvas_coordinate_difference(checked.x, milton->selection->origin.x)) <= limit
               && fabs(canvas_coordinate_difference(checked.y, milton->selection->origin.y)) <= limit) ) {
            return false;
        }
    }
    *point = checked;
    return true;
}

static b32
sel_input_coordinates_valid(Milton* milton, MiltonInput const* input, v2l cur,
                            b32 selection_local, v2l* point)
{
    for ( i32 i = 0; i < input->input_count; ++i ) {
        v2l checked;
        if ( !sel_input_point_valid(milton, input->points[i], selection_local, &checked) ) {
            return false;
        }
    }
    return sel_input_point_valid(milton, cur, selection_local, point);
}

static b32
sel_distant_point_definitely_outside(Selection* s, v2l point)
{
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    double x = fabs(canvas_coordinate_difference(point.x, s->origin.x));
    double y = fabs(canvas_coordinate_difference(point.y, s->origin.y));
    double extent = fabs(s->h0x * s->sx) + fabs(s->h0y * s->sy);
    double cs = cos(s->theta), sn = sin(s->theta);
    return (x > limit || y > limit)
           && fabs(s->cx) + extent <= limit * 0.5
           && fabs(s->cy) + extent <= limit * 0.5
           && fabs(cs) <= 1.0 && fabs(sn) <= 1.0;
}

static void
sel_reject_input(Milton* milton, b32 released)
{
    Selection* s = milton->selection;
    if ( s->state == SelState_MOVE || s->state == SelState_XFORM_DRAG ) {
        s->cx = s->s_cx; s->cy = s->s_cy; s->theta = s->s_theta;
        s->sx = s->s_sx; s->sy = s->s_sy;
        if ( !sel_apply(milton) ) {
            milton_log("Failed to restore selection after rejecting input.\n");
        }
    }
    reset(&s->lasso);
    s->state = SelState_IDLE;
    s->input_rejected = !released;
    s->toast_n = -6;
    s->toast_until = SDL_GetTicks() + 3000;
    milton_log("Selection input cancelled: canvas coordinate or precision limit exceeded.\n");
}

// Picks the strokes under the area and shows the transform gizmo, as Ctrl+T does.
static void
sel_enter_transform(Milton* milton)
{
    Selection* s = milton->selection;
    u32 toast_before = s->toast_until;
    sel_pick_from_region(milton);
    if ( s->active ) {
        s->xform_mode = true;
        s->resume_lasso = s->armed;
        s->armed = false;
    } else if ( s->toast_until == toast_before ) {
        s->toast_n = -7;
        s->toast_until = SDL_GetTicks() + 3000;
    }
}

// Paint the area with a hard round stroke in the current colour, clipped by the area itself.
static void
sel_fill(Milton* milton)
{
    Selection* s = milton->selection;
    sel_deselect(milton);
    StrokeMask* region = s->region;
    Layer* layer = milton->canvas->working_layer;
    i32 toast = 0;
    v2l points[2];
    i64 radius = 0;
    if ( !region ) { toast = -9; }
    else if ( !layer || !(layer->flags & LayerFlags_VISIBLE) ) { toast = -10; }
    else if ( !sel_fill_geometry(milton, region->bounds, points, &radius) ) { toast = -8; }
    if ( toast ) {
        s->toast_n = toast;
        s->toast_until = SDL_GetTicks() + 3000;
        return;
    }

    CanvasState* canvas = milton->canvas;
    float opacity = milton->settings->fill_opacity;
    if ( !(opacity >= 0.01f) ) { opacity = 0.01f; }
    if ( opacity > 1.0f ) { opacity = 1.0f; }

    Stroke st = {};
    st.brush.radius = radius;
    st.brush.alpha = opacity;
    st.brush.color = to_premultiplied(gui_get_picker_rgb(milton->gui), opacity);
    st.brush.pressure_opacity_min = 1.0f;
    st.brush.hardness = k_max_hardness;
    st.brush.shape = BrushShape_ROUND;
    st.brush.pressure_size_min = 1.0f;
    st.brush.shape_aspect = 1.0f;
    st.brush.shape_axis_x = 1.0f;
    st.num_points = 2;
    st.points = arena_alloc_array(&canvas->arena, 2, v2l);
    st.pressures = arena_alloc_array(&canvas->arena, 2, f32);
    for ( i32 i = 0; i < 2; ++i ) {
        st.points[i] = points[i];
        st.pressures[i] = 1.0f;
    }
    st.flags = StrokeFlag_FILL;
    if ( milton->settings->fill_preserve_opacity ) { st.flags |= StrokeFlag_PRESERVE_OPACITY; }
    st.mask = region;
    st.layer_id = layer->id;
    st.bounding_rect = bounding_box_for_stroke(&st);
    st.id = canvas->stroke_id_count++;
    layer::layer_push_stroke(layer, st);

    if ( gui_mark_color_used(milton->gui) && milton->renderer ) { gpu_update_picker(milton->renderer, &milton->gui->picker); }
    HistoryElement h = { HistoryElement_STROKE_ADD, layer->id };
    push(&canvas->history, h);
    clear_stroke_redo(milton);
    s->dirty = true;
    milton->render_settings.do_full_redraw = true;
}

// ---- Per-frame tick

b32
selection_tick(Milton* milton, MiltonInput const* input)
{
    Selection* s = milton->selection;
    PlatformState* platform = milton->platform;

    // Commands
    SelectionCommand cmd = s->pending;
    s->pending = SelCmd_NONE;
    switch ( cmd ) {
        case SelCmd_ARM_LASSO: {
            if ( s->xform_mode ) {
                s->resume_lasso = false;
                sel_deselect(milton);
            }
            s->armed = true;
            s->state = SelState_IDLE;
        } break;
        case SelCmd_DELETE: {
            if ( !s->active ) { sel_pick_from_region(milton); }
            if ( s->active ) { sel_do_delete(milton); }
        } break;
        case SelCmd_DESELECT: {
            // Clearing the area keeps the lasso tool active.
            sel_deselect(milton);
            StrokeMask* before = s->region;
            s->region = s->region_orig = NULL;
            sel_push_region_op(milton, before);
            s->state = SelState_IDLE;
            s->dirty = true;
        } break;
        case SelCmd_TRANSFORM: {
            if ( s->xform_mode ) {
                sel_deselect(milton);
            } else if ( s->region ) {
                sel_enter_transform(milton);
            }
        } break;
        case SelCmd_COMMIT: {
            if ( s->xform_mode ) { sel_deselect(milton); }
        } break;
        case SelCmd_CLEANUP: {
            sel_deselect(milton);
            sel_cleanup_layer(milton, milton->canvas->working_layer);
        } break;
        case SelCmd_FILL: {
            sel_fill(milton);
        } break;
        case SelCmd_CANCEL: {
            if ( s->xform_mode ) {
                sel_cancel_xform(milton);
                sel_free_items(milton);
            } else {
                s->armed = false;
            }
            s->state = SelState_IDLE;
        } break;
        default: break;
    }

    if ( s->active && !sel_layer(milton) ) {
        sel_free_items(milton);
        s->state = SelState_IDLE;
    }

    SelState state_before = s->state;

    b32 down = platform->is_pointer_down;
    b32 pressed = down && !s->prev_down;
    b32 released = !down || (input->flags & MiltonInputFlags_END_STROKE);
    s->prev_down = down;
    if ( s->input_rejected ) {
        if ( released ) { s->input_rejected = false; }
        return true;
    }

    v2l cur = VEC2L(platform->pointer);
    if ( input->input_count > 0 ) {
        cur = input->points[input->input_count - 1];
    }

    b32 blocked =    (input->flags & (MiltonInputFlags_PANNING | MiltonInputFlags_IMGUI_GRABBED_INPUT))
                  || platform->is_space_down
                  || platform->is_panning
                  || milton->gui->owns_user_input
                  || gui_point_hovers(milton->gui, platform->pointer)
                  || milton->current_mode == MiltonMode::DRAG_ZOOM
                  || milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE
                  || milton->current_mode == MiltonMode::TRANSFORM
                  || milton->current_mode == MiltonMode::EYEDROPPER
                  || milton->current_mode == MiltonMode::EXPORTING
                  || milton->current_mode == MiltonMode::PEEK_OUT;

    // Ctrl+drag on an area starts a Ctrl+T transform and drags its gizmo right away.
    SDL_Keymod press_mods = SDL_GetModState();
    b32 ctrl_transform = !s->xform_mode && !s->active && s->region
                         && (press_mods & KMOD_CTRL) && !(press_mods & KMOD_ALT);

    b32 rejected = false;
    switch ( s->state ) {
        case SelState_IDLE: {
            if ( pressed && !blocked && ctrl_transform ) {
                v2l c;
                if ( !sel_input_coordinates_valid(milton, input, cur, false, &c) ) {
                    sel_reject_input(milton, released);
                    rejected = true;
                    break;
                }
                sel_enter_transform(milton);
                if ( !s->xform_mode ) {
                    // Nothing to transform: swallow the drag instead of painting.
                    s->input_rejected = !released;
                    rejected = true;
                    break;
                }
                if ( !sel_input_coordinates_valid(milton, input, cur, true, &c)
                     || !sel_begin_drag(milton, cur, c) ) {
                    sel_reject_input(milton, released);
                    rejected = true;
                    break;
                }
                s->state = SelState_XFORM_DRAG;
            }
            else if ( pressed && !blocked && (s->armed || s->active) ) {
                v2l c;
                if ( !sel_input_coordinates_valid(milton, input, cur, false, &c)
                     || (!s->armed
                         && (s->xform_mode || !sel_distant_point_definitely_outside(s, c))
                         && !sel_input_coordinates_valid(milton, input, cur, true, &c)) ) {
                    sel_reject_input(milton, released);
                    rejected = true;
                    break;
                }
                if ( s->armed ) {
                    // Shift adds to the area and Alt removes from it; a plain drag replaces it.
                    SDL_Keymod mods = SDL_GetModState();
                    s->lasso_op = (mods & KMOD_SHIFT) ? SelLasso_ADD
                                  : (mods & KMOD_ALT) ? SelLasso_SUBTRACT : SelLasso_REPLACE;
                    reset(&s->lasso);
                    push(&s->lasso, c);
                    s->last_lasso_raster = v2f{(f32)cur.x, (f32)cur.y};
                    clear_smooth_filter(&s->lasso_filter, cur);
                    if ( milton->flags & MiltonStateFlags_BRUSH_SMOOTHING ) {
                        smooth_filter(&s->lasso_filter, cur, milton->settings->position_smoothing);
                    }
                    s->state = SelState_LASSO;
                }
                else if ( s->active && s->xform_mode ) {
                    if ( !sel_begin_drag(milton, cur, c) ) {
                        sel_reject_input(milton, released);
                        rejected = true;
                        break;
                    }
                    s->state = SelState_XFORM_DRAG;
                }
                else if ( s->active && sel_canvas_point_in_box(milton, c) ) {
                    if ( !sel_begin_drag(milton, cur, c) ) {
                        sel_reject_input(milton, released);
                        rejected = true;
                        break;
                    }
                    s->drag_kind = SelDrag_TRANSLATE;
                    s->state = SelState_MOVE;
                }
            }
        } break;
        case SelState_LASSO: {
            v2l checked;
            if ( input->input_count > 0
                 && !sel_input_coordinates_valid(milton, input, cur, false, &checked) ) {
                sel_reject_input(milton, released);
                rejected = true;
                break;
            }
            for ( i32 i = 0; i < input->input_count; ++i ) {
                v2l raw = input->points[i];
                v2f p = (milton->flags & MiltonStateFlags_BRUSH_SMOOTHING)
                        ? smooth_filter(&s->lasso_filter, raw, milton->settings->position_smoothing)
                        : v2f{(f32)raw.x, (f32)raw.y};
                f32 dx = p.x - s->last_lasso_raster.x;
                f32 dy = p.y - s->last_lasso_raster.y;
                if ( dx*dx + dy*dy >= 9 ) {
                    v2l point;
                    b32 smoothing = (milton->flags & MiltonStateFlags_BRUSH_SMOOTHING) != 0;
                    if ( smoothing ? !try_raster_to_canvas_f(milton->view, p, &point)
                         : !try_raster_to_canvas_with_scale(milton->view, raw, milton->view->scale, &point) ) {
                        sel_reject_input(milton, released);
                        rejected = true;
                        break;
                    }
                    push(&s->lasso, point);
                    s->last_lasso_raster = p;
                }
            }
            if ( rejected ) { break; }
            if ( released ) {
                sel_set_region_from_lasso(milton, s->lasso_op);
                reset(&s->lasso);
                s->state = SelState_IDLE;
            }
        } break;
        case SelState_MOVE:
        case SelState_XFORM_DRAG: {
            if ( input->input_count > 0 || released ) {
                v2l checked;
                if ( !sel_input_coordinates_valid(milton, input, cur, true, &checked)
                     || !sel_update_drag(milton, cur) ) {
                    sel_reject_input(milton, released);
                    rejected = true;
                    break;
                }
            }
            if ( released ) {
                if ( s->state == SelState_MOVE ) { sel_commit_xform(milton); }
                s->state = SelState_IDLE;
            }
        } break;
    }

    return rejected || state_before != SelState_IDLE || s->state != SelState_IDLE;
}

// ---- Overlay

enum SelOverlayClip
{
    SelOverlay_VISIBLE,
    SelOverlay_OUTSIDE,
    SelOverlay_UNREPRESENTABLE,
};

static b32
sel_overlay_project(CanvasView* view, double dx, double dy, b32 truncate, SelOverlayPoint* point)
{
    if ( view->scale <= 0 || view->scale > INT32_MAX ) { return false; }
    double limit = min((double)CANVAS_LOCAL_TRANSFORM_LIMIT, (double)view->scale * (double)((i64)1 << 37));
    if ( !(fabs(dx) <= limit && fabs(dy) <= limit) ) { return false; }
    double cs = cos(-(double)view->angle), sn = sin(-(double)view->angle);
    double x = (dx * cs - dy * sn) / view->scale;
    double y = (dy * cs + dx * sn) / view->scale;
    if ( truncate ) { x = trunc(x); y = trunc(y); }
    if ( view->flipped ) { x = -x; }
    x += view->zoom_center.x;
    y += view->zoom_center.y;
    if ( !(fabs(x) <= (double)((i64)1 << 38) && fabs(y) <= (double)((i64)1 << 38)) ) {
        return false;
    }
    *point = {x, y};
    return true;
}

static b32
sel_overlay_project_canvas(CanvasView* view, v2l canvas, SelOverlayPoint* point)
{
    return sel_overlay_project(view, canvas_coordinate_difference(canvas.x, view->pan_center.x),
                               canvas_coordinate_difference(canvas.y, view->pan_center.y), true, point);
}

static b32
sel_overlay_project_local(CanvasView* view, Selection* selection, double x, double y, SelOverlayPoint* point)
{
    double ox = canvas_coordinate_difference(selection->origin.x, view->pan_center.x);
    double oy = canvas_coordinate_difference(selection->origin.y, view->pan_center.y);
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    if ( !(fabs(ox) <= limit && fabs(oy) <= limit && fabs(x) <= limit && fabs(y) <= limit) ) {
        return false;
    }
    return sel_overlay_project(view, ox + floor(x + 0.5), oy + floor(y + 0.5), false, point);
}

static SelOverlayClip
sel_overlay_clip(CanvasView* view, SelOverlayPoint a, SelOverlayPoint b, double margin,
                 ImVec2* out_a, ImVec2* out_b)
{
    if ( view->screen_size.x <= 0 || view->screen_size.y <= 0
         || !(margin >= 0.0 && margin <= 100000.0) ) { return SelOverlay_UNREPRESENTABLE; }
    double t0 = 0, t1 = 1;
    double dx = b.x - a.x, dy = b.y - a.y;
    auto clip_axis = [&](double start, double delta, double lo, double hi) {
        if ( delta == 0 ) { return start >= lo && start <= hi; }
        double tmin = (lo - start) / delta, tmax = (hi - start) / delta;
        if ( tmin > tmax ) { double tmp = tmin; tmin = tmax; tmax = tmp; }
        t0 = max(t0, tmin);
        t1 = min(t1, tmax);
        return t0 <= t1;
    };
    if ( !clip_axis(a.x, dx, -margin, view->screen_size.x + margin)
         || !clip_axis(a.y, dy, -margin, view->screen_size.y + margin) ) {
        return SelOverlay_OUTSIDE;
    }
    *out_a = {(f32)(a.x + t0 * dx), (f32)(a.y + t0 * dy)};
    *out_b = {(f32)(a.x + t1 * dx), (f32)(a.y + t1 * dy)};
    return SelOverlay_VISIBLE;
}

static SelOverlayClip
sel_overlay_clip_canvas(CanvasView* view, v2l a, v2l b, double margin, ImVec2* out_a, ImVec2* out_b)
{
    SelOverlayPoint p, q;
    if ( !sel_overlay_project_canvas(view, a, &p) || !sel_overlay_project_canvas(view, b, &q) ) {
        return SelOverlay_UNREPRESENTABLE;
    }
    return sel_overlay_clip(view, p, q, margin, out_a, out_b);
}

static void
sel_overlay_set_limited(Milton* milton, b32 limited)
{
    Selection* s = milton->selection;
    if ( s->overlay_precision_limited != limited ) {
        if ( limited ) { milton_log("Selection overlay partially omitted: precision limit exceeded.\n"); }
        if ( milton->platform ) { milton->platform->force_next_frame = true; }
        s->overlay_precision_limited = limited;
    }
}

static void
sel_overlay_path(ImDrawList* dl, CanvasView* view, const v2l* points, i64 count, i64 stride,
                 b32 closed, ImU32 color, f32 width, ImU32 under_color, f32 under_width,
                 f32 single_radius, b32* limited)
{
    if ( count <= 0 ) { return; }
    static ImVec2* pts = NULL;
    static i64 capacity = 0;
    i64 sampled = 1 + (count - 1) / stride;
    if ( capacity < sampled ) {
        free(pts);
        pts = (ImVec2*)malloc(sizeof(ImVec2) * (size_t)sampled);
        if ( !pts ) { milton_die_gracefully("Cannot allocate selection overlay points."); }
        capacity = sampled;
    }
    b32 normal = true;
    const double safe_raster = 32768.0 + max(view->screen_size.x, view->screen_size.y);
    i64 n = 0;
    for ( i64 i = 0; i < count; i += stride ) {
        SelOverlayPoint p;
        if ( !sel_overlay_project_canvas(view, points[i], &p)
             || !(fabs(p.x) <= safe_raster && fabs(p.y) <= safe_raster) ) {
            normal = false;
            break;
        }
        pts[n++] = {(f32)p.x, (f32)p.y};
    }
    if ( normal ) {
        if ( n == 1 && single_radius > 0 ) {
            dl->AddCircle(pts[0], single_radius, color, 12, width);
        } else if ( n > 1 ) {
            if ( under_width > 0 ) { dl->AddPolyline(pts, (int)n, under_color, closed, under_width); }
            dl->AddPolyline(pts, (int)n, color, closed, width);
        }
        return;
    }
    if ( sampled == 1 ) {
        SelOverlayPoint p;
        if ( !sel_overlay_project_canvas(view, points[0], &p) ) { *limited = true; }
        return;
    }
    i64 segments = sampled - 1 + (closed ? 1 : 0);
    for ( i64 i = 0; i < segments; ++i ) {
        i64 a = i * stride, b = i + 1 == sampled ? 0 : (i + 1) * stride;
        ImVec2 p, q;
        SelOverlayClip result = sel_overlay_clip_canvas(view, points[a], points[b],
                                                       max(width, under_width) * 2.0 + 8.0, &p, &q);
        if ( result == SelOverlay_UNREPRESENTABLE ) { *limited = true; }
        else if ( result == SelOverlay_VISIBLE ) {
            if ( under_width > 0 ) { dl->AddLine(p, q, under_color, under_width); }
            dl->AddLine(p, q, color, width);
        }
    }
}

// Highlights only the part of a stroke's centerline that its clip chain lets through.
static void
sel_overlay_masked_path(ImDrawList* dl, CanvasView* view, Stroke* st, i64 stride,
                        ImU32 color, f32 width, b32* limited)
{
    i64 count = st->num_points;
    if ( count <= 0 ) { return; }
    auto lerp = [](v2l a, v2l b, double t) {
        return v2l{ a.x + (i64)floor(canvas_coordinate_difference(b.x, a.x) * t + 0.5),
                    a.y + (i64)floor(canvas_coordinate_difference(b.y, a.y) * t + 0.5) };
    };
    auto draw = [&](v2l a, v2l b) {
        ImVec2 p, q;
        SelOverlayClip result = sel_overlay_clip_canvas(view, a, b, width * 2.0 + 8.0, &p, &q);
        if ( result == SelOverlay_UNREPRESENTABLE ) { *limited = true; }
        else if ( result == SelOverlay_VISIBLE ) { dl->AddLine(p, q, color, width); }
    };
    v2l prev = st->points[0];
    b32 prev_in = sel_mask_contains(st->mask, prev);
    if ( count == 1 ) {
        SelOverlayPoint p;
        if ( prev_in && sel_overlay_project_canvas(view, prev, &p) ) {
            dl->AddCircle({(f32)p.x, (f32)p.y}, width * 8.0f / 3.0f, color, 12, width);
        }
        return;
    }
    for ( i64 i = stride; ; i += stride ) {
        if ( i >= count ) { i = count - 1; }
        v2l cur = st->points[i];
        b32 cur_in = sel_mask_contains(st->mask, cur);
        if ( prev_in && cur_in ) {
            draw(prev, cur);
        } else if ( prev_in != cur_in ) {
            // Find the crossing by bisection and draw the inside part.
            double lo = 0, hi = 1;
            for ( int step = 0; step < 16; ++step ) {
                double mid = (lo + hi) * 0.5;
                if ( sel_mask_contains(st->mask, lerp(prev, cur, mid)) == prev_in ) { lo = mid; } else { hi = mid; }
            }
            if ( prev_in ) { draw(prev, lerp(prev, cur, lo)); } else { draw(lerp(prev, cur, hi), cur); }
        }
        prev = cur;
        prev_in = cur_in;
        if ( i == count - 1 ) { break; }
    }
}

// Marching ants: a dark outline with light dashes that crawl along it over time.
static void
sel_overlay_ants(ImDrawList* dl, CanvasView* view, StrokeMask* mask, const u8* bridges, f32 ui, b32* limited)
{
    const f32 dash = 4.0f * ui;
    const f32 period = 2.0f * dash;
    const f32 width = max(1.0f, ui);
    f32 phase = fmodf((f32)(SDL_GetTicks() / 80) * ui, period);
    i64 stride = max((i64)1, (i64)mask->count / 4000);
    f32 travelled = 0;
    auto segment = [&](i64 i, i64 j) {
        ImVec2 p, q;
        SelOverlayClip clip = sel_overlay_clip_canvas(view, mask->points[i], mask->points[j], width + 2.0, &p, &q);
        if ( clip == SelOverlay_UNREPRESENTABLE ) { *limited = true; return; }
        if ( clip != SelOverlay_VISIBLE ) { return; }
        dl->AddLine(p, q, IM_COL32(0, 0, 0, 255), width);
        f32 dx = q.x - p.x, dy = q.y - p.y;
        f32 len = sqrtf(dx * dx + dy * dy);
        if ( !(len > 0.0f) ) { return; }
        for ( f32 t = 0; t < len; ) {
            f32 pos = fmodf(travelled + t + phase, period);
            f32 end = min(len, t + (pos < dash ? dash - pos : period - pos));
            if ( pos < dash ) {
                dl->AddLine(ImVec2(p.x + dx * t / len, p.y + dy * t / len),
                            ImVec2(p.x + dx * end / len, p.y + dy * end / len),
                            IM_COL32(255, 255, 255, 255), width);
            }
            t = max(end, t + 0.01f);
        }
        travelled = fmodf(travelled + len, period);
    };
    // Thin long outlines by joining up to stride edges, but never across a bridge between outlines.
    i64 start = 0;
    for ( i64 e = 0; e < mask->count; ++e ) {
        if ( bridges && bridges[e] ) {
            if ( e > start ) { segment(start, e); }
            start = e + 1;
        } else if ( e + 1 - start >= stride || e + 1 == mask->count ) {
            segment(start, (e + 1) % mask->count);
            start = e + 1;
        }
    }
}

void
selection_draw_overlay(Milton* milton)
{
    Selection* s = milton->selection;
    CanvasView* view = milton->view;
    f32 ui = milton->gui->scale;
    ImDrawList* dl = ImGui::GetOverlayDrawList();

    const ImU32 dark = IM_COL32(0, 0, 0, 220);
    const ImU32 light = IM_COL32(255, 255, 255, 230);
    const ImU32 accent = IM_COL32(0, 190, 255, 255);
    b32 overlay_limited = false;

    {
        Stroke* ws = &milton->working_stroke;
        if ( (ws->flags & StrokeFlag_CUT) && ws->num_points > 0 ) {
            double width = view->scale > 0 ? 2.0 * ws->brush.radius / view->scale : -1;
            i32 step = ws->num_points > 1500 ? ws->num_points / 1500 : 1;
            const ImU32 cc = IM_COL32(255, 80, 80, 110);
            if ( !(width >= 0 && width <= 100000.0) ) {
                overlay_limited = true;
            } else {
                SelOverlayPoint first = {};
                bool first_valid = sel_overlay_project_canvas(view, ws->points[0], &first);
                if ( !first_valid ) { overlay_limited = true; }
                if ( ws->num_points == 1 && first_valid
                     && first.x >= -width && first.x <= view->screen_size.x + width
                     && first.y >= -width && first.y <= view->screen_size.y + width ) {
                    dl->AddCircleFilled({(f32)first.x, (f32)first.y}, (f32)(width * 0.5), cc, 32);
                }
                SelOverlayPoint previous = first;
                b32 previous_valid = first_valid;
                for ( i32 i = 1; i < ws->num_points; i += step ) {
                    SelOverlayPoint current;
                    b32 current_valid = sel_overlay_project_canvas(view, ws->points[i], &current);
                    ImVec2 p, q;
                    SelOverlayClip result = previous_valid && current_valid
                                            ? sel_overlay_clip(view, previous, current, width * 0.5 + 8.0, &p, &q)
                                            : SelOverlay_UNREPRESENTABLE;
                    if ( result == SelOverlay_UNREPRESENTABLE ) { overlay_limited = true; }
                    else if ( result == SelOverlay_VISIBLE ) { dl->AddLine(p, q, cc, (f32)width); }
                    if ( !current_valid ) {
                        overlay_limited = true;
                    } else if ( current.x >= -width && current.x <= view->screen_size.x + width
                                && current.y >= -width && current.y <= view->screen_size.y + width ) {
                        dl->AddCircleFilled({(f32)current.x, (f32)current.y}, (f32)(width * 0.5), cc, 16);
                    }
                    if ( current_valid ) { previous = current; }
                    previous_valid = current_valid;
                }
            }
        }
        if ( s->toast_until && (i32)(s->toast_until - SDL_GetTicks()) > 0 ) {
            char msg[64];
            if ( s->toast_n == -10 ) {
                snprintf(msg, sizeof(msg), "Cannot fill a hidden layer");
            } else if ( s->toast_n == -9 ) {
                snprintf(msg, sizeof(msg), "Fill needs an active selection");
            } else if ( s->toast_n == -8 ) {
                snprintf(msg, sizeof(msg), "Fill exceeds canvas limits");
            } else if ( s->toast_n == -7 ) {
                snprintf(msg, sizeof(msg), "No strokes in the selection");
            } else if ( s->toast_n == -6 ) {
                snprintf(msg, sizeof(msg), "Selection cancelled: coordinate or precision limit");
            } else if ( s->toast_n == -5 ) {
                snprintf(msg, sizeof(msg), "Navigation stopped: canvas coordinate limit");
            } else if ( s->toast_n == -4 ) {
                snprintf(msg, sizeof(msg), "Stroke cancelled: invalid grid dimensions");
            } else if ( s->toast_n == -3 ) {
                snprintf(msg, sizeof(msg), "Stroke cancelled: canvas coordinate limit");
            } else if ( s->toast_n == -2 ) {
                snprintf(msg, sizeof(msg), "Lasso exceeds precision limits");
            } else if ( s->toast_n < 0 ) {
                snprintf(msg, sizeof(msg), "Selection transform exceeds canvas limits");
            } else {
                snprintf(msg, sizeof(msg), s->toast_n ? "Removed %d fully erased strokes" : "No fully erased strokes found", s->toast_n);
            }
            ImVec2 ts = ImGui::CalcTextSize(msg);
            dl->AddText(ImVec2((ImGui::GetIO().DisplaySize.x - ts.x) * 0.5f, ui * 8 + ((milton->flags & MiltonStateFlags_AUTOSAVE_BLOCKED) ? ui * 48 : 0.0f)), light, msg);
            if ( milton->platform ) { milton->platform->force_next_frame = true; }
        }
        if ( s->overlay_precision_limited ) {
            const char* msg = "Selection overlay limited: precision";
            ImVec2 ts = ImGui::CalcTextSize(msg);
            dl->AddText(ImVec2((ImGui::GetIO().DisplaySize.x - ts.x) * 0.5f, ui * 68), light, msg);
        }
    }

    if ( milton->flags & MiltonStateFlags_AUTOSAVE_BLOCKED ) {
        const char* msg = "Autosave paused - press Ctrl+S to save";
        ImVec2 ts = ImGui::CalcTextSize(msg);
        ImVec2 ds = ImGui::GetIO().DisplaySize;
        f32 top = (milton->gui->menu_visible ? ImGui::GetFrameHeight() : 0.0f) + ui * 6;
        ImVec2 p0 = ImVec2((ds.x - ts.x) * 0.5f - ui * 12, top);
        ImVec2 p1 = ImVec2(p0.x + ts.x + ui * 24, top + ts.y + ui * 10);
        dl->AddRectFilled(p0, p1, IM_COL32(220, 20, 20, 245), ui * 4);
        dl->AddText(ImVec2(p0.x + ui * 12, p0.y + ui * 5), IM_COL32(255, 255, 255, 255), msg);
    }

    if ( s->region && (s->state != SelState_LASSO || s->lasso_op != SelLasso_REPLACE) ) {
        sel_overlay_ants(dl, view, s->region, sel_region_bridges(s, s->region), ui, &overlay_limited);
        if ( milton->platform ) { milton->platform->wake_after_ms = 80; }
    }

    if ( s->state == SelState_LASSO && s->lasso.count > 1 ) {
        // Long lassos are thinned for display only; the selection test still uses every point.
        i64 stride = max((i64)1, s->lasso.count / 2000);
        sel_overlay_path(dl, view, s->lasso.data, s->lasso.count, stride, true,
                         accent, ui * 1.5f, dark, ui * 3, 0, &overlay_limited);
    }

    if ( !s->active || s->state == SelState_LASSO ) {
        sel_overlay_set_limited(milton, overlay_limited);
        return;
    }
    Layer* l = sel_layer(milton);
    if ( !l ) {
        sel_overlay_set_limited(milton, overlay_limited);
        return;
    }

    // Highlight the selected strokes.
    {
        // Keep the total drawn vertex count bounded however large the selection is.
        i64 total_points = 0;
        for ( i32 i = 0; i < s->n; ++i ) {
            Stroke* st = get(&l->strokes, s->items[i].index);
            // Clipped highlights test every sampled point against the mask polygons.
            i64 edges = 0;
            for ( StrokeMask* level = st->mask; level; level = level->parent ) { edges += level->count; }
            total_points += st->num_points * max((i64)1, edges / 16);
        }
        const i64 budget = 60000;
        i32 min_stride = (i32)max((i64)1, total_points / budget);
        for ( i32 i = 0; i < s->n; ++i ) {
            Stroke* st = get(&l->strokes, s->items[i].index);
            i32 stride = max(min_stride, max(1, st->num_points / 1500));
            if ( st->mask ) {
                sel_overlay_masked_path(dl, view, st, stride, accent, ui * 1.5f, &overlay_limited);
                continue;
            }
            sel_overlay_path(dl, view, st->points, st->num_points, stride, false,
                             accent, ui * 1.5f, 0, 0, ui * 4, &overlay_limited);
        }
    }

    // Bounding box
    SelOverlayPoint corners[4];
    b32 corner_valid[4];
    b32 normal_box = true;
    const double safe_raster = 32768.0 + max(view->screen_size.x, view->screen_size.y);
    const double cu[4][2] = { {-1,-1}, {1,-1}, {1,1}, {-1,1} };
    for ( i32 i = 0; i < 4; ++i ) {
        double wx, wy;
        box_to_canvas(s, cu[i][0], cu[i][1], &wx, &wy);
        corner_valid[i] = sel_overlay_project_local(view, s, wx, wy, &corners[i]);
        if ( !corner_valid[i] ) { overlay_limited = true; normal_box = false; }
        else if ( fabs(corners[i].x) > safe_raster || fabs(corners[i].y) > safe_raster ) {
            normal_box = false;
        }
    }
    if ( normal_box ) {
        ImVec2 box[4];
        for ( i32 i = 0; i < 4; ++i ) { box[i] = {(f32)corners[i].x, (f32)corners[i].y}; }
        dl->AddPolyline(box, 4, dark, true, ui * 3);
        dl->AddPolyline(box, 4, light, true, ui * 1.5f);
    } else {
        for ( i32 i = 0; i < 4; ++i ) {
            i32 j = (i + 1) % 4;
            if ( !corner_valid[i] || !corner_valid[j] ) { continue; }
            ImVec2 p, q;
            SelOverlayClip result = sel_overlay_clip(view, corners[i], corners[j], ui * 6 + 8, &p, &q);
            if ( result == SelOverlay_UNREPRESENTABLE ) { overlay_limited = true; }
            else if ( result == SelOverlay_VISIBLE ) {
                dl->AddLine(p, q, dark, ui * 3);
                dl->AddLine(p, q, light, ui * 1.5f);
            }
        }
    }

    if ( s->xform_mode ) {
        f32 hs = ui * 5;
        for ( i32 h = 0; h < 8; ++h ) {
            double wx, wy;
            box_to_canvas(s, k_handle_u[h][0], k_handle_u[h][1], &wx, &wy);
            SelOverlayPoint point;
            if ( !sel_overlay_project_local(view, s, wx, wy, &point) ) {
                overlay_limited = true;
                continue;
            }
            if ( point.x < -hs || point.x > view->screen_size.x + hs
                 || point.y < -hs || point.y > view->screen_size.y + hs ) { continue; }
            ImVec2 c = {(f32)point.x, (f32)point.y};
            dl->AddRectFilled(ImVec2(c.x - hs, c.y - hs), ImVec2(c.x + hs, c.y + hs), light);
            dl->AddRect(ImVec2(c.x - hs, c.y - hs), ImVec2(c.x + hs, c.y + hs), dark, 0.0f, ImDrawCornerFlags_All, ui * 1.5f);
        }
    }
    sel_overlay_set_limited(milton, overlay_limited);
}
