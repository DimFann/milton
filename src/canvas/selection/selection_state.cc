// Marching-ants selection area, free transform of the strokes inside it, and erased-stroke cleanup. See selection.h.

#include "selection.h"
#include "milton.h"
#include "gui.h"

enum SelOpKind
{
    SelOp_DELETE,
    SelOp_TRANSFORM,
    SelOp_LIQUEFY,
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
    Stroke  stroke;         // Removed stroke or alternate geometry for Liquefy.
};

struct SelOp
{
    i32         kind;
    i32         layer_id;
    i32         n;
    SelOpItem*  items;      // Ascending by index for operations that insert or remove strokes.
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

struct LiquefyEdit
{
    SelOpItem item;
    i32 capacity;
};

struct Selection
{
    DArray<LiquefyEdit> liquefy_edits;
    DArray<StrokeMask*> liquefy_masks;
    bool liquefy_dragging;
    u64 liquefy_refresh_at;
    bool liquefy_defer_refresh;
    i32 liquefy_layer_id;  // -1 when targeting all visible layers.
    v2l liquefy_previous;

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

    bool membrane_gesture;
    bool membrane_pending;
    bool membrane_has_drag;
    u32 membrane_deadline;
    v2l membrane_seed;
    v2l membrane_last;
    CanvasView membrane_view;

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
    // Ctrl+T previews a split without changing the document or undo stack.
    SelOp pending_cut;
    DArray<StrokeMask*> pending_masks;
    bool cut_applied;

    // Box and drag coordinates are relative to this canvas-space origin.
    v2l         origin;
    double      c0x, c0y, h0x, h0y;
    double      cx, cy, theta, sx, sy;
    double      box_angle; // Orientation at pick time, independent of user rotation.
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
    return s->xform_mode || s->armed || s->membrane_gesture || s->membrane_pending;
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

static bool
selection_tracing_lasso(Milton* milton)
{
    return selection_lasso_armed(milton) && milton->selection->state == SelState_LASSO;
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
    double cs = cos(s->box_angle+s->theta), sn = sin(s->box_angle+s->theta);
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

