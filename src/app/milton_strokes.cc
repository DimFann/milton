milton_primitive_line_input(Milton* milton, MiltonInput const* input, b32 end_stroke)
{
    if ( milton->flags & MiltonStateFlags_STROKE_INPUT_ERROR ) { return; }
    if ( end_stroke && milton->primitive_fsm == Primitive_DRAWING) {
        milton->primitive_fsm = Primitive_WAITING;
    }
    else if (input->input_count > 0) {
        v2l point;
        if ( !try_raster_to_canvas_with_scale(milton->view, input->points[input->input_count - 1],
                                              milton->view->scale, &point) ) {
            milton_reject_stroke(milton, false);
            return;
        }
        Stroke* ws = &milton->working_stroke;
        if ( milton->primitive_fsm == Primitive_WAITING ) {
            milton->primitive_fsm             = Primitive_DRAWING;
            ws->points[0]  = ws->points[1] = point;
            ws->pressures[0] = ws->pressures[1] = 1.0f;
            milton->working_stroke.num_points = 2;
            ws->brush                         = milton_get_brush(milton);
            ws->layer_id                      = milton->view->working_layer_id;
        }
        else if ( milton->primitive_fsm == Primitive_DRAWING ) {
            milton->working_stroke.points[1] = point;
        }
    }
}

static void
milton_primitive_rectangle_input(Milton* milton, MiltonInput const* input, b32 end_stroke)
{
    if ( milton->flags & MiltonStateFlags_STROKE_INPUT_ERROR ) { return; }
    if ( end_stroke && milton->primitive_fsm == Primitive_DRAWING) {
        milton->primitive_fsm = Primitive_WAITING;
    }
    else if (input->input_count > 0) {
        v2l point;
        if ( !try_raster_to_canvas_with_scale(milton->view, input->points[input->input_count - 1],
                                              milton->view->scale, &point) ) {
            milton_reject_stroke(milton, false);
            return;
        }

        Stroke* ws = &milton->working_stroke;
        if ( milton->primitive_fsm == Primitive_WAITING ) {
            milton->primitive_fsm             = Primitive_DRAWING;
            for (int i = 0; i < 5; ++i) {
                ws->points[i] = point;
                ws->pressures[i] = 1.0f;
            }
            ws->num_points = 5;
            ws->brush                         = milton_get_brush(milton);
            ws->layer_id                      = milton->view->working_layer_id;
        }
        else if ( milton->primitive_fsm == Primitive_DRAWING ) {
            v2l p0, p1, p3;
            v2l p2 = input->points[input->input_count - 1];
            if ( !try_canvas_to_raster_with_scale(milton->view, ws->points[0], milton->view->scale, &p0)
                 || !try_raster_to_canvas_with_scale(milton->view, {p2.x, p0.y}, milton->view->scale, &p1)
                 || !try_raster_to_canvas_with_scale(milton->view, {p0.x, p2.y}, milton->view->scale, &p3) ) {
                milton_reject_stroke(milton, false);
                return;
            }
            ws->points[1] = p1;
            ws->points[2] = point;
            ws->points[3] = p3;
            ws->points[4] = ws->points[0];
        }
    }
}

static void
milton_primitive_grid_input(Milton* milton, MiltonInput const* input, b32 end_stroke)
{
    if ( milton->flags & MiltonStateFlags_STROKE_INPUT_ERROR ) { return; }
    int c = milton->grid_columns;
    int r = milton->grid_rows;

    if ( end_stroke && milton->primitive_fsm == Primitive_DRAWING) {
        milton->primitive_fsm = Primitive_WAITING;
    }
    else if (input->input_count > 0) {
        if ( c < 1 || c > MILTON_MAX_GRID_SIZE || r < 1 || r > MILTON_MAX_GRID_SIZE ) {
            milton_reject_stroke(milton, true);
            return;
        }
        v2l point;
        if ( !try_raster_to_canvas_with_scale(milton->view, input->points[input->input_count - 1],
                                              milton->view->scale, &point) ) {
            milton_reject_stroke(milton, false);
            return;
        }
        Stroke* ws = &milton->working_stroke;
        if ( milton->primitive_fsm == Primitive_WAITING ) {
            milton->primitive_fsm             = Primitive_DRAWING;
            ws->num_points = 4 + 2 * c + 2 * r;
            for (int i = 0; i < ws->num_points; ++i) {
                ws->points[i] = point;
                ws->pressures[i] = 1.0f;
            }
            ws->brush                         = milton_get_brush(milton);
            ws->layer_id                      = milton->view->working_layer_id;
        }
        else if ( milton->primitive_fsm == Primitive_DRAWING ) {
            v2l p0;
            v2l p2 = input->points[input->input_count - 1];
            v2l generated[5 + 4 * MILTON_MAX_GRID_SIZE];
            if ( ws->num_points < 0 || ws->num_points > 4 + 4 * MILTON_MAX_GRID_SIZE ) {
                milton_reject_stroke(milton, true);
                return;
            }
            for ( int i = 0; i < ws->num_points; ++i ) { generated[i] = ws->points[i]; }
            if ( !try_canvas_to_raster_with_scale(milton->view, ws->points[0], milton->view->scale, &p0)
                 || !try_raster_to_canvas_with_scale(milton->view, {p2.x, p0.y}, milton->view->scale, &generated[1])
                 || !try_raster_to_canvas_with_scale(milton->view, {p0.x, p2.y}, milton->view->scale, &generated[3]) ) {
                milton_reject_stroke(milton, false);
                return;
            }
            generated[0] = generated[4] = ws->points[0];
            generated[2] = point;

            v2l current_point = p0;
            int index = 5;
            double height = canvas_coordinate_difference(p2.y, p0.y);
            double width = canvas_coordinate_difference(p2.x, p0.x);
            if ( !(height >= INT32_MIN && height <= INT32_MAX
                   && width >= INT32_MIN && width <= INT32_MAX) ) {
                milton_reject_stroke(milton, false);
                return;
            }
            int h = (int)height;
            int w = (int)width;
            int y_sign = 1;

            f32 cw = (f32) w / (f32)c;
            f32 rh = (f32) h / (f32)r;

            for (int i = 0; i < c; ++i) {
                current_point.y = y_sign == 1 ? p2.y : p0.y;
                y_sign *= -1;
                if ( !try_raster_to_canvas_with_scale(milton->view, current_point, milton->view->scale, &generated[index++]) ) {
                    milton_reject_stroke(milton, false);
                    return;
                }

                current_point.x = p0.x + (cw * (i+1));
                if ( !try_raster_to_canvas_with_scale(milton->view, current_point, milton->view->scale, &generated[index++]) ) {
                    milton_reject_stroke(milton, false);
                    return;
                }
            }

            y_sign = c % 2 == 0 ? 1 : -1;
            int x_sign = -1;

            for (int i = 0; i < r; ++i) {
                current_point.x = x_sign == 1 ? p2.x : p0.x;
                x_sign *= -1;
                if ( !try_raster_to_canvas_with_scale(milton->view, current_point, milton->view->scale, &generated[index++]) ) {
                    milton_reject_stroke(milton, false);
                    return;
                }

                current_point.y = y_sign == 1 ? p2.y - (rh * (i+1)) : p0.y + (rh * (i+1));
                if ( !try_raster_to_canvas_with_scale(milton->view, current_point, milton->view->scale, &generated[index++]) ) {
                    milton_reject_stroke(milton, false);
                    return;
                }
            }
            for ( int i = 0; i < ws->num_points; ++i ) { ws->points[i] = generated[i]; }
        }
    }
}

// Filter the shortest turn in the tip's angular period. Larger turns catch up
// faster, while every sample still contributes at maximum smoothing.
static f32
smooth_tilt_angle(f32 previous, f32 target, f32 strength, bool bitmap)
{
    if ( strength <= 0 ) { return target; }
    constexpr f32 pi = 3.14159265f;
    const f32 period = bitmap ? 2.0f * pi : pi;
    const f32 delta = remainderf(target - previous, period);
    const f32 turn = clamp((fabsf(delta) - pi / 90.0f) / (pi / 6.0f), 0.0f, 1.0f);
    const f32 adaptive = turn * turn * (3.0f - 2.0f * turn);
    const f32 slow_gain = 0.018f + 0.052f * adaptive;
    const f32 gain = powf(slow_gain, strength);
    return remainderf(previous + gain * delta, 2.0f * pi);
}

void
stroke_append_point(Stroke* stroke, v2l canvas_point, f32 pressure)
{
    b32 not_the_first =  stroke->num_points >= 1;

    // A point passes inspection if:
    // Add to current stroke.
    if ( stroke->num_points < STROKE_MAX_POINTS ) {
        int index = stroke->num_points++;
        stroke->points[index] = canvas_point;
        stroke->pressures[index] = pressure;
    }
}

// Returns the filtered position in raster space with sub-pixel precision. Input positions are whole
// pixels, so slow strokes show stair steps unless they are smoothed harder. The filter strength
// therefore adapts to the pointer speed: heavy when slow, `alpha` when fast.
static v2f
smooth_filter(SmoothFilter* filter, v2l input, f32 alpha)
{
    v2f point = v2f{ (f32)(input.x - filter->center.x), (f32)(input.y - filter->center.y) };

    if (filter->first)
    {
        filter->prediction = point;
        filter->last_raw = point;
        filter->speed = 0;
        filter->first = false;
    }
    else
    {
        v2f d = point - filter->last_raw;
        filter->last_raw = point;
        filter->speed += 0.2f * (sqrtf(d.x*d.x + d.y*d.y) - filter->speed);

        f32 t = clamp(filter->speed / 8.0f, 0.0f, 1.0f);
        f32 a = alpha * (0.15f + 0.85f * t);
        filter->prediction = a * point + (1 - a) * filter->prediction;
    }
    return v2f{ filter->prediction.x + filter->center.x, filter->prediction.y + filter->center.y };
}

// Keeps the existing fractional-input rounding behavior while checking the canvas limits.
static b32
try_raster_to_canvas_f(CanvasView* view, v2f p, v2l* result)
{
    if ( view->scale <= 0 || view->scale > INT32_MAX ) { return false; }
    f32 cos_angle = cosf(view->angle);
    f32 sin_angle = sinf(view->angle);
    f32 x = p.x - view->zoom_center.x;
    f32 y = p.y - view->zoom_center.y;
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    if ( !(fabs((double)x) <= limit / view->scale && fabs((double)y) <= limit / view->scale) ) {
        return false;
    }
    if ( view->flipped ) { x = -x; }
    double scale = (double)view->scale;
    double dx = (double)(x * cos_angle - y * sin_angle) * scale;
    double dy = (double)(y * cos_angle + x * sin_angle) * scale;
    if ( !(fabs(dx) <= limit && fabs(dy) <= limit) ) { return false; }
    v2l point;
    if ( !canvas_add_integral_offset(view->pan_center.x, trunc(dx), &point.x)
         || !canvas_add_integral_offset(view->pan_center.y, trunc(dy), &point.y) ) {
        return false;
    }
    *result = point;
    return true;
}

static void
clear_smooth_filter(SmoothFilter* filter, v2l center)
{
    filter->first = true;
    filter->center = center;
}

static u64 peek_out_duration_ms(Milton* milton);  // forward decl

static float
peek_out_interpolation(Milton* milton)
{
    float interp = 0.0f;

    WallTime time = platform_get_walltime();
    u64 ms = difference_in_ms(milton->peek_out->begin_anim_time, time);

    if (ms < peek_out_duration_ms(milton)) {
        interp = ms / (float)peek_out_duration_ms(milton);
    }
    else {
        interp = 1.0f;
    }

    if (milton->peek_out->peek_out_ended) {
        interp = 1 - interp;
    }
    return interp;
}

i64
milton_render_scale_with_interpolation(Milton* milton, float interp)
{
    if ( milton->current_mode == MiltonMode::PEEK_OUT ) {
        return lerp(milton->peek_out->low_scale, milton->peek_out->high_scale, interp);
    }
    else {
        return milton->view->scale;
    }
}

i64
milton_render_scale(Milton* milton)
{
    float interp = 1.0f;
    if (milton->current_mode == MiltonMode::PEEK_OUT) {
        interp = peek_out_interpolation(milton);
    }
    return milton_render_scale_with_interpolation(milton, interp);
}

static void
milton_reject_stroke(Milton* milton, b32 invalid_grid)
{
    milton_log(invalid_grid ? "Stroke cancelled: invalid grid dimensions.\n"
                            : "Stroke cancelled: canvas coordinate limit exceeded.\n");
    reset_working_stroke(milton);
    milton->primitive_fsm = Primitive_WAITING;
    milton->flags |= MiltonStateFlags_STROKE_INPUT_ERROR;
    milton->render_settings.do_full_redraw = true;
    selection_warn_stroke_input(milton, invalid_grid);
}

static void
milton_stroke_input(Milton* milton, MiltonInput const* input)
{
    if ( input->input_count == 0 || (milton->flags & MiltonStateFlags_STROKE_INPUT_ERROR) ) {
        return;
    }

    if ( milton->view->scale != milton_render_scale(milton) ) {
        return;  // We can't draw while peeking.
    }

    v2l first_point;
    if ( !try_raster_to_canvas_with_scale(milton->view, input->points[0], milton->view->scale, &first_point) ) {
        milton_reject_stroke(milton, false);
        return;
    }
    Stroke* ws = &milton->working_stroke;
    PerspectiveState* perspective = &milton->canvas->perspective;
    MiltonGui* gui = milton->gui;

    if ((milton->flags & MiltonStateFlags_BRUSH_SMOOTHING) && ws->num_points == 0) {
        clear_smooth_filter(milton->smooth_filter, input->points[0]);
    }
    if ( ws->num_points == 0 ) {
        milton->working_tilt_initialized = false;
        gui->perspective_snap_pending = perspective->enabled && perspective->snap
                                     && perspective->initialized
                                     && (perspective->mode == PerspectiveMode_1_POINT
                                         || perspective->mode == PerspectiveMode_2_POINT
                                         || perspective->mode == PerspectiveMode_3_POINT
                                         || perspective->mode == PerspectiveMode_5_POINT)
                                     && (perspective->snap_all_tools
                                         || milton->current_mode == MiltonMode::PEN)
                                     && !input->shift_down && !input->ctrl_down;
        gui->perspective_snap_active = false;
        gui->perspective_snap_vertical = false;
        gui->perspective_snap_axis = {};
    }
    if ( input->shift_down || input->ctrl_down ) {
        gui->perspective_snap_pending = false;
        gui->perspective_snap_active = false;
    }

    //milton_log("Stroke input with %d packets\n", input->input_count);
    {
        f32 ax = ws->brush.shape_axis_x, ay = ws->brush.shape_axis_y;
        BitmapTip* bitmap = ws->brush.bitmap;
        f32 bitmap_spacing = ws->brush.bitmap_spacing;
        b32 in_progress = ws->num_points > 0;
        const i64 bitmap_draw_scale = in_progress ? ws->brush.bitmap_draw_scale : milton->view->scale;
        ws->brush = milton_get_brush(milton);
        if ( !in_progress ) { ws->flags &= ~StrokeFlag_BRISTLE_ISOLATED; }
        if ( !in_progress && milton->settings->enable_bitmap_brushes
             && milton->brush_library && !(ws->flags & StrokeFlag_CUT) ) {
            int kind = milton_get_brush_enum(milton);
            if ( kind == BrushEnum_PEN || kind == BrushEnum_ERASER ) {
                const BrushLibrary& library = *milton->brush_library;
                const i32 selected = library.bitmap_patterns[kind];
                if ( selected < 0 ) { return; }
                if ( selected > 0 ) {
                    const BrushPattern& pattern = library.patterns[selected - 1];
                    bitmap_spacing = library.bitmap_spacing[kind];
                    bitmap = canvas_bitmap_tip(milton->canvas, pattern.width, pattern.height, pattern.coverage.data());
                    if ( !bitmap ) {
                        reset_working_stroke(milton);
                        milton->flags |= MiltonStateFlags_STROKE_INPUT_ERROR;
                        platform_dialog("The bitmap tip could not be added to this canvas.", "Bitmap brush");
                        return;
                    }
                }
            }
        }
        ws->brush.bitmap = bitmap;
        ws->brush.bitmap_spacing = bitmap ? bitmap_spacing : 0.0f;
        ws->brush.bitmap_draw_scale = bitmap ? bitmap_draw_scale : 0;
        if ( bitmap ) {
        ws->brush.shape = BrushShape_ROUND;
        ws->brush.corner_radius = 0;
    }
        if ( !in_progress && !bitmap && ws->brush.shape == BrushShape_BRISTLE
             && milton_get_brush_enum(milton) == BrushEnum_PEN ) {
            SpeckleMap map = milton->brush_library ? milton->brush_library->bristles : DEFAULT_BRISTLES;
            if ( milton->view->flipped ) {
                for ( i32 i = 0; i < map.count; ++i ) {
                    map.tips[i].y = -map.tips[i].y;
                    map.tips[i].angle = -map.tips[i].angle;
                }
            }
            if ( !milton->brush_library || !milton->brush_library->bristle_overlap ) {
                ws->flags |= StrokeFlag_BRISTLE_ISOLATED;
            }
            ws->bristles = canvas_speckle_map(milton->canvas, map);
            if ( !ws->bristles ) {
                reset_working_stroke(milton);
                milton->flags |= MiltonStateFlags_STROKE_INPUT_ERROR;
                platform_dialog("The speckle map is invalid or this canvas has too many maps.", "Bristle brush");
                return;
            }
        }
        if ( in_progress ) {
            ws->brush.shape_axis_x = ax;
            ws->brush.shape_axis_y = ay;
        }
        else if ( (bitmap || ws->bristles || ws->brush.shape == BrushShape_RECTANGLE) && ws->brush.tilt_angle ) {
            ws->angles = milton->working_angles;
        }
    }
    ws->layer_id = milton->view->working_layer_id;

    for ( int input_i = 0; input_i < input->input_count; ++input_i ) {

        v2l in_point = input->points[input_i];
        v2l canvas_point;
        if ( input_i == 0 ) {
            canvas_point = first_point;
        } else if ( !try_raster_to_canvas_with_scale(milton->view, in_point, milton->view->scale, &canvas_point) ) {
            milton_reject_stroke(milton, false);
            return;
        }
        if ( (milton->flags & MiltonStateFlags_BRUSH_SMOOTHING)
             && milton->settings->position_smoothing < 1.0f ) {
            v2f smoothed = smooth_filter(milton->smooth_filter, in_point, milton->settings->position_smoothing);
            if ( !try_raster_to_canvas_f(milton->view, smoothed, &canvas_point) ) {
                milton_reject_stroke(milton, false);
                return;
            }
        }

        if ( ws->num_points == 0 ) {
            gui->perspective_snap_origin = canvas_point;
            gui->perspective_snap_press_origin = canvas_point;
        }
        if ( gui->perspective_snap_pending || gui->perspective_snap_active ) {
            if ( ws->num_points > 0 && gui->perspective_snap_pending ) {
                const double mx = canvas_coordinate_difference(canvas_point.x, gui->perspective_snap_origin.x);
                const double my = canvas_coordinate_difference(canvas_point.y, gui->perspective_snap_origin.y);
                const double movement = sqrt(mx*mx + my*my);
                const i32 sample_distances[] = {32, 64, 128, 256};
                i32 sample_index = clamp(milton->settings->perspective_snap_sample_index, 0, 3);
                const double decision_pixels = (perspective->mode == PerspectiveMode_2_POINT
                                                || perspective->mode == PerspectiveMode_3_POINT
                                                || perspective->mode == PerspectiveMode_5_POINT)
                                               ? sample_distances[sample_index] * milton->gui->scale
                                               : 4.0 * milton->gui->scale;
                const double minimum_motion = (double)milton->view->scale * decision_pixels;
                if ( movement >= minimum_motion ) {
                    gui->perspective_snap_pending = false;
                    i32 point_count = perspective->mode == PerspectiveMode_3_POINT ? 3
                                      : perspective->mode == PerspectiveMode_2_POINT ? 2 : 1;
                    i32 snap_point = -1;
                    double snap_alignment = 0.0;
                    if ( perspective->mode != PerspectiveMode_5_POINT ) {
                        snap_point = perspective_select_snap_point(perspective->points, point_count,
                                                                   gui->perspective_snap_origin,
                                                                   canvas_point, minimum_motion,
                                                                   milton->settings->perspective_upward_bias,
                                                                   milton->view);
                    }
                    snap_alignment = snap_point >= 0
                        ? perspective_motion_alignment(perspective->points[snap_point],
                                                       gui->perspective_snap_origin, canvas_point)
                        : 0.0;
                    if ( perspective->mode == PerspectiveMode_5_POINT ) {
                        for ( i32 curve = 0; curve < 2; ++curve ) {
                            const double alignment = perspective_fisheye_alignment(
                                milton->view, perspective->points[0],
                                perspective->five_point_radius,
                                gui->perspective_snap_press_origin, canvas_point, curve,
                                perspective->horizontal_scalar,
                                perspective->vertical_scalar);
                            if ( alignment > snap_alignment ) {
                                snap_alignment = alignment;
                                snap_point = curve + 1;
                            }
                        }
                        const double center_alignment = perspective_motion_alignment(
                            perspective->points[0], gui->perspective_snap_press_origin,
                            canvas_point);
                        if ( center_alignment * center_alignment > snap_alignment ) {
                            snap_point = 0;
                        }
                    }
                    v2f vertical_axis = {};
                    const bool can_snap_vertical = perspective->snap_vertical
                        && (perspective->mode == PerspectiveMode_2_POINT
                            || perspective->mode == PerspectiveMode_3_POINT)
                        && perspective_horizon_normal(perspective->points[0],
                                                      perspective->points[1], &vertical_axis);
                    if ( can_snap_vertical
                         && perspective_motion_axis_alignment(vertical_axis,
                                                              gui->perspective_snap_origin,
                                                              canvas_point) > snap_alignment ) {
                        gui->perspective_snap_active = true;
                        gui->perspective_snap_vertical = true;
                        gui->perspective_snap_axis = vertical_axis;
                    }
                    if ( snap_point >= 0 ) {
                        if ( !gui->perspective_snap_vertical ) {
                            gui->perspective_snap_active = true;
                            gui->perspective_snap_point = snap_point;
                            if ( perspective->mode == PerspectiveMode_5_POINT
                                 && gui->perspective_snap_point > 0 ) {
                                perspective_fisheye_curve(
                                    milton->view, perspective->points[0],
                                    perspective->five_point_radius,
                                    gui->perspective_snap_press_origin,
                                    gui->perspective_snap_point - 1,
                                    perspective->horizontal_scalar,
                                    perspective->vertical_scalar,
                                    &gui->perspective_snap_curve);
                                v2l press_raster = {};
                                if ( try_canvas_to_raster_with_scale(
                                         milton->view, gui->perspective_snap_press_origin,
                                         milton->view->scale, &press_raster) ) {
                                    double best_parameter = 0.5;
                                    double best_distance = DBL_MAX;
                                    for ( i32 sample = 0; sample <= 128; ++sample ) {
                                        const double t = (double)sample / 128.0;
                                        const v2f p = perspective_fisheye_curve_point(
                                            gui->perspective_snap_curve, t);
                                        const double distance =
                                            pow((double)p.x - press_raster.x, 2)
                                            + pow((double)p.y - press_raster.y, 2);
                                        if ( distance < best_distance ) {
                                            best_distance = distance;
                                            best_parameter = t;
                                        }
                                    }
                                    gui->perspective_snap_curve_parameter = best_parameter;
                                }
                            }
                        }
                    }
                    if ( gui->perspective_snap_active ) {
                        for ( i32 point_index = 1; point_index < ws->num_points; ++point_index ) {
                            v2l projected = {};
                            const bool projected_ok = perspective->mode == PerspectiveMode_5_POINT
                                ? (gui->perspective_snap_point == 0
                                    ? perspective_project_to_line(
                                        perspective->points[0], gui->perspective_snap_origin,
                                        ws->points[point_index], &projected)
                                    : perspective_project_to_fisheye_curve(
                                        milton->view, gui->perspective_snap_curve,
                                        ws->points[point_index],
                                        gui->perspective_snap_curve_parameter,
                                        &projected))
                                : gui->perspective_snap_vertical
                                ? perspective_project_to_axis(gui->perspective_snap_origin,
                                                              gui->perspective_snap_axis,
                                                              ws->points[point_index], &projected)
                                : perspective_project_to_line(
                                      perspective->points[gui->perspective_snap_point],
                                      gui->perspective_snap_origin,
                                      ws->points[point_index], &projected);
                            if ( !projected_ok ) {
                                milton_reject_stroke(milton, false);
                                return;
                            }
                            ws->points[point_index] = projected;
                        }
                    }
                }
            }
            if ( gui->perspective_snap_active ) {
                v2l projected = {};
                const bool projected_ok = perspective->mode == PerspectiveMode_5_POINT
                    ? (gui->perspective_snap_point == 0
                        ? perspective_project_to_line(
                            perspective->points[0], gui->perspective_snap_origin,
                            canvas_point, &projected)
                        : perspective_project_to_fisheye_curve(
                            milton->view, gui->perspective_snap_curve,
                            canvas_point, gui->perspective_snap_curve_parameter,
                            &projected))
                    : gui->perspective_snap_vertical
                    ? perspective_project_to_axis(gui->perspective_snap_origin,
                                                  gui->perspective_snap_axis,
                                                  canvas_point, &projected)
                    : perspective_project_to_line(perspective->points[gui->perspective_snap_point],
                                                  gui->perspective_snap_origin,
                                                  canvas_point, &projected);
                if ( !projected_ok ) {
                    milton_reject_stroke(milton, false);
                    return;
                }
                canvas_point = projected;
            }
        }

        f32 pressure = NO_PRESSURE_INFO;

        if ( input->pressures[input_i] != NO_PRESSURE_INFO ) {
            f32 pressure_min = milton->settings->pressure_min;
            f32 curved = pressure_curve_eval(milton->settings, clamp(input->pressures[input_i], 0.0f, 1.0f));
            pressure = pressure_min + curved * (1.0f - pressure_min);

            // Low-pass the mapped pressure against the previous point of this stroke.
            const f32 pressure_smoothing = milton->settings->pressure_smoothing;
            if ( ws->num_points > 0 && pressure_smoothing < 1.0f ) {
                f32 prev = ws->pressures[ws->num_points - 1];
                pressure = prev + pressure_smoothing * (pressure - prev);
            }
        } else {
            pressure = 1.0f;
        }

        i32 index = ws->num_points;
        stroke_append_point(ws, canvas_point, pressure);
        if ( ws->angles && ws->num_points > index ) {
            f32 angle;
            if ( input->tilt_valid[input_i] && isfinite(input->tilt_angles[input_i]) ) {
                angle = brush_canvas_angle(milton->view, ws->brush.shape_angle + input->tilt_angles[input_i] + 90.0f);
                if ( index > 0 && milton->working_tilt_initialized ) {
                    const f32 strength = milton->settings->tilt_smoothing_percent / 100.0f;
                    angle = smooth_tilt_angle(ws->angles[index - 1], angle, strength, ws->brush.bitmap || ws->bristles);
                }
                milton->working_tilt_initialized = true;
            } else if ( index > 0 ) {
                angle = ws->angles[index - 1];
            } else {
                angle = brush_canvas_angle(milton->view, ws->brush.shape_angle);
            }
            ws->angles[index] = angle;
        }
    }
    if ( ws->bristles ) {
        for ( i32 i = 0; i < ws->num_points; ++i ) {
            if ( !bristle_point_fits(ws->points[i], ws->brush.radius) ) {
                milton_reject_stroke(milton, false);
                return;
            }
        }
    }
}

static void
