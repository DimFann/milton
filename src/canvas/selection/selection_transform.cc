// ---- Free transform handles

static void
box_to_canvas(Selection* s, double ux, double uy, double* ox, double* oy)
{
    double cs = cos(s->box_angle+s->theta), sn = sin(s->box_angle+s->theta);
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
    double cs = cos(s->box_angle+s->theta), sn = sin(s->box_angle+s->theta);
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
        double cs = cos(s->box_angle+s->theta), sn = sin(s->box_angle+s->theta);
        double rx = mx - s->anchor_x, ry = my - s->anchor_y;
        double dx = rx * cs + ry * sn;
        double dy = -rx * sn + ry * cs;
        double nsx = s->s_sx, nsy = s->s_sy;
        if ( s->hx != 0 ) { nsx = max(0.02, s->hx * dx / (2.0 * s->h0x)); }
        if ( s->hy != 0 ) { nsy = max(0.02, s->hy * dy / (2.0 * s->h0y)); }
        if ( s->hx != 0 && s->hy != 0 && (SDL_GetModState() & SDL_KMOD_SHIFT) ) {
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
    double cs = cos(s->box_angle+s->theta), sn = sin(s->box_angle+s->theta);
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
    sel_pick_from_region(milton,true);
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
    bool created = animation_assign_stroke(milton,layer,st);
    layer::layer_push_stroke(layer, st);

    if ( gui_mark_color_used(milton->gui) && milton->renderer ) { gpu_update_picker(milton->renderer, &milton->gui->picker); }
    HistoryElement h = { created ? HistoryElement_STROKE_ADD_JOINED : HistoryElement_STROKE_ADD, layer->id };
    push(&canvas->history, h);
    clear_stroke_redo(milton);
    s->dirty = true;
    milton->render_settings.do_full_redraw = true;
}

