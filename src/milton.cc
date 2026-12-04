// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#include "milton.h"

#include "common.h"
#include "color.h"
#include "canvas.h"
#include "gui.h"
#include "renderer.h"
#include "localization.h"
#include "persist.h"
#include "platform.h"
#include "vector.h"
#include "bindings.h"

// Defined below.
static void milton_validate(Milton* milton);

void
milton_set_background_color(Milton* milton, v3f background_color)
{
    milton->view->background_color = background_color;
    gpu_update_background(milton->renderer, milton->view->background_color);
}

static void
init_view(CanvasView* view, v3f background_color, i32 width, i32 height, i64 default_scale)
{
    milton_log("Setting default view\n");

    auto size = view->screen_size;

    *view = CanvasView{};

    view->size = sizeof(CanvasView);
    view->background_color  = background_color;
    view->screen_size       = size;
    view->zoom_center       = size / 2;
    view->scale             = default_scale;
    view->angle             = 0.0f;
    view->flipped           = 0;
    view->screen_size       = { width, height };
}

i64
milton_coordinate_resolution(Milton const* milton)
{
    return milton->persist && milton->persist->coordinate_resolution == MLT_RESOLUTION_DEEP
           ? MLT_RESOLUTION_DEEP : MLT_RESOLUTION_LEGACY;
}

i64
milton_min_scale(Milton const*)
{
    return MINIMUM_SCALE;
}

i64
milton_default_scale(Milton const* milton)
{
    return (i64)MILTON_DEFAULT_SCALE * milton_coordinate_resolution(milton);
}

i64
milton_max_scale(Milton const* milton)
{
    return (i64)VIEW_SCALE_LIMIT * milton_coordinate_resolution(milton);
}

// The zoom readout, relative to the default scale; see the main menu bar.
double
milton_zoom_level(Milton const* milton, i64 scale)
{
    return log2(1 + scale / (double)milton_default_scale(milton)) / log2(SCALE_FACTOR);
}

// Inverse of milton_zoom_level for the user's default zoom level setting.
i64
milton_initial_scale(Milton const* milton)
{
    double level = milton->settings ? milton->settings->default_zoom_level : 2.0;
    if ( !(level > 0.0) ) { level = 2.0; }
    double scale = (double)milton_default_scale(milton) * (pow((double)SCALE_FACTOR, level) - 1.0);
    i64 lo = milton_min_scale(milton);
    i64 hi = milton_max_scale(milton);
    if ( !(scale >= (double)lo) ) { return lo; }
    if ( scale >= (double)hi ) { return hi; }
    return (i64)llround(scale);
}

int
milton_get_brush_enum(Milton const* milton)
{
    int brush_enum = BrushEnum_NOBRUSH;
    switch ( milton->current_mode ) {
        case MiltonMode::PEN: {
            brush_enum = BrushEnum_PEN;
        } break;
        case MiltonMode::ERASER: {
            brush_enum = BrushEnum_ERASER;
        } break;
        case MiltonMode::BLUR: {
            brush_enum = BrushEnum_BLUR;
        } break;
        case MiltonMode::PRIMITIVE_LINE:
        case MiltonMode::PRIMITIVE_RECTANGLE:
        case MiltonMode::PRIMITIVE_GRID: {
            brush_enum = BrushEnum_PRIMITIVE;
        } break;
        case MiltonMode::DRAG_BRUSH_SIZE: {
            brush_enum = milton->drag_brush->brush_idx;
        } break;
        case MiltonMode::EXPORTING:
        case MiltonMode::EYEDROPPER:
        case MiltonMode::HISTORY:
        default: {
        } break;
    }
    return brush_enum;
}

static void
milton_update_brushes(Milton* milton)
{
    for ( int i = 0; i < BrushEnum_COUNT; ++i ) {
        Brush* brush = &milton->brushes[i];
        if ( milton->working_stroke.flags & StrokeFlag_RELATIVE_TO_CANVAS ) {
            // Keep the brush's size on the canvas constant: its pixel size follows the zoom.
            if ( milton->brush_sizes[i] != milton->brush_ref_size[i] ) {
                milton->brush_ref_radius[i] = (double)milton->brush_sizes[i] * (double)milton->view->scale;
            }
            else {
                i32 px = (i32)(milton->brush_ref_radius[i] / (double)milton->view->scale + 0.5);
                milton->brush_sizes[i] = clamp(px, 1, MILTON_MAX_BRUSH_SIZE);
            }
            milton->brush_ref_size[i] = milton->brush_sizes[i];
        }
        else {
            milton->brush_ref_size[i] = 0;
        }
        i32 size = milton->brush_sizes[i];

        brush->radius = size * milton->view->scale;
        mlt_assert(brush->radius < FLT_MAX);
        if ( i == BrushEnum_PEN ) {
            // Alpha is set by the UI
            brush->color = to_premultiplied(gui_get_picker_rgb(milton->gui), brush->alpha);
        }
        else if ( i == BrushEnum_ERASER ) {
            // Nothing
        }
        else if ( i == BrushEnum_BLUR ) {
            brush->color = {brush->alpha, brush->alpha, brush->alpha, brush->alpha};
        }
        else if ( i == BrushEnum_PRIMITIVE ) {
            brush->color = to_premultiplied(gui_get_picker_rgb(milton->gui), brush->alpha);
        }
    }
}


// Eyedropper
void
eyedropper_init(Milton* milton)
{
    Eyedropper* e = milton->eyedropper;
    if (!e->buffer)
    {
        const u8* pixels = NULL;
        if ( !gpu_get_last_rendered_canvas(milton->renderer, &pixels, &e->sample_view) ) {
            if ( !e->waiting ) { milton_log("Color sampling is waiting for the first completed canvas frame.\n"); }
            e->waiting = true;
            return;
        }
        size_t bytes = (size_t)e->sample_view.screen_size.w * e->sample_view.screen_size.h * 4;
        e->buffer = (u8*)mlt_calloc(bytes, 1, "Bitmap");
        memcpy(e->buffer, pixels, bytes);
        e->waiting = false;
    }
}

void
eyedropper_input(Eyedropper* e, MiltonGui* gui, i32 w, i32 h, v2i point, CanvasView* view = NULL)
{
    if ( !e->buffer ) { return; }
    if ( view ) {
        if ( point.x < 0 || point.y < 0 || point.x >= view->screen_size.w || point.y >= view->screen_size.h ) { return; }
        const CanvasView& source = e->sample_view;
        double dx = (point.x + 0.5 - view->zoom_center.x) * (view->flipped ? -1 : 1);
        double dy = point.y + 0.5 - view->zoom_center.y;
        double c = cos(view->angle), s = sin(view->angle);
        double wx = ((double)view->pan_center.x - source.pan_center.x)
                    + view->scale * (c * dx - s * dy);
        double wy = ((double)view->pan_center.y - source.pan_center.y)
                    + view->scale * (s * dx + c * dy);
        c = cos(source.angle); s = sin(source.angle);
        double x = source.zoom_center.x + (source.flipped ? -1 : 1) * (c * wx + s * wy) / source.scale;
        double y = source.zoom_center.y + (-s * wx + c * wy) / source.scale;
        if ( x < 0 || x >= w || y < 0 || y >= h ) { return; }
        point = {(i32)floor(x), (i32)floor(y)};
    }
    u32* pixels = (u32*)e->buffer;
    if ( point.y >= 0 && point.y < h && point.x >= 0 && point.x < w ) {
        v4f color = color_u32_to_v4f(pixels[point.y * w + point.x]);
        gui_picker_from_rgb(&gui->picker, color.rgb);
    }
}

void
eyedropper_deinit(Eyedropper* e)
{
    if ( e->buffer ) {
        mlt_free(e->buffer, "Bitmap");
        e->buffer = NULL;
    }
    e->waiting = false;
}

static void
eyedropper_sample(Milton* milton)
{
    v2i point = milton->platform->pointer;
    if ( !milton->eyedropper->buffer ) { eyedropper_init(milton); }
    eyedropper_input(milton->eyedropper, milton->gui,
                     milton->eyedropper->sample_view.screen_size.w,
                     milton->eyedropper->sample_view.screen_size.h,
                     point, milton->view);
    platform_update_eyedropper_cursor(milton->platform, gui_get_picker_rgb(milton->gui), milton->gui->scale);
    gpu_update_picker(milton->renderer, &milton->gui->picker);
}

// Screen-space tip angle in degrees. With tilt enabled the long axis is perpendicular to the pen's lean.
static f32
brush_effective_angle(Brush const& b)
{
    f32 angle = b.shape_angle;
    if ( b.tilt_angle && EasyTab != NULL && EasyTab->PenInProximity && EasyTab->TiltValid ) {
        angle += EasyTab->TiltAngleDeg + 90.0f;
    }
    return angle;
}

static f32
brush_canvas_angle(CanvasView* view, f32 screen_angle)
{
    const float rad = screen_angle * 3.14159265f / 180.0f;
    v2f dir = { cosf(rad), sinf(rad) };
    CanvasView local = *view;
    local.pan_center = {};
    v2l c0 = raster_to_canvas(&local, { 0, 0 });
    v2l c1 = raster_to_canvas(&local, { (i32)(dir.x * 1024.0f), (i32)(dir.y * 1024.0f) });
    return atan2f((f32)canvas_coordinate_difference(c1.y, c0.y),
                  (f32)canvas_coordinate_difference(c1.x, c0.x));
}

static Brush
milton_get_brush(Milton const* milton)
{
    int brush_enum = milton_get_brush_enum(milton);

    Brush brush = milton->brushes[brush_enum];
    brush.shape_aspect = clamp(brush.shape_aspect, 0.05f, 1.0f);
    brush.pressure_size_min = clamp(brush.pressure_size_min, 0.0f, 1.0f);
    if ( brush_enum == BrushEnum_BLUR ) {
        // Bake the response into new strokes so existing saved blur keeps its appearance.
        float remaining = 1.0f - clamp(brush.alpha, 0.0f, 1.0f);
        brush.alpha = 1.0f - remaining * remaining * remaining;
    }

    // The angle is relative to the screen; strokes store the axis in canvas space.
    const float rad = brush_effective_angle(brush) * 3.14159265f / 180.0f;
    v2f dir = { cosf(rad), sinf(rad) };
    CanvasView local = *milton->view;
    local.pan_center = {};
    v2l c0 = raster_to_canvas(&local, { 0, 0 });
    v2l c1 = raster_to_canvas(&local, { (i32)(dir.x * 1024.0f), (i32)(dir.y * 1024.0f) });
    v2f axis = normalized(v2f{ (float)canvas_coordinate_difference(c1.x, c0.x),
                               (float)canvas_coordinate_difference(c1.y, c0.y) });
    brush.shape_axis_x = axis.x;
    brush.shape_axis_y = axis.y;

    return brush;
}

// Outline shape for the pen and eraser; other tools use a circle.
static void
get_outline_shape(Milton const* milton, i32* shape, f32* aspect, f32* angle)
{
    int brush_enum = milton_get_brush_enum(milton);
    if ( brush_enum == BrushEnum_PEN || brush_enum == BrushEnum_ERASER ) {
        Brush const& b = milton->brushes[brush_enum];
        *shape = b.shape;
        *aspect = clamp(b.shape_aspect, 0.05f, 1.0f);
        *angle = brush_effective_angle(b);
    }
}

static i32*
pointer_to_brush_size(Milton* milton)
{
    int brush_enum = milton_get_brush_enum(milton);
    i32* ptr = &milton->brush_sizes[brush_enum];
    return ptr;
}

static b32
is_user_drawing(Milton const* milton)
{
    b32 result = milton->working_stroke.num_points > 0;
    return result;
}

static b32
mode_is_for_drawing(MiltonMode mode)
{
    b32 result = mode == MiltonMode::PEN ||
            mode == MiltonMode::ERASER ||
            mode == MiltonMode::BLUR ||
            mode == MiltonMode::DRAG_BRUSH_SIZE ||
            mode == MiltonMode::DRAG_ZOOM ||
            mode_is_for_primitives(mode);
    return result;
}

static size_t
get_gui_visibility_index(Milton* milton)
{
    size_t idx = Milton::GuiVisibleCategory_OTHER;
    // Rotating with Alt is a temporary mode; it keeps the drawing UI.
    if (current_mode_is_for_drawing(milton) || milton->current_mode == MiltonMode::TRANSFORM
        || milton->current_mode == MiltonMode::EYEDROPPER || milton->current_mode == MiltonMode::FILL) {
        idx = Milton::GuiVisibleCategory_DRAWING;
    }
    else if (milton->current_mode == MiltonMode::EXPORTING) {
        idx = Milton::GuiVisibleCategory_EXPORTING;
    }
    return idx;
}

void
milton_toggle_gui_visibility(Milton* milton)
{
    size_t idx = get_gui_visibility_index(milton);
    milton->mode_gui_visibility[idx] = !milton->mode_gui_visibility[idx];
}

void
milton_set_gui_visibility(Milton* milton, b32 visible)
{
    size_t idx = get_gui_visibility_index(milton);
    milton->mode_gui_visibility[idx] = visible;
}

b32
current_mode_is_for_drawing(Milton const* milton)
{
    return mode_is_for_drawing(milton->current_mode);
}

b32
mode_is_for_primitives(MiltonMode mode)
{
    return mode == MiltonMode::PRIMITIVE_LINE ||
        mode == MiltonMode::PRIMITIVE_RECTANGLE ||
        mode == MiltonMode::PRIMITIVE_GRID;
}

static void
clear_stroke_redo(Milton* milton)
{
    while ( milton->canvas->stroke_graveyard.count > 0 ) {
        Stroke s = pop(&milton->canvas->stroke_graveyard);
    }
    // Any new edit invalidates everything that could be redone.
    reset(&milton->canvas->redo_stack);
    selection_clear_redo(milton);
}

void
milton_commit_background_color(Milton* milton, v3f background_color)
{
    if ( milton->view->background_color == background_color ) { return; }
    if ( milton->canvas->background_changes.count >= MAX_BACKGROUND_HISTORY ) {
        milton_die_gracefully("Cannot record another background color change.");
    }
    BackgroundColorChange change = {milton->view->background_color, background_color};
    i32 index = (i32)milton->canvas->background_changes.count;
    push(&milton->canvas->background_changes, change);
    push(&milton->canvas->history, HistoryElement{HistoryElement_BACKGROUND_COLOR, index});
    clear_stroke_redo(milton);
    milton_set_background_color(milton, background_color);
}

void reset_working_stroke(Milton* milton);  // forward declaration
static void milton_reject_stroke(Milton* milton, b32 invalid_grid);

static void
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
        b32 in_progress = ws->num_points > 0;
        ws->brush = milton_get_brush(milton);
        if ( in_progress ) {
            ws->brush.shape_axis_x = ax;
            ws->brush.shape_axis_y = ay;
        }
        else if ( ws->brush.shape == BrushShape_RECTANGLE && ws->brush.tilt_angle ) {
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
        if (milton->flags & MiltonStateFlags_BRUSH_SMOOTHING) {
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
                i32 sample_index = clamp(perspective->snap_sample_index, 0, 3);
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
                                                                   perspective->upward_bias,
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

            // Low-pass the raw tablet pressure against the previous point of this stroke.
            if ( ws->num_points > 0 ) {
                const f32 pressure_smoothing = milton->settings->pressure_smoothing;  // 1.0 = raw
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
            if ( input->tilt_valid[input_i] ) {
                angle = brush_canvas_angle(milton->view, ws->brush.shape_angle + input->tilt_angles[input_i] + 90.0f);
            } else if ( index > 0 ) {
                angle = ws->angles[index - 1];
            } else {
                angle = brush_canvas_angle(milton->view, ws->brush.shape_angle);
            }
            ws->angles[index] = angle;
        }
    }
}

static void
milton_warn_navigation_limit(Milton* milton)
{
    milton_log("Navigation stopped: canvas coordinate limit exceeded.\n");
    selection_warn_navigation_coordinate_limit(milton);
}

static b32
milton_set_zoom_at_point_with_scale(Milton* milton, v2i new_zoom_center, i64 scale)
{
    v2l pan_center;
    if ( !try_raster_to_canvas_with_scale(milton->view, v2i_to_v2l(new_zoom_center), scale, &pan_center) ) {
        milton_warn_navigation_limit(milton);
        return false;
    }
    milton->view->pan_center = pan_center;
    milton->view->zoom_center = new_zoom_center;
    gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
    return true;
}

b32
milton_set_zoom_at_point(Milton* milton, v2i new_zoom_center)
{
    return milton_set_zoom_at_point_with_scale(milton, new_zoom_center, milton_render_scale(milton));
}

b32
milton_set_zoom_at_screen_center(Milton* milton)
{
    return milton_set_zoom_at_point(milton, milton->view->screen_size / 2);
}

void
milton_set_canvas_file_(Milton* milton, PATH_CHAR* fname, b32 is_default)
{
    milton_log("Set milton file: %s\n", fname);
    if ( is_default ) {
        milton->flags |= MiltonStateFlags_DEFAULT_CANVAS;
    } else {
        milton->flags &= ~MiltonStateFlags_DEFAULT_CANVAS;
    }

    u64 len = PATH_STRLEN(fname);
    if ( len > MAX_PATH ) {
        milton_log("milton_set_canvas_file: fname was too long %lu\n", len);
        fname = TO_PATH_STR("MiltonPersist.mlt");
    }
    milton->persist->mlt_file_path = fname;

    if ( !is_default ) {
        milton_set_last_canvas_fname(fname);
    } else {
        milton_unset_last_canvas_fname();
    }
}

void
milton_set_canvas_file(Milton* milton, PATH_CHAR* fname)
{
    milton_set_canvas_file_(milton, fname, false);
}

// Helper function
void
milton_set_default_canvas_file(Milton* milton)
{
    PATH_CHAR* f = (PATH_CHAR*)mlt_calloc(MAX_PATH, sizeof(PATH_CHAR), "Strings");

    PATH_STRNCPY(f, TO_PATH_STR("MiltonPersist.mlt"), MAX_PATH);
    platform_fname_at_config(f, MAX_PATH);
    milton_set_canvas_file_(milton, f, true);
    milton->flags |= MiltonStateFlags_DEFAULT_CANVAS;
}

static i32
milton_get_brush_radius_for_enum(Milton const* milton, int brush_enum)
{
    i32 brush_size = milton->brush_sizes[brush_enum];
    if ( brush_size <= 0 ) {
        brush_size = 1;
    }
    return brush_size;
}

i32
milton_get_brush_radius(Milton const* milton)
{
    i32 radius = milton_get_brush_radius_for_enum(milton, milton_get_brush_enum(milton));
    return radius;
}

void
milton_set_brush_size_for_enum(Milton* milton, i32 size, int brush_idx)
{
    if ( current_mode_is_for_drawing(milton) ) {
        if ( *pointer_to_brush_size(milton) != size ) {
            milton->render_settings.brush_resize_pending = true;
            milton->render_settings.brush_resize_changed_at = SDL_GetTicks();
        }
        (*pointer_to_brush_size(milton)) = size;
        milton_update_brushes(milton);
    }
}

void
milton_set_brush_size(Milton* milton, i32 size)
{
    milton_set_brush_size_for_enum(milton, size, milton_get_brush_enum(milton));
}


// For keyboard shortcut.
void
milton_increase_brush_size(Milton* milton)
{
    if ( current_mode_is_for_drawing(milton) ) {
        i32 brush_size = milton_get_brush_radius(milton);
        if ( brush_size < MILTON_MAX_BRUSH_SIZE && brush_size > 0 ) {
            milton_set_brush_size(milton, brush_size + 1);
        }
        milton_update_brushes(milton);
    }
}

// For keyboard shortcut.
void
milton_decrease_brush_size(Milton* milton)
{
    if ( current_mode_is_for_drawing(milton) ) {
        i32 brush_size = milton_get_brush_radius(milton);
        if ( brush_size > 1 ) {
            milton_set_brush_size(milton, brush_size - 1);
        }
        milton_update_brushes(milton);
    }
}

void
milton_set_brush_alpha(Milton* milton, float alpha)
{
    int brush_enum = milton_get_brush_enum(milton);

    milton->brushes[brush_enum].alpha = alpha;
    milton->brushes[brush_enum].pressure_opacity_min = min(alpha, milton->brushes[brush_enum].pressure_opacity_min);
    milton_update_brushes(milton);
}

float
milton_get_brush_alpha(Milton const* milton)
{
    int brush_enum = milton_get_brush_enum(milton);
    const float alpha = milton->brushes[brush_enum].alpha;
    return alpha;
}

void
settings_init(MiltonSettings* s)
{
    s->background_color = v3f{1,1,1};
    s->peek_out_increment = DEFAULT_PEEK_OUT_INCREMENT_LOG;
    s->pressure_smoothing = 0.35f;
    s->pressure_min = 0.01f;
    s->position_smoothing = 0.5f;
    s->brush_scrub_speed = 0.5f;
    s->zoom_drag_speed = 0.005f;
    s->rotate_key = 'w';
    s->hardness_min_percent = 75.0f;
    s->light_theme = 0;
    s->picker_triangle_rotates = 0;
    s->brush_scrub_trigger = 2;
    pressure_curve_reset(s);
    s->show_perf_stats = 1;
    s->eraser_cut = 0;
    s->auto_cleanup_erased = 0;
    s->preserve_opacity = 0;
    s->max_fps = 0;
    s->vsync_off = 0;
    s->lasso_whole = 0;
    s->navigation_cache_mb = 512;
    s->default_zoom_level = 2.0f;
    s->fill_opacity = 1.0f;
    s->fill_preserve_opacity = 0;
    s->blur_continuous = 0;
    s->blur_continuous_rate = 4.0f;
    s->blur_opacity_smoothing = 0;
    s->brush_resize_by_distance = 1;
    s->perspective_gradient_transparency = 0.125f;
}

void
pressure_curve_reset(MiltonSettings* s)
{
    s->pressure_curve_count = 2;
    s->pressure_curve_x[0] = 0; s->pressure_curve_y[0] = 0;
    s->pressure_curve_x[1] = 1; s->pressure_curve_y[1] = 1;
}

// Smooth monotone cubic (Fritsch-Carlson) through the control points, so the curve never overshoots.
float
pressure_curve_eval(const MiltonSettings* s, float x)
{
    int n = s->pressure_curve_count;
    if ( n < 2 || n > PRESSURE_CURVE_MAX ) { return x; }
    const float* px = s->pressure_curve_x;
    const float* py = s->pressure_curve_y;
    if ( x <= px[0] ) { return py[0]; }
    if ( x >= px[n-1] ) { return py[n-1]; }

    float delta[PRESSURE_CURVE_MAX];
    float m[PRESSURE_CURVE_MAX];
    for ( int i = 0; i < n-1; ++i ) {
        float h = px[i+1] - px[i];
        delta[i] = h > 1e-6f ? (py[i+1] - py[i]) / h : 0.0f;
    }
    m[0] = delta[0];
    m[n-1] = delta[n-2];
    for ( int i = 1; i < n-1; ++i ) {
        m[i] = (delta[i-1] * delta[i] <= 0.0f) ? 0.0f : 0.5f * (delta[i-1] + delta[i]);
    }
    for ( int i = 0; i < n-1; ++i ) {
        if ( delta[i] == 0.0f ) { m[i] = 0; m[i+1] = 0; continue; }
        float a = m[i] / delta[i];
        float b = m[i+1] / delta[i];
        float r = a*a + b*b;
        if ( r > 9.0f ) {
            float t = 3.0f / sqrtf(r);
            m[i] = t * a * delta[i];
            m[i+1] = t * b * delta[i];
        }
    }

    int k = 0;
    while ( k < n-2 && x > px[k+1] ) { ++k; }
    float h = px[k+1] - px[k];
    float t = (x - px[k]) / h;
    float t2 = t*t, t3 = t2*t;
    float y = (2*t3 - 3*t2 + 1) * py[k] + (t3 - 2*t2 + t) * h * m[k]
            + (-2*t3 + 3*t2) * py[k+1] + (t3 - t2) * h * m[k+1];
    return clamp(y, 0.0f, 1.0f);
}

int milton_save_thread(void* state_);  // forward

void
reset_working_stroke(Milton* milton)
{
    milton->working_stroke.group_id = 0;
    milton->working_stroke.num_points = 0;
    milton->working_stroke.angles = NULL;
    milton->working_stroke.mask = NULL;
    if ( milton->gui ) {
        milton->gui->perspective_snap_pending = false;
        milton->gui->perspective_snap_active = false;
        milton->gui->perspective_snap_vertical = false;
    }
    gpu_reset_stroke(milton->renderer, milton->working_stroke.render_handle);
    milton->working_stroke.bounding_rect = rect_without_size();
}


void
milton_init(Milton* milton, i32 width, i32 height, f32 ui_scale, PATH_CHAR* file_to_open, MiltonInitFlags init_flags)
{
    b32 init_graphics = !(init_flags & MiltonInit_FOR_TEST);
    b32 read_from_disk = !(init_flags & MiltonInit_FOR_TEST);

    init_localization();

    milton->canvas = arena_bootstrap(CanvasState, arena, 1024*1024);
    milton->working_stroke.points    = arena_alloc_array(&milton->root_arena, STROKE_MAX_POINTS, v2l);
    milton->working_stroke.pressures = arena_alloc_array(&milton->root_arena, STROKE_MAX_POINTS, f32);
    milton->working_angles = arena_alloc_array(&milton->root_arena, STROKE_MAX_POINTS, f32);
#if STROKE_DEBUG_VIZ
    milton->working_stroke.debug_flags = arena_alloc_array(&milton->root_arena, STROKE_MAX_POINTS, int);
#endif

    reset_working_stroke(milton);

    milton->current_mode = MiltonMode::PEN;

    milton->renderer = gpu_allocate_render_backend(&milton->root_arena);

    milton->smooth_filter = arena_alloc_elem(&milton->root_arena, SmoothFilter);

    if (init_graphics) { milton->gl = arena_alloc_elem(&milton->root_arena, MiltonGLState); }
    milton->gui = arena_alloc_elem(&milton->root_arena, MiltonGui);
    milton->settings = arena_alloc_elem(&milton->root_arena, MiltonSettings);
    milton->eyedropper = arena_alloc_elem(&milton->root_arena, Eyedropper);
    milton->persist = arena_alloc_elem(&milton->root_arena, MiltonPersist);
    milton->drag_brush = arena_alloc_elem(&milton->root_arena, MiltonDragBrush);
    milton->drag_zoom = arena_alloc_elem(&milton->root_arena, MiltonDragZoom);
    milton->transform = arena_alloc_elem(&milton->root_arena, TransformMode);
    milton->selection = selection_create(&milton->root_arena);
    milton->flight_path = arena_alloc_elem(&milton->root_arena, FlightPath);
    milton->flight_video = arena_alloc_elem(&milton->root_arena, FlightVideoExport);
    milton->flight_path->duration = 10.0;
    milton->flight_path->pixels_per_second = 40.0f;
    milton_flight_path_clear_selection(milton);
    milton->flight_path->snap_to_keyframes = false;

    milton->persist->mlt_binary_version = MLT_VERSION_WIDE_BRUSH;
    milton->persist->coordinate_resolution = MLT_RESOLUTION_DEEP;
    milton->persist->target_MB_per_sec = 0.2f;

    gui_init(&milton->root_arena, milton->gui, ui_scale);
    settings_init(milton->settings);

    milton->peek_out = arena_alloc_elem(&milton->root_arena, PeekOut);

    b32 loaded_settings = false;
    if (read_from_disk) {
        loaded_settings = milton_settings_load(milton->settings);
    }

    if (!loaded_settings) {
        set_default_bindings(&milton->settings->bindings);
        milton_settings_save(milton->settings);
    }
    if ( milton->settings->ffmpeg_path[0] ) {
        milton->flight_video->ffmpeg_verified = platform_ffmpeg_verify(
            milton->settings->ffmpeg_path, milton->flight_video->ffmpeg_version,
            sizeof(milton->flight_video->ffmpeg_version));
        if ( milton->flight_video->ffmpeg_verified ) {
            milton->flight_video->resolution = FlightVideoResolution_1080P;
            milton->flight_video->fps_index = 1;
            milton->flight_video->quality_index = 1;
        }
    }
    if (!milton->settings->shift_drag_unbound_migrated) {
        Binding* bs = &milton->settings->bindings.bindings[Action_DRAG_BRUSH_SIZE];
        Binding* br = &milton->settings->bindings.bindings[ActionRelease_DRAG_BRUSH_SIZE];
        const ModifierFlags unreachable = (ModifierFlags)(Modifier_CTRL | Modifier_ALT | Modifier_SHIFT | Modifier_WIN);
        if ( bs->modifiers == Modifier_SHIFT ) { bs->modifiers = unreachable; }
        if ( br->modifiers == Modifier_SHIFT ) { br->modifiers = unreachable; }
        milton->settings->shift_drag_unbound_migrated = 1;
    }
    if (!milton->settings->unbound_prims_migrated) {
        Binding* rect = &milton->settings->bindings.bindings[Action_MODE_PRIMITIVE_RECTANGLE];
        Binding* grid = &milton->settings->bindings.bindings[Action_MODE_PRIMITIVE_GRID];
        if ( rect->bound_key == 'r' && rect->modifiers == Modifier_NONE ) { rect->bound_key = Binding::UNBOUND; }
        if ( grid->bound_key == 'g' && grid->modifiers == Modifier_NONE ) { grid->bound_key = Binding::UNBOUND; }
        milton->settings->unbound_prims_migrated = 1;
    }

    milton->view = arena_alloc_elem(&milton->root_arena, CanvasView);

    init_view(milton->view, milton->settings->background_color, width, height, milton_initial_scale(milton));
    gui_anchor_picker_top_right(milton->gui, width);
    if (init_graphics) { gpu_init(milton->renderer, milton->view, &milton->gui->picker); }

    if (init_graphics) { gpu_update_background(milton->renderer, milton->view->background_color); }

    { // Get/Set Milton Canvas (.mlt) file
        if ( file_to_open == NULL ) {
            PATH_CHAR* last_fname = milton_get_last_canvas_fname();

            if ( last_fname != NULL ) {
                milton_set_canvas_file(milton, last_fname);
            } else {
                milton_set_default_canvas_file(milton);
            }
        }
        else {
            milton_set_canvas_file(milton, file_to_open);
        }
    }

    // Set default brush.
    {
        for ( int i = 0; i < BrushEnum_COUNT; ++i ) {

            milton->brushes[i].alpha = 1.0f;
            milton->brushes[i] = default_brush();
            milton->brushes[i].alpha = 1.0f;
            milton->brushes[i].hardness = k_max_hardness;

            switch ( i ) {
            case BrushEnum_PEN: {
                milton->brush_sizes[i] = 30;
            } break;
            case BrushEnum_ERASER: {
                milton->brush_sizes[i] = 40;
            } break;
            case BrushEnum_BLUR: {
                milton->brush_sizes[i] = 40;
                milton->brushes[i].alpha = 0.5f;
                milton->brushes[i].pressure_size = 0;
                milton->brushes[i].hardness = 8.0f;
            } break;
            case BrushEnum_PRIMITIVE: {
                milton->brush_sizes[i] = 10;
            } break;
            case BrushEnum_NOBRUSH: { {
                milton->brush_sizes[i] = 1;
            } } break;
            default: {
                INVALID_CODE_PATH;
            } break;
            }
            mlt_assert(milton->brush_sizes[i] > 0 && milton->brush_sizes[i] <= MILTON_MAX_BRUSH_SIZE);
        }
    }

    // Set default grid sizes
    {
      milton->grid_rows = 4;
      milton->grid_columns = 4;
    }

    milton->persist->last_save_time = {};
    // Note: This will fill out uninitialized data like default layers.
    if (read_from_disk) { milton_load(milton); }

    milton_validate(milton);

    // Enable brush smoothing by default
    if ( !milton_brush_smoothing_enabled(milton) ) {
        milton_toggle_brush_smoothing(milton);
    }

    // Default mode GUI visibility
    milton->mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = true;

#if MILTON_ENABLE_PROFILING
    milton->viz_window_visible = false;  // hidden by default
#endif

    milton->flags |= MiltonStateFlags_RUNNING;

#if MILTON_ENABLE_PROFILING
    profiler_init();
#endif

#if MILTON_SAVE_ASYNC
    milton->save_mutex = SDL_CreateMutex();
    milton->save_cond = SDL_CreateCond();
    milton->save_thread = SDL_CreateThread(milton_save_thread, "Save thread", (void*)milton);
#endif
}

void
upload_gui(Milton* milton)
{
    if (milton->gl)
    {
        gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
        gpu_resize(milton->renderer, milton->view);
        gpu_update_picker(milton->renderer, &milton->gui->picker);
    }
}

void
milton_resize_and_pan(Milton* milton, v2l pan_delta, v2i new_screen_size)
{
    if ( milton->max_width <= new_screen_size.w ) {
        milton->max_width = new_screen_size.w + 256;
    }
    if ( milton->max_height <= new_screen_size.h ) {
        milton->max_height = new_screen_size.h + 256;
    }

    if ( new_screen_size.w < milton->max_width && new_screen_size.h < milton->max_height ) {
        bool resized = milton->view->screen_size != new_screen_size;
        milton->view->screen_size = new_screen_size;
        gui_anchor_picker_top_right(milton->gui, new_screen_size.w);

        f32 x = milton->view->flipped ? -(f32)pan_delta.x : (f32)pan_delta.x;
        f32 y = pan_delta.y;

        f32 cos_angle = cosf(milton->view->angle);
        f32 sin_angle = sinf(milton->view->angle);

        v2f deltaf = v2f{x * cos_angle - y * sin_angle, y * cos_angle + x * sin_angle };
        double dx = -trunc((double)deltaf.x) * (double)milton->view->scale;
        double dy = -trunc((double)deltaf.y) * (double)milton->view->scale;
        v2l pan_center;
        const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
        if ( milton->view->scale > 0 && milton->view->scale <= INT32_MAX
             && fabs(dx) <= limit && fabs(dy) <= limit
             && canvas_add_integral_offset(milton->view->pan_center.x, dx, &pan_center.x)
             && canvas_add_integral_offset(milton->view->pan_center.y, dy, &pan_center.y) ) {
            milton->view->pan_center = pan_center;
        } else {
            milton_warn_navigation_limit(milton);
        }

        if ( resized ) { upload_gui(milton); }
        else if ( milton->gl ) { gpu_update_canvas(milton->renderer, milton->canvas, milton->view); }
    } else {
        milton_die_gracefully("Fatal error. Screen size is more than Milton can handle.");
    }
}

void
milton_reset_canvas(Milton* milton)
{
    if ( milton->flight_video ) { milton_flight_video_cancel(milton); }
    CanvasState* canvas = milton->canvas;

    gpu_free_strokes(milton->renderer, milton->canvas);
    milton->persist->mlt_binary_version = MLT_VERSION_WIDE_BRUSH;
    milton->persist->coordinate_resolution = MLT_RESOLUTION_DEEP;
    milton->persist->last_save_time = {};
    for ( int i = 0; i < BrushEnum_COUNT; ++i ) { milton->brush_ref_size[i] = 0; }

    selection_reset(milton);

    // Clear history
    release(&canvas->history);
    release(&canvas->redo_stack);
    release(&canvas->background_changes);
    release(&canvas->bookmarks);
    release(&canvas->flight_path);
    release(&canvas->perspective_guides);
    for ( i64 i = 0; i < canvas->masks.count; ++i ) { stroke_mask_free(canvas->masks.data[i]); }
    release(&canvas->masks);
    release(&canvas->stroke_graveyard);

    size_t size = canvas->arena.min_block_size;
    arena_free(&canvas->arena);  // Note: This destroys the canvas
    milton->canvas = arena_bootstrap(CanvasState, arena, size);
    milton->canvas->perspective.upward_bias = 0.5f;
    milton->canvas->perspective.snap_sample_index = 1;
    milton->canvas->perspective.horizontal_scalar = 0.0f;
    milton->canvas->perspective.vertical_scalar = 0.0f;
    *milton->flight_path = {};
    milton->flight_path->duration = 10.0;
    milton->flight_path->pixels_per_second = 40.0f;
    milton->flight_path->selected_keyframe = -1;
    milton->flight_path->snap_to_keyframes = false;

    mlt_assert(milton->canvas->history.count == 0);
    milton->gui->perspective_dragging = -1;
    milton->gui->perspective_dragging_fixture = false;
    milton->gui->perspective_snap_pending = false;
    milton->gui->perspective_snap_active = false;
    milton->gui->perspective_snap_vertical = false;
}

void
milton_reset_canvas_and_set_default(Milton* milton)
{
    milton->flags &= ~MiltonStateFlags_AUTOSAVE_BLOCKED;
    milton_reset_canvas(milton);

    // New Root
    milton_new_layer(milton);

    // New View
    init_view(milton->view,
        milton->settings->background_color,
        milton->view->screen_size.x,
        milton->view->screen_size.y,
        milton_initial_scale(milton));
    milton->view->background_color = milton->settings->background_color;
    gpu_update_background(milton->renderer, milton->view->background_color);

    // Reset color buttons
    for ( ColorButton* b = milton->gui->picker.color_buttons; b!=NULL; b=b->next ) {
        b->rgba = {};
    }

    // gui init
    {
        MiltonGui* gui = milton->gui;
        gui->picker.data.hsv = { 0.0f, 1.0f, 0.7f };
        gui->visible = true;

        picker_init(&gui->picker);

        gui->preview_pos      = v2i{-1, -1};
        gui->preview_pos_prev = v2i{-1, -1};

        exporter_init(&gui->exporter);
    }

    milton_update_brushes(milton);

    milton_set_default_canvas_file(milton);
    upload_gui(milton);
}

static void
push_mode(Milton* milton, MiltonMode mode)
{
    if (milton->n_mode_stack < MODE_STACK_MAX) {
        milton->mode_stack[ milton->n_mode_stack++ ] = mode;
    }
}

static MiltonMode
pop_mode(Milton* milton)
{
    MiltonMode result = MiltonMode::PEN;
    if (milton->n_mode_stack) {
        result = milton->mode_stack[ --milton->n_mode_stack ];
    }
    return result;
}

MiltonMode
milton_leave_mode(Milton* milton)
{
    if (milton->current_mode == MiltonMode::EYEDROPPER) {
        eyedropper_deinit(milton->eyedropper);
        if ( milton->platform && milton->platform->cursor_eyedropper
             && SDL_GetCursor() == milton->platform->cursor_eyedropper ) {
            SDL_SetCursor(milton->platform->cursor_pick);
        }
    }
    MiltonMode leaving = milton->current_mode;
    milton->current_mode = pop_mode(milton);
    return leaving;
}

void
milton_enter_mode(Milton* milton, MiltonMode mode)
{
    if ( mode != milton->current_mode ) {
        if (mode == MiltonMode::EYEDROPPER) {
            eyedropper_init(milton);
        }
        push_mode(milton, milton->current_mode);
        milton->current_mode = mode;

        if (is_user_drawing(milton)) {
            milton->flags |= MiltonStateFlags_FINISH_CURRENT_STROKE;
        }
    }
}

void
milton_try_quit(Milton* milton)
{
    milton->flags &= ~MiltonStateFlags_RUNNING;
}

void
milton_save_postlude(Milton* milton)
{
    MiltonPersist* p = milton->persist;
    p->last_save_time = platform_get_walltime();
    p->last_save_stroke_count = layer::count_strokes(milton->canvas->root_layer);

    milton->flags &= ~MiltonStateFlags_LAST_SAVE_FAILED;
}

#if MILTON_SAVE_ASYNC
void
trigger_async_save(Milton* milton)
{
    SDL_LockMutex(milton->save_mutex);
    {
        milton->save_flag = SaveEnum_SAVE_REQUESTED;
    }
    SDL_UnlockMutex(milton->save_mutex);
}

void
milton_kill_save_thread(Milton* milton)
{
    SDL_LockMutex(milton->save_mutex);
    milton->save_flag = SaveEnum_KILL;
    SDL_UnlockMutex(milton->save_mutex);

    // Do a save tick.
    SDL_LockMutex(milton->save_mutex);
    SDL_CondSignal(milton->save_cond);
    SDL_UnlockMutex(milton->save_mutex);

    SDL_WaitThread(milton->save_thread, NULL);
}

int
milton_save_thread(void* state_)
{
    Milton* milton = (Milton*)state_;
    MiltonPersist* p = milton->persist;

    b32 running = true;
    float time_to_wait_s = 0.0f;
    u64 wait_begin_us = perf_counter();

    while ( running ) {
        bool do_save = false;
        SDL_LockMutex(milton->save_mutex);

        SDL_CondWait(milton->save_cond, milton->save_mutex); // Wait for a frame tick.

        if ( milton->save_flag == SaveEnum_KILL ) {
            running = false;
        }
        else {
            float time_waited_s = perf_count_to_sec(perf_counter() - wait_begin_us);
            if (time_waited_s <= time_to_wait_s) {
                time_to_wait_s -= time_waited_s;
            }
            else {
                if ( milton->save_flag == SaveEnum_SAVE_REQUESTED ) {
                    do_save = true;
                    milton->save_flag = SaveEnum_WAITING;
                }
            }
            wait_begin_us = perf_counter();
        }
        SDL_UnlockMutex(milton->save_mutex);

        if ( do_save ) {
            // Wait. Either one frame, or the time to stay below bandwidth.
            u64 begin_us = perf_counter();
            u64 bytes_written = milton_save(milton);
            u64 duration_us = perf_counter() - begin_us;

            // Sleep, if necessary.
            float duration_s = duration_us / 1000000.0f;

            float MB_written = bytes_written / (1024.0f * 1024.0f);
            float MB_per_sec = MB_written / duration_s;

            if (MB_per_sec > p->target_MB_per_sec) {
                time_to_wait_s = MB_written / p->target_MB_per_sec - duration_s;
                wait_begin_us = perf_counter();
            }
        }
    }
    return 0;
}
#endif

void
milton_new_layer(Milton* milton)
{
    CanvasState* canvas = milton->canvas;
    i32 id = canvas->layer_guid++;
    milton_log("Increased guid to %d\n", canvas->layer_guid);
    milton_new_layer_with_id(milton, id);
}

void
milton_new_layer_with_id(Milton* milton, i32 new_id)
{
    CanvasState* canvas = milton->canvas;
    Layer* layer = arena_alloc_elem(&canvas->arena, Layer);
    {
        layer->id = new_id;
        layer->flags = LayerFlags_VISIBLE;
        layer->strokes.arena = &canvas->arena;
        layer->alpha = 1.0f;
        strokelist_init_bucket(&layer->strokes.root);
    }
    snprintf(layer->name, MAX_LAYER_NAME_LEN, "Layer %d", layer->id);

    if ( canvas->root_layer != NULL ) {
        Layer* top = layer::get_topmost(canvas->root_layer);
        top->next = layer;
        layer->prev = top;
        milton_set_working_layer(milton, top->next);
    } else {
        canvas->root_layer = layer;
        milton_set_working_layer(milton, layer);
    }
}

void
milton_set_working_layer(Milton* milton, Layer* layer)
{
    milton->canvas->working_layer = layer;
    milton->view->working_layer_id = layer->id;
}

void
milton_delete_working_layer(Milton* milton)
{
    Layer* layer = milton->canvas->working_layer;
    if ( layer->next || layer->prev ) {
        if (layer->next) layer->next->prev = layer->prev;
        if (layer->prev) layer->prev->next = layer->next;

        Layer* wl = NULL;
        if (layer->next) wl = layer->next;
        else wl = layer->prev;
        milton_set_working_layer(milton, wl);
    }
    if ( layer == milton->canvas->root_layer ) {
        milton->canvas->root_layer = milton->canvas->working_layer;
    }
}

b32
milton_brush_smoothing_enabled(Milton* milton)
{
    b32 enabled = (milton->flags & MiltonStateFlags_BRUSH_SMOOTHING);
    return enabled;
}

void
milton_toggle_brush_smoothing(Milton* milton)
{
    if ( milton_brush_smoothing_enabled(milton) ) {
        milton->flags &= ~MiltonStateFlags_BRUSH_SMOOTHING;
    } else {
        milton->flags |= MiltonStateFlags_BRUSH_SMOOTHING;
    }
}

static void
milton_validate(Milton* milton)
{
    // Make sure that the history reflects the strokes that exist
    i64 num_layers=0;
    for ( Layer* l = milton->canvas->root_layer; l != NULL; l = l->next ) {
        ++num_layers;
    }
    i32* layer_ids = (i32*)mlt_calloc((size_t)num_layers, sizeof(i32), "Validate");
    i64 i = 0;
    for ( Layer* l = milton->canvas->root_layer; l != NULL; l = l->next ) {
        layer_ids[i] = l->id;
        ++i;
    }

    i64 history_count = 0;
    bool has_background_history = false;
    for ( i64 hi = 0; hi < milton->canvas->history.count; ++hi ) {
        if ( milton->canvas->history.data[hi].type == HistoryElement_BACKGROUND_COLOR ) {
            has_background_history = true;
        }
        if ( milton->canvas->history.data[hi].type != HistoryElement_STROKE_ADD
             && milton->canvas->history.data[hi].type != HistoryElement_STROKE_ADD_JOINED ) { continue; }
        i32 id = milton->canvas->history.data[hi].layer_id;
        for ( i64 li = 0; li < num_layers; ++li ) {
            if ( id == layer_ids[li] ) {
                ++history_count;
            }
        }
    }

    i64 stroke_count = layer::count_strokes(milton->canvas->root_layer);
    // Operations such as Merge Down intentionally clear old stroke history.
    // Do not discard subsequent background edits or invent older undo steps.
    if ( history_count != stroke_count && !has_background_history ) {
        milton_log("WARNING: Recreating history. File says History: %d(max %d) Actual strokes: %d\n",
                   history_count, milton->canvas->history.count,
                   stroke_count);
        reset(&milton->canvas->history);
        i32 id = 0;
        for ( Layer *l = milton->canvas->root_layer;
              l != NULL;
              l = l->next ) {
            for ( i64 si = 0; si < l->strokes.count; ++si ) {
                Stroke* s = get(&l->strokes, si);
                HistoryElement he = { HistoryElement_STROKE_ADD, s->layer_id };
                push(&milton->canvas->history, he);
            }
        }
    }

    mlt_free(layer_ids, "Validate");
}


// Copy points from in_stroke to out_stroke, but do interpolation to smooth it out.
static void
copy_stroke(Arena* arena, CanvasView* view, Stroke* in_stroke, Stroke* out_stroke)
{
    i32 num_points = in_stroke->num_points;
    // Shallow copy
    *out_stroke = *in_stroke;

    // Deep copy
    out_stroke->points    = arena_alloc_array(arena, num_points, v2l);
    out_stroke->pressures = arena_alloc_array(arena, num_points, f32);

    memcpy(out_stroke->points, in_stroke->points, num_points * sizeof(v2l));
    memcpy(out_stroke->pressures, in_stroke->pressures, num_points * sizeof(f32));
    if ( in_stroke->angles ) {
        out_stroke->angles = arena_alloc_array(arena, num_points, f32);
        memcpy(out_stroke->angles, in_stroke->angles, num_points * sizeof(f32));
    }

#if STROKE_DEBUG_VIZ
    out_stroke->debug_flags = arena_alloc_array(arena, num_points * sizeof(int), int);
    memcpy(out_stroke->debug_flags, in_stroke->debug_flags, num_points*sizeof(int));
#endif

    out_stroke->render_handle = 0;
}

// Commits a one-point blur stroke at the working stroke's tip. Undo removes it with the rest of the stroke.
static void
blur_push_repeat(Milton* milton)
{
    Stroke* ws = &milton->working_stroke;
    CanvasState* canvas = milton->canvas;
    i32 last = ws->num_points - 1;
    Stroke tip = *ws;
    tip.points = ws->points + last;
    tip.pressures = ws->pressures + last;
    tip.angles = ws->angles ? ws->angles + last : NULL;
    tip.num_points = 1;

    Stroke repeat = {};
    copy_stroke(&canvas->arena, milton->view, &tip, &repeat);
    repeat.layer_id = milton->view->working_layer_id;
    repeat.bounding_rect = bounding_box_for_stroke(&repeat);
    repeat.id = canvas->stroke_id_count++;
    layer::layer_push_stroke(canvas->working_layer, repeat);

    if ( milton->blur_repeat_count == 0 ) { clear_stroke_redo(milton); }
    HistoryElement h = { milton->blur_repeat_count > 0 ? HistoryElement_STROKE_ADD_JOINED : HistoryElement_STROKE_ADD,
                         canvas->working_layer->id };
    push(&canvas->history, h);
    ++milton->blur_repeat_count;
    milton->render_settings.do_full_redraw = true;
}

// Continuous blur: each interval the tip stays within half a radius, blur that spot once more.
static void
blur_continuous_tick(Milton* milton, u32 now_ms)
{
    Stroke* ws = &milton->working_stroke;
    if ( !milton->settings->blur_continuous || milton->current_mode != MiltonMode::BLUR
         || ws->num_points == 0
         || !(ws->flags & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH))
         || (ws->flags & StrokeFlag_CUT) ) {
        milton->blur_repeat_due_ms = 0;
        return;
    }
    float rate = milton->settings->blur_continuous_rate;
    if ( !(rate >= 1.0f) ) { rate = 1.0f; }
    if ( rate > 30.0f ) { rate = 30.0f; }
    u32 period = (u32)(1000.0f / rate);
    v2l tip = ws->points[ws->num_points - 1];
    if ( milton->blur_repeat_due_ms == 0 ) {
        milton->blur_repeat_due_ms = max(now_ms + period, (u32)1);
        milton->blur_repeat_anchor = tip;
    }
    else if ( (i32)(now_ms - milton->blur_repeat_due_ms) >= 0 ) {
        double dx = canvas_coordinate_difference(tip.x, milton->blur_repeat_anchor.x);
        double dy = canvas_coordinate_difference(tip.y, milton->blur_repeat_anchor.y);
        double reach = 0.5 * (double)ws->brush.radius;
        if ( dx*dx + dy*dy <= reach*reach ) {
            blur_push_repeat(milton);
        }
        milton->blur_repeat_anchor = tip;
        milton->blur_repeat_due_ms = max(now_ms + period, (u32)1);
    }
    if ( milton->platform ) {
        // Keep ticking while the tip is held still and no input arrives.
        i32 wait = max((i32)(milton->blur_repeat_due_ms - now_ms), 1);
        i32* wake = &milton->platform->wake_after_ms;
        if ( *wake <= 0 || wait < *wake ) { *wake = wait; }
    }
}

static i64
peek_out_target_scale(Milton* milton)
{
    double log_scale = log2(1 + milton->view->scale) / log2(SCALE_FACTOR);
    i64 target = min(pow(SCALE_FACTOR, log_scale + milton->settings->peek_out_increment), (double)milton_max_scale(milton));
    return target;
}

static u64
peek_out_duration_ms(Milton* milton)
{
    u64 duration = milton->settings->peek_out_increment * PEEK_OUT_SPEED;
    return duration;
}

void
peek_out_trigger_start(Milton* milton, int peek_out_flags)
{
    if ( !milton_set_zoom_at_screen_center(milton) ) { return; }
    milton->peek_out->begin_pan = milton->view->pan_center;

    milton->peek_out->low_scale = milton_render_scale(milton);
    milton->peek_out->high_scale = peek_out_target_scale(milton);
    milton->peek_out->peek_out_ended = false;
    milton->peek_out->begin_anim_time = platform_get_walltime();
    milton->peek_out->flags = peek_out_flags;

    if (milton->current_mode != MiltonMode::PEEK_OUT) {
        milton_enter_mode(milton, MiltonMode::PEEK_OUT);
    }
}

void
peek_out_trigger_stop(Milton* milton)
{
    if (milton->current_mode == MiltonMode::PEEK_OUT && !milton->peek_out->peek_out_ended) {
        if ( !milton_set_zoom_at_point(milton, milton->platform->pointer) ) {
            milton->view->pan_center = milton->peek_out->begin_pan;
            milton->view->zoom_center = milton->view->screen_size / 2;
            milton_leave_mode(milton);
            gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
            return;
        }

        i64 scale = milton_render_scale(milton);
        milton->peek_out->high_scale = scale;
        milton->peek_out->low_scale = milton->view->scale;
        milton->peek_out->begin_anim_time = platform_get_walltime();
        milton->peek_out->peek_out_ended = true;
        milton->peek_out->end_pan = milton->view->pan_center;
    }
}

static b32
peek_out_interpolate_pan(v2l from, v2l to, float interp, v2l* result)
{
    double dx = canvas_coordinate_difference(to.x, from.x);
    double dy = canvas_coordinate_difference(to.y, from.y);
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    if ( !(interp >= 0.0f && interp <= 1.0f && fabs(dx) <= limit && fabs(dy) <= limit) ) {
        return false;
    }
    v2l pan;
    if ( !canvas_add_integral_offset(from.x, trunc(dx * interp), &pan.x)
         || !canvas_add_integral_offset(from.y, trunc(dy * interp), &pan.y) ) {
        return false;
    }
    *result = pan;
    return true;
}

static void
peek_out_tick(Milton* milton, MiltonInput const* input)
{
    PeekOut* peek = milton->peek_out;

    if (milton->current_mode == MiltonMode::PEEK_OUT) {

        float interp = peek_out_interpolation(milton);

        if ((peek->flags & PeekOut_CLICK_TO_EXIT) && input->input_count > 0)
        {
            peek_out_trigger_stop(milton);
            if ( milton->current_mode != MiltonMode::PEEK_OUT ) { return; }
        }

        if ( milton->peek_out->peek_out_ended ) {
            v2l pan;
            if ( !peek_out_interpolate_pan(peek->end_pan, peek->begin_pan, interp, &pan) ) {
                milton_warn_navigation_limit(milton);
                milton->view->pan_center = peek->begin_pan;
                milton->view->zoom_center = milton->view->screen_size / 2;
                milton_leave_mode(milton);
                gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
                return;
            }

            milton->view->pan_center = pan;
            milton->view->zoom_center = milton->view->screen_size / 2;
            gpu_update_canvas(milton->renderer, milton->canvas, milton->view);

            if ( difference_in_ms(peek->begin_anim_time, platform_get_walltime()) > peek_out_duration_ms(milton) ) {
                milton_leave_mode(milton);
            }
        }
        gpu_update_scale(milton->renderer, milton_render_scale(milton));

        {
            i32 width = 100;
            i32 height = 50;
            i32 line_width = 2;

            // TODO: Interpolate pan vector
            f32 scale = (f32)milton_render_scale_with_interpolation(milton, interp);

            f32 cx = 2 * milton->platform->pointer.x / (f32)milton->view->screen_size.w - 1;
            f32 cy = (2 * milton->platform->pointer.y / (f32)milton->view->screen_size.h - 1)*-1;
            f32 left = cx - milton->view->scale / scale;
            f32 right = cx + milton->view->scale / scale;
            f32 top = cy - milton->view->scale / scale;
            f32 bottom = cy + milton->view->scale / scale;

            imm_rect(milton->renderer, left, right, top, bottom, line_width);
        }
    }
}

void
drag_brush_size_start(Milton* milton, v2i pointer)
{
    if ( milton->current_mode != MiltonMode::DRAG_BRUSH_SIZE &&
         current_mode_is_for_drawing(milton) ) {
        milton->drag_brush->brush_idx = milton_get_brush_enum(milton);
        i32 size = milton_get_brush_radius(milton);
        milton->drag_brush->start_point = platform_cursor_get_position(milton->platform);
        milton->drag_brush->outline_point = milton->drag_brush->start_point;
        milton->drag_brush->start_size = size;
        milton->drag_brush->by_distance = false;
        milton->drag_brush->distance_engaged = false;
        milton_enter_mode(milton, MiltonMode::DRAG_BRUSH_SIZE);
    }
}

void
drag_brush_size_stop(Milton* milton)
{
    if (milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE) {
        // A distance drag ends where the user dragged to; only the scrub returns the cursor.
        if ( !milton->drag_brush->by_distance ) {
            platform_cursor_set_position(milton->platform, milton->drag_brush->start_point);
        }
        milton_leave_mode(milton);
    }
}

// Distance resize (Paint Tool SAI style): the brush diameter in screen pixels is the distance from
// where the resize began, so the canvas size follows the zoom. Only a tap that never leaves the
// start point keeps the current size; any movement sizes the brush by its distance.
static b32
drag_brush_distance_radius(MiltonDragBrush* drag, v2i cursor, i32* radius)
{
    const f32 dx = (f32)(cursor.x - drag->outline_point.x);
    const f32 dy = (f32)(cursor.y - drag->outline_point.y);
    const f32 distance = sqrtf(dx*dx + dy*dy);
    if ( !drag->distance_engaged && distance <= 0.0f ) { return false; }
    drag->distance_engaged = true;
    *radius = clamp((i32)(distance * 0.5f + 0.5f), 1, MILTON_MAX_BRUSH_SIZE);
    return true;
}

static void
drag_brush_size_tick(Milton* milton, MiltonInput const* input)
{
    MiltonDragBrush* drag = milton->drag_brush;
    if ( drag->by_distance ) {
        i32 radius = 0;
        if ( drag_brush_distance_radius(drag, platform_cursor_get_position(milton->platform), &radius) ) {
            milton_set_brush_size_for_enum(milton, radius, drag->brush_idx);
            milton_update_brushes(milton);
        }
        return;
    }
    f32 drag_factor = milton->settings->brush_scrub_speed;
    i64 mouse_x = platform_cursor_get_position(milton->platform).x;

    f32 new_size = drag->start_size + drag_factor * (mouse_x - drag->start_point.x);
    if ( new_size < 1 )
        new_size = 1;
    if ( new_size > 300 )
        new_size = 300;
    milton_set_brush_size_for_enum(milton, static_cast<i32>(new_size), drag->brush_idx);
    milton_update_brushes(milton);
}

void
drag_zoom_start(Milton* milton, v2i pointer)
{
    if ( milton->current_mode != MiltonMode::DRAG_ZOOM &&
         current_mode_is_for_drawing(milton) ) {
        i64 size = milton->view->scale;
        milton->drag_zoom->start_point = platform_cursor_get_position(milton->platform);
        milton->drag_zoom->start_size = size;
        milton->drag_zoom->new_zoom_center = milton->platform->pointer;
        milton_enter_mode(milton, MiltonMode::DRAG_ZOOM);
        milton->drag_zoom->start_size = milton->view->scale;
    }
}

void
drag_zoom_stop(Milton* milton)
{
    if (milton->current_mode == MiltonMode::DRAG_ZOOM) {
        v2i point = milton->drag_zoom->start_point;
        platform_cursor_set_position(milton->platform, point);
        milton_leave_mode(milton);
    }
}

static void
drag_zoom_tick(Milton* milton, MiltonInput const* input)
{
    MiltonDragZoom* drag = milton->drag_zoom;
    v2i cursor = platform_cursor_get_position(milton->platform);

    // Zoom only while the pointer is held. Otherwise keep re-anchoring to the current state.
    // The first frame of contact also re-anchors, so a stale position never produces a jump.
    static b32 was_down = false;
    b32 first_contact = !was_down;
    was_down = milton->platform->is_pointer_down;
    if ( !milton->platform->is_pointer_down || first_contact ) {
        drag->start_point = cursor;
        drag->start_size = milton->view->scale;
        drag->new_zoom_center = milton->platform->pointer;
        return;
    }

    // Exponential mapping: the same drag distance always changes the zoom by the same factor,
    // regardless of the current zoom level. Dragging right zooms in.
    const f32 zoom_per_pixel = milton->settings->zoom_drag_speed;
    f32 factor = expf(-zoom_per_pixel * (f32)canvas_coordinate_difference(cursor.x, drag->start_point.x));
    f32 scaled = static_cast<f32>(drag->start_size) * factor;
    if ( !(scaled >= 0.0f) ) {
        milton_warn_navigation_limit(milton);
        return;
    }
    i64 min_scale = milton_min_scale(milton);
    i64 max_scale = milton_max_scale(milton);
    i64 new_size = scaled <= (f32)min_scale ? min_scale
                   : scaled >= (f32)max_scale ? max_scale : (i64)scaled;

    i64 previous_scale = milton->view->scale;
    milton->view->scale = new_size;
    if ( !milton_set_zoom_at_point(milton, drag->new_zoom_center) ) {
        milton->view->scale = previous_scale;
    }
}


void
milton_flip_canvas_horizontal(Milton* milton)
{
    milton->view->flipped = !milton->view->flipped;
    if ( !milton_set_zoom_at_screen_center(milton) ) { milton->view->flipped = !milton->view->flipped; }
}

void
milton_reset_rotation(Milton* milton)
{
    f32 previous_angle = milton->view->angle;
    milton->view->angle = 0.0f;
    if ( !milton_set_zoom_at_screen_center(milton) ) { milton->view->angle = previous_angle; }
}

void
milton_reset_zoom(Milton* milton)
{
    CanvasView* view = milton->view;
    CanvasView previous = *view;
    // Anchor at the screen centre first so the zoom keeps the centred canvas point in place.
    if ( !milton_set_zoom_at_screen_center(milton) ) { return; }
    view->scale = milton_initial_scale(milton);
    if ( !milton_set_zoom_at_screen_center(milton) ) {
        *view = previous;
        gpu_update_canvas(milton->renderer, milton->canvas, view);
        return;
    }
    milton_update_brushes(milton);
    milton->render_settings.do_full_redraw = true;
}

void
milton_go_home(Milton* milton)
{
    CanvasView* view = milton->view;
    view->pan_center = {};
    view->zoom_center = view->screen_size / 2;
    view->scale = milton_initial_scale(milton);
    view->angle = 0.0f;
    view->flipped = 0;
    milton_update_brushes(milton);
    gpu_update_canvas(milton->renderer, milton->canvas, view);
    milton->render_settings.do_full_redraw = true;
}

// Distance from c to the interval [lo, hi], without overflowing on distant coordinates.
static double
nearest_interval_distance(i64 lo, i64 hi, i64 c)
{
    if ( c < lo ) { return canvas_coordinate_difference(lo, c); }
    if ( c > hi ) { return canvas_coordinate_difference(c, hi); }
    return 0.0;
}

b32
milton_find_nearest_stroke_point(Milton* milton, v2l centre, v2l* result, i32* layer_id, i32* stroke_id)
{
    double best = INFINITY;
    for ( Layer* layer = milton->canvas->root_layer; layer; layer = layer->next ) {
        if ( !(layer->flags & LayerFlags_VISIBLE) || !(layer->alpha > 0.0f) ) { continue; }
        for ( i64 si = 0; si < layer->strokes.count; ++si ) {
            Stroke* stroke = get(&layer->strokes, si);
            if ( stroke->num_points <= 0 || !stroke->points
                 || (stroke->flags & (StrokeFlag_ERASER | StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH))
                 || !(stroke->brush.alpha > 0.0f) ) {
                continue;
            }
            Rect b = stroke->bounding_rect;
            double bx = nearest_interval_distance(b.left, b.right, centre.x);
            double by = nearest_interval_distance(b.top, b.bottom, centre.y);
            if ( bx * bx + by * by >= best ) { continue; }
            for ( i32 i = 0; i < stroke->num_points; ++i ) {
                v2l a = stroke->points[i];
                v2l e = stroke->points[i + 1 < stroke->num_points ? i + 1 : i];
                // Work relative to the centre so doubles keep full precision nearby.
                double ax = canvas_coordinate_difference(a.x, centre.x);
                double ay = canvas_coordinate_difference(a.y, centre.y);
                double dx = canvas_coordinate_difference(e.x, a.x);
                double dy = canvas_coordinate_difference(e.y, a.y);
                double len2 = dx * dx + dy * dy;
                double t = len2 > 0.0 ? clamp(-(ax * dx + ay * dy) / len2, 0.0, 1.0) : 0.0;
                double px = ax + t * dx;
                double py = ay + t * dy;
                double d2 = px * px + py * py;
                if ( d2 < best ) {
                    best = d2;
                    *result = {a.x + (i64)llround(t * dx), a.y + (i64)llround(t * dy)};
                    if ( layer_id ) { *layer_id = layer->id; }
                    if ( stroke_id ) { *stroke_id = stroke->id; }
                }
            }
        }
    }
    return best < INFINITY;
}

b32
milton_center_on_nearest_stroke(Milton* milton)
{
    CanvasView* view = milton->view;
    v2i screen_centre = view->screen_size / 2;
    v2l centre;
    if ( !try_raster_to_canvas_with_scale(view, v2i_to_v2l(screen_centre), view->scale, &centre) ) {
        return false;
    }
    v2l target;
    i32 layer_id = 0, stroke_id = 0;
    if ( !milton_find_nearest_stroke_point(milton, centre, &target, &layer_id, &stroke_id) ) { return false; }
    view->pan_center = target;
    view->zoom_center = screen_centre;
    gpu_update_canvas(milton->renderer, milton->canvas, view);
    milton->render_settings.do_full_redraw = true;
    milton->gui->nearest_highlight_layer_id = layer_id;
    milton->gui->nearest_highlight_stroke_id = stroke_id;
    milton->gui->nearest_highlight_start_ms = max(SDL_GetTicks(), (u32)1);
    return true;
}

static b32
milton_bookmark_capture(Milton* milton, ViewBookmark* bookmark)
{
    CanvasView* view = milton->view;
    v2l centre;
    if ( !try_raster_to_canvas_with_scale(view, v2i_to_v2l(view->screen_size / 2), view->scale, &centre) ) {
        milton_warn_navigation_limit(milton);
        return false;
    }
    bookmark->center = centre;
    bookmark->scale = view->scale;
    bookmark->angle = view->angle;
    bookmark->flipped = view->flipped ? 1 : 0;
    return true;
}

b32
milton_bookmark_add(Milton* milton)
{
    DArray<ViewBookmark>* bookmarks = &milton->canvas->bookmarks;
    if ( bookmarks->count >= MAX_VIEW_BOOKMARKS ) { return false; }
    ViewBookmark bookmark = {};
    if ( !milton_bookmark_capture(milton, &bookmark) ) { return false; }
    // Name it after the lowest number not already used by a "Bookmark N" entry.
    for ( i64 n = bookmarks->count + 1; ; ++n ) {
        snprintf(bookmark.name, VIEW_BOOKMARK_NAME_LEN, "Bookmark %lld", (long long)n);
        bool used = false;
        for ( i64 i = 0; !used && i < bookmarks->count; ++i ) {
            used = strcmp((*bookmarks)[i].name, bookmark.name) == 0;
        }
        if ( !used ) { break; }
    }
    push(bookmarks, bookmark);
    return true;
}

b32
milton_bookmark_overwrite(Milton* milton, i64 index)
{
    DArray<ViewBookmark>* bookmarks = &milton->canvas->bookmarks;
    if ( index < 0 || index >= bookmarks->count ) { return false; }
    ViewBookmark captured = (*bookmarks)[index];
    if ( !milton_bookmark_capture(milton, &captured) ) { return false; }
    (*bookmarks)[index] = captured;
    return true;
}

void
milton_bookmark_delete(Milton* milton, i64 index)
{
    DArray<ViewBookmark>* bookmarks = &milton->canvas->bookmarks;
    if ( index < 0 || index >= bookmarks->count ) { return; }
    for ( i64 i = index; i + 1 < bookmarks->count; ++i ) {
        (*bookmarks)[i] = (*bookmarks)[i + 1];
    }
    --bookmarks->count;
}

b32
milton_bookmark_go(Milton* milton, i64 index)
{
    DArray<ViewBookmark>* bookmarks = &milton->canvas->bookmarks;
    if ( index < 0 || index >= bookmarks->count ) { return false; }
    const ViewBookmark& bookmark = (*bookmarks)[index];
    CanvasView* view = milton->view;
    view->pan_center = bookmark.center;
    view->zoom_center = view->screen_size / 2;
    view->scale = clamp(bookmark.scale, milton_min_scale(milton), milton_max_scale(milton));
    view->angle = isfinite(bookmark.angle) ? bookmark.angle : 0.0f;
    view->flipped = bookmark.flipped ? 1 : 0;
    milton_update_brushes(milton);
    gpu_update_canvas(milton->renderer, milton->canvas, view);
    milton->render_settings.do_full_redraw = true;
    return true;
}

static f32
flight_path_angle_delta(f32 from, f32 to)
{
    const f32 two_pi = 6.28318530717958647692f;
    f32 delta = fmodf(to - from, two_pi);
    if ( delta > two_pi * 0.5f ) { delta -= two_pi; }
    if ( delta < -two_pi * 0.5f ) { delta += two_pi; }
    return delta;
}

static double
flight_path_position_tangent(const DArray<FlightPathKeyframe>& keyframes, i64 index, bool y_axis)
{
    if ( !keyframes.data[index].flythrough || keyframes.count < 2 ) { return 0.0; }
    const i64 previous = max((i64)0, index - 1);
    const i64 next = min(keyframes.count - 1, index + 1);
    const double dt = keyframes.data[next].time - keyframes.data[previous].time;
    if ( !(dt > 0.0) ) { return 0.0; }
    const i64 a = y_axis ? keyframes.data[previous].center.y : keyframes.data[previous].center.x;
    const i64 b = y_axis ? keyframes.data[next].center.y : keyframes.data[next].center.x;
    return canvas_coordinate_difference(b, a) / dt;
}

static double
flight_path_log_scale_tangent(const DArray<FlightPathKeyframe>& keyframes, i64 index)
{
    if ( !keyframes.data[index].flythrough || keyframes.count < 2 ) { return 0.0; }
    const i64 previous = max((i64)0, index - 1);
    const i64 next = min(keyframes.count - 1, index + 1);
    const double dt = keyframes.data[next].time - keyframes.data[previous].time;
    if ( !(dt > 0.0) ) { return 0.0; }
    return (log(max((i64)1, keyframes.data[next].scale))
            - log(max((i64)1, keyframes.data[previous].scale))) / dt;
}

static double
flight_path_angle_tangent(const DArray<FlightPathKeyframe>& keyframes, i64 index)
{
    if ( !keyframes.data[index].flythrough || keyframes.count < 2 ) { return 0.0; }
    const i64 previous = max((i64)0, index - 1);
    const i64 next = min(keyframes.count - 1, index + 1);
    const double dt = keyframes.data[next].time - keyframes.data[previous].time;
    if ( !(dt > 0.0) ) { return 0.0; }
    const f32 current = keyframes.data[index].angle;
    const double before = current + flight_path_angle_delta(current, keyframes.data[previous].angle);
    const double after = current + flight_path_angle_delta(current, keyframes.data[next].angle);
    return (after - before) / dt;
}

b32
milton_flight_path_sample(Milton const* milton, double time, FlightPathKeyframe* result)
{
    if ( !milton || !milton->canvas ) { return false; }
    const DArray<FlightPathKeyframe>& keyframes = milton->canvas->flight_path;
    if ( !result || keyframes.count == 0 ) { return false; }
    i64 right = 0;
    while ( right < keyframes.count && keyframes.data[right].time < time ) { ++right; }
    if ( right == 0 ) {
        *result = keyframes.data[0];
        return true;
    }
    if ( right == keyframes.count ) {
        *result = keyframes.data[keyframes.count - 1];
        return true;
    }

    const FlightPathKeyframe& a = keyframes.data[right - 1];
    const FlightPathKeyframe& b = keyframes.data[right];
    const double interval = b.time - a.time;
    const double t = interval > 0.0 ? clamp((time - a.time) / interval, 0.0, 1.0) : 0.0;
    if ( b.scene && t < 1.0 ) {
        *result = a;
        result->time = time;
        return true;
    }
    const double t2 = t * t;
    const double t3 = t2 * t;
    const double h00 = 2.0 * t3 - 3.0 * t2 + 1.0;
    const double h10 = t3 - 2.0 * t2 + t;
    const double h01 = -2.0 * t3 + 3.0 * t2;
    const double h11 = t3 - t2;
    const double dt = b.time - a.time;
    result->time = time;
    result->center.x = a.center.x + (i64)llround(
        canvas_coordinate_difference(b.center.x, a.center.x) * h01
        + dt * (flight_path_position_tangent(keyframes, right - 1, false) * h10
                + flight_path_position_tangent(keyframes, right, false) * h11));
    result->center.y = a.center.y + (i64)llround(
        canvas_coordinate_difference(b.center.y, a.center.y) * h01
        + dt * (flight_path_position_tangent(keyframes, right - 1, true) * h10
                + flight_path_position_tangent(keyframes, right, true) * h11));
    const double a_log_scale = log(max((i64)1, a.scale));
    const double b_log_scale = log(max((i64)1, b.scale));
    const double log_scale = h00 * a_log_scale + h01 * b_log_scale
                           + dt * (flight_path_log_scale_tangent(keyframes, right - 1) * h10
                                   + flight_path_log_scale_tangent(keyframes, right) * h11);
    result->scale = (i64)llround(exp(log_scale));
    result->scale = clamp(result->scale, milton_min_scale(milton), milton_max_scale(milton));
    const double b_angle = a.angle + flight_path_angle_delta(a.angle, b.angle);
    result->angle = (f32)(h00 * a.angle + h01 * b_angle
                          + dt * (flight_path_angle_tangent(keyframes, right - 1) * h10
                                  + flight_path_angle_tangent(keyframes, right) * h11));
    result->flipped = t < 0.5 ? a.flipped : b.flipped;
    result->flythrough = t < 0.5 ? a.flythrough : b.flythrough;
    result->scene = t < 0.5 ? a.scene : b.scene;
    return true;
}

static void
milton_flight_path_apply(Milton* milton, const FlightPathKeyframe& keyframe)
{
    CanvasView* view = milton->view;
    view->pan_center = keyframe.center;
    view->zoom_center = view->screen_size / 2;
    view->scale = clamp(keyframe.scale, milton_min_scale(milton), milton_max_scale(milton));
    view->angle = isfinite(keyframe.angle) ? keyframe.angle : 0.0f;
    view->flipped = keyframe.flipped ? 1 : 0;
    milton_update_brushes(milton);
    gpu_update_canvas(milton->renderer, milton->canvas, view);
    milton->render_settings.do_full_redraw = true;
}

void
milton_flight_path_clear_selection(Milton* milton)
{
    FlightPath* path = milton->flight_path;
    memset(path->selected_frames, 0, sizeof(path->selected_frames));
    path->selected_count = 0;
    path->selected_keyframe = -1;
}

void
milton_flight_path_select(Milton* milton, i64 index, b32 additive, b32 toggle)
{
    FlightPath* path = milton->flight_path;
    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    if ( index < 0 || index >= keyframes->count ) {
        if ( !additive ) { milton_flight_path_clear_selection(milton); }
        return;
    }
    if ( !additive ) { milton_flight_path_clear_selection(milton); }
    if ( toggle && path->selected_frames[index] ) {
        path->selected_frames[index] = 0;
        --path->selected_count;
        if ( path->selected_keyframe == index ) {
            path->selected_keyframe = -1;
            for ( i64 i = 0; i < keyframes->count; ++i ) {
                if ( path->selected_frames[i] ) { path->selected_keyframe = (i32)i; break; }
            }
        }
        return;
    }
    if ( !path->selected_frames[index] ) {
        path->selected_frames[index] = 1;
        ++path->selected_count;
    }
    path->selected_keyframe = (i32)index;
}

b32
milton_flight_path_is_selected(Milton const* milton, i64 index)
{
    const FlightPath* path = milton->flight_path;
    return index >= 0 && index < milton->canvas->flight_path.count
           && path->selected_frames[index] != 0;
}

double
milton_flight_path_move_selection(Milton* milton, i64 anchor, double delta, b32 ripple)
{
    FlightPath* path = milton->flight_path;
    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    if ( anchor < 0 || anchor >= keyframes->count ) { return 0.0; }
    double min_delta = -(*keyframes)[anchor].time;
    double max_delta = INFINITY;
    if ( ripple ) {
        if ( anchor > 0 ) {
            min_delta = max(min_delta, (*keyframes)[anchor - 1].time + 0.01 - (*keyframes)[anchor].time);
        }
    } else {
        min_delta = -INFINITY;
        max_delta = INFINITY;
        for ( i64 i = 0; i < keyframes->count; ++i ) {
            if ( !path->selected_frames[i] ) { continue; }
            min_delta = max(min_delta, -(*keyframes)[i].time);
            if ( i > 0 && !path->selected_frames[i - 1] ) {
                min_delta = max(min_delta, (*keyframes)[i - 1].time + 0.01 - (*keyframes)[i].time);
            }
            if ( i + 1 < keyframes->count && !path->selected_frames[i + 1] ) {
                max_delta = min(max_delta, (*keyframes)[i + 1].time - 0.01 - (*keyframes)[i].time);
            }
        }
    }
    const double applied = clamp(delta, min_delta, max_delta);
    if ( ripple ) {
        for ( i64 i = anchor; i < keyframes->count; ++i ) { (*keyframes)[i].time += applied; }
    } else {
        for ( i64 i = 0; i < keyframes->count; ++i ) {
            if ( path->selected_frames[i] ) { (*keyframes)[i].time += applied; }
        }
    }
    path->duration = max(path->duration, (*keyframes)[keyframes->count - 1].time);
    path->playhead = (*keyframes)[anchor].time;
    return applied;
}

b32
milton_flight_path_add_keyframe(Milton* milton)
{
    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    if ( keyframes->count >= MAX_FLIGHT_PATH_KEYFRAMES ) { return false; }

    v2l center;
    CanvasView* view = milton->view;
    if ( !try_raster_to_canvas_with_scale(view, v2i_to_v2l(view->screen_size / 2), view->scale, &center) ) {
        milton_warn_navigation_limit(milton);
        return false;
    }

    FlightPath* path = milton->flight_path;
    double insert_time = path->playhead;
    const i64 selected = path->selected_keyframe;
    if ( selected >= 0 && selected < keyframes->count ) {
        insert_time = selected + 1 < keyframes->count
                    ? ((*keyframes)[selected].time + (*keyframes)[selected + 1].time) * 0.5
                    : (*keyframes)[selected].time + 1.0;
    }
    FlightPathKeyframe keyframe = {insert_time, center, view->scale, view->angle,
                                   view->flipped != 0, false, false};
    i64 insert = 0;
    while ( insert < keyframes->count && (*keyframes)[insert].time < keyframe.time - 0.001 ) { ++insert; }
    if ( insert < keyframes->count && fabs((*keyframes)[insert].time - keyframe.time) <= 0.001 ) {
        milton_flight_path_select(milton, insert, false, false);
        path->playhead = (*keyframes)[insert].time;
        path->playing = false;
        return true;
    } else {
        push(keyframes, keyframe);
        for ( i64 i = keyframes->count - 1; i > insert; --i ) { (*keyframes)[i] = (*keyframes)[i - 1]; }
        (*keyframes)[insert] = keyframe;
        milton_flight_path_select(milton, insert, false, false);
    }

    path->playing = false;
    path->playhead = keyframe.time;
    path->duration = max(path->duration, keyframe.time);
    return true;
}

b32
milton_flight_path_update_keyframe(Milton* milton, i64 index)
{
    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    if ( index < 0 || index >= keyframes->count ) { return false; }

    v2l center;
    CanvasView* view = milton->view;
    if ( !try_raster_to_canvas_with_scale(view, v2i_to_v2l(view->screen_size / 2), view->scale, &center) ) {
        milton_warn_navigation_limit(milton);
        return false;
    }

    FlightPathKeyframe& keyframe = (*keyframes)[index];
    keyframe.center = center;
    keyframe.scale = view->scale;
    keyframe.angle = view->angle;
    keyframe.flipped = view->flipped != 0;
    milton->flight_path->playing = false;
    milton_flight_path_select(milton, index, false, false);
    milton->flight_path->playhead = keyframe.time;
    return true;
}

void
milton_flight_path_delete_keyframe(Milton* milton, i64 index)
{
    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    if ( index < 0 || index >= keyframes->count ) { return; }
    for ( i64 i = index; i + 1 < keyframes->count; ++i ) { (*keyframes)[i] = (*keyframes)[i + 1]; }
    --keyframes->count;
    milton->flight_path->playing = false;
    milton_flight_path_clear_selection(milton);
}

void
milton_flight_path_delete_all(Milton* milton)
{
    reset(&milton->canvas->flight_path);
    FlightPath* path = milton->flight_path;
    path->playing = false;
    path->playhead = 0.0;
    milton_flight_path_clear_selection(milton);
    path->last_preview_ms = 0;
    path->preview_frame_pending = false;
}

void
milton_flight_path_seek(Milton* milton, double time)
{
    FlightPath* path = milton->flight_path;
    path->playhead = clamp(time, 0.0, path->duration);
    FlightPathKeyframe keyframe = {};
    if ( milton_flight_path_sample(milton, path->playhead, &keyframe) ) {
        milton_flight_path_apply(milton, keyframe);
    }
}

static double
flight_path_playback_end(Milton const* milton)
{
    const DArray<FlightPathKeyframe>& keyframes = milton->canvas->flight_path;
    return keyframes.count > 0 ? keyframes.data[keyframes.count - 1].time : 0.0;
}

void
milton_flight_path_play(Milton* milton, b32 loop)
{
    FlightPath* path = milton->flight_path;
    if ( milton->canvas->flight_path.count == 0 ) { return; }
    const double playback_end = flight_path_playback_end(milton);
    if ( !(playback_end > 0.0) ) {
        milton_flight_path_seek(milton, playback_end);
        path->playing = false;
        return;
    }
    if ( path->playhead >= playback_end ) { path->playhead = 0.0; }
    path->loop = loop != 0;
    milton_flight_path_clear_selection(milton);
    path->playing = true;
    path->last_tick_ms = SDL_GetTicks();
    path->last_preview_ms = 0;
}

void
milton_flight_path_stop(Milton* milton)
{
    milton->flight_path->playing = false;
}

void
milton_flight_path_tick(Milton* milton, u32 now)
{
    FlightPath* path = milton->flight_path;
    if ( !path->playing ) {
        path->last_tick_ms = now;
        return;
    }
    const double elapsed = (double)(now - path->last_tick_ms) * 0.001;
    const double playback_end = flight_path_playback_end(milton);
    path->last_tick_ms = now;
    path->playhead += elapsed;
    const bool reached_end = path->playhead >= playback_end;
    if ( reached_end ) {
        if ( path->loop && playback_end > 0.0 ) {
            path->playhead = fmod(path->playhead, playback_end);
        } else {
            path->playhead = playback_end;
            path->playing = false;
        }
    }
    const u32 preview_elapsed = (u32)(now - path->last_preview_ms);
    const bool preview_interval_elapsed = preview_elapsed >= 83;
    const bool renderer_available = !gpu_canvas_rendering(milton->renderer) || preview_elapsed >= 500;
    if ( !path->render_during_playback
         || (preview_interval_elapsed && renderer_available) || reached_end ) {
        milton_flight_path_seek(milton, path->playhead);
        path->last_preview_ms = now;
        path->preview_frame_pending = path->render_during_playback;
    }
    if ( path->playing && milton->platform ) { milton->platform->force_next_frame = true; }
}

void
transform_start(Milton* milton, v2i pointer)
{
    if (milton->current_mode != MiltonMode::TRANSFORM) {
        if ( !milton_set_zoom_at_screen_center(milton) ) { return; }
        milton_enter_mode(milton, MiltonMode::TRANSFORM);
        milton->transform->fsm = TransformModeFSM::START;
    }
}

void
transform_stop(Milton* milton)
{
    if (milton->current_mode == MiltonMode::TRANSFORM) {
        milton_leave_mode(milton);
    }
}

static void
transform_tick(Milton* milton, MiltonInput const* input)
{
    TransformMode* t = milton->transform;

    if (input->input_count > 0) {
        v2f point = v2l_to_v2f(input->points[ input->input_count - 1 ]);
        if (t->fsm == TransformModeFSM::START) {
            t->fsm = TransformModeFSM::ROTATING;
            t->last_point = point;
        }
        else if (t->fsm == TransformModeFSM::ROTATING) {
            // Rotate!
            const v2f center = v2i_to_v2f(milton->view->screen_size / 2);
            const v2f a = point - center;
            const v2f b = t->last_point - center;
            const f32 lena = magnitude(a);
            const f32 lenb = magnitude(b);
            if (lena > 0.0f && lenb > 0.0f) {
                const f32 cos_angle = clamp(DOT(b, a) / (lena * lenb), 0.0f, 1.0f);
                const f32 sign = orientation(center, t->last_point, point) > 0 ? -1.0f : 1.0f;
                // Near the center a tiny motion sweeps a huge angle; damp it inside a minimum radius.
                const f32 min_radius = 120.0f * milton->gui->scale;
                const f32 damp = clamp(min(lena, lenb) / min_radius, 0.0f, 1.0f);
                milton->view->angle += (milton->view->flipped ? -sign : sign) * acosf(cos_angle) * damp;
                t->last_point = point;
                gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
            }
        }
    }
    if (input->flags & MiltonInputFlags_CLICKUP) {
        t->fsm = TransformModeFSM::START;
    }
}

static bool
brush_resize_active(Milton* milton, u32 now)
{
    RenderSettings* settings = &milton->render_settings;
    if ( milton->working_stroke.num_points > 0 ) {
        settings->brush_resize_pending = false;
        return false;
    }
    if ( milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE
         || (milton->gui->flags & MiltonGuiFlags_SHOWING_PREVIEW) ) {
        settings->brush_resize_pending = true;
        settings->brush_resize_changed_at = now;
    }
    if ( settings->brush_resize_pending && (u32)(now - settings->brush_resize_changed_at) < 120 ) {
        return true;
    }
    settings->brush_resize_pending = false;
    return false;
}

static bool
canvas_view_changed(const RenderSettings* settings, const CanvasView& view, i64 scale)
{
    const CanvasView& previous = settings->previous_view;
    return settings->have_previous_view
           && (previous.scale != scale || previous.pan_center != view.pan_center
               || previous.zoom_center != view.zoom_center || previous.angle != view.angle
               || previous.flipped != view.flipped || previous.screen_size != view.screen_size);
}

static bool
canvas_transform_active(Milton const* milton, MiltonInput const* input, i64 scale)
{
    return milton->flight_video->active || milton->flight_path->playing
           || milton->platform->is_panning || milton->platform->is_space_down
           || milton->platform->is_middle_button_down
           || (input->flags & (MiltonInputFlags_PANNING | MiltonInputFlags_TRANSFORM_INPUT)) || input->scale != 0
           || milton->current_mode == MiltonMode::DRAG_ZOOM
           || milton->current_mode == MiltonMode::TRANSFORM
           || milton->current_mode == MiltonMode::PEEK_OUT
           || canvas_view_changed(&milton->render_settings, *milton->view, scale);
}

static bool
block_drawing_for_interaction(Milton* milton, MiltonInput const* input)
{
    bool active = canvas_transform_active(milton, input, milton_render_scale(milton))
                  || milton->current_mode == MiltonMode::EYEDROPPER
                  || input->mode_to_set == MiltonMode::EYEDROPPER;
    bool blocked = active || milton->drawing_interaction_active || milton->drawing_interaction_contact;
    if ( active && (milton->platform->is_pointer_down || input->input_count > 0) ) {
        milton->drawing_interaction_contact = true;
    }
    if ( !active && !milton->platform->is_pointer_down ) {
        milton->drawing_interaction_contact = false;
    }
    milton->drawing_interaction_active = active;
    return blocked;
}

static bool
update_navigation_preview(RenderSettings* settings, const CanvasView& view, i64 scale,
                          bool navigating, bool drawing, u32 now)
{
    bool moved = canvas_view_changed(settings, view, scale);
    bool was_preview = settings->navigation_preview;
    if ( navigating || moved ) { settings->navigation_changed_at = now; }
    settings->navigation_preview = navigating || (!drawing
        && (moved || (was_preview && (u32)(now - settings->navigation_changed_at) < 120)));
    settings->previous_view = view;
    settings->previous_view.scale = scale;
    settings->have_previous_view = true;
    if ( settings->navigation_preview || was_preview ) { settings->do_full_redraw = true; }
    return settings->navigation_preview;
}

static bool
milton_perspective_control_input(Milton* milton, MiltonInput const* input, bool* changed)
{
    *changed = false;
    PerspectiveState* perspective = &milton->canvas->perspective;
    MiltonGui* gui = milton->gui;
    if ( !perspective->enabled || !perspective->initialized
         || (perspective->mode != PerspectiveMode_1_POINT
             && perspective->mode != PerspectiveMode_2_POINT
             && perspective->mode != PerspectiveMode_3_POINT
             && perspective->mode != PerspectiveMode_5_POINT)
         || gui_point_hovers(gui, milton->platform->pointer) ) {
        gui->perspective_dragging = -1;
         gui->perspective_dragging_fixture = false;
        return false;
    }

    const i32 point_count = perspective->mode == PerspectiveMode_3_POINT ? 3
                            : perspective->mode == PerspectiveMode_2_POINT ? 2 : 1;
    const bool radius_handle = perspective->mode == PerspectiveMode_5_POINT;
    if ( gui->perspective_dragging < 0 && !gui->perspective_dragging_fixture ) {
        if ( !input->ctrl_down || !milton->platform->is_pointer_down
             || input->input_count == 0 ) {
            return false;
        }
        gui->perspective_dragging_radius = false;
        gui->perspective_dragging_opposite_radius = false;
        gui->perspective_dragging_fixture = false;
        const v2l pointer = input->points[input->input_count - 1];
        const double radius_hit = max(12.0f, gui->scale * 12.0f);
        double nearest_distance = radius_hit*radius_hit + 1.0;
        for ( i32 i = 0; i < point_count; ++i ) {
            v2l raster = {};
            if ( !try_canvas_to_raster_with_scale(milton->view, perspective->points[i],
                                                 milton->view->scale, &raster) ) {
                continue;
            }
            const double dx = canvas_coordinate_difference(pointer.x, raster.x);
            const double dy = canvas_coordinate_difference(pointer.y, raster.y);
            const double distance = dx*dx + dy*dy;
            if ( distance <= radius_hit*radius_hit && distance < nearest_distance ) {
                nearest_distance = distance;
                gui->perspective_dragging = i;
            }
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT ) {
            v2l center = {}, raster = {};
            if ( perspective_fixture_center(perspective->points[0], perspective->points[1], &center)
                 && try_canvas_to_raster_with_scale(milton->view, center, milton->view->scale,
                                                    &raster) ) {
                const double dx = canvas_coordinate_difference(pointer.x, raster.x);
                const double dy = canvas_coordinate_difference(pointer.y, raster.y);
                const double distance = dx*dx + dy*dy;
                if ( distance <= radius_hit*radius_hit && distance < nearest_distance ) {
                    nearest_distance = distance;
                    gui->perspective_dragging = -1;
                    gui->perspective_dragging_fixture = true;
                }
            }
        }
        if ( radius_handle ) {
            v2l raster = {};
            if ( try_canvas_to_raster_with_scale(milton->view, perspective->five_point_radius,
                                                 milton->view->scale, &raster) ) {
                const double dx = canvas_coordinate_difference(pointer.x, raster.x);
                const double dy = canvas_coordinate_difference(pointer.y, raster.y);
                const double distance = dx*dx + dy*dy;
                if ( distance <= radius_hit*radius_hit && distance < nearest_distance ) {
                    nearest_distance = distance;
                    gui->perspective_dragging = 0;
                    gui->perspective_dragging_radius = true;
                    gui->perspective_dragging_opposite_radius = false;
                }
            }
            v2l center = {}, radius_end = {};
            if ( radius_handle
                 && try_canvas_to_raster_with_scale(milton->view, perspective->points[0],
                                                    milton->view->scale, &center)
                 && try_canvas_to_raster_with_scale(milton->view, perspective->five_point_radius,
                                                    milton->view->scale, &radius_end) ) {
                const v2l opposite = center - (radius_end - center);
                const double dx = canvas_coordinate_difference(pointer.x, opposite.x);
                const double dy = canvas_coordinate_difference(pointer.y, opposite.y);
                const double distance = dx*dx + dy*dy;
                if ( distance <= radius_hit*radius_hit && distance < nearest_distance ) {
                    gui->perspective_dragging = 0;
                    gui->perspective_dragging_radius = true;
                    gui->perspective_dragging_opposite_radius = true;
                }
            }
        }
        if ( gui->perspective_dragging < 0 && !gui->perspective_dragging_fixture ) {
            return false;
        }
        if ( gui->perspective_dragging_fixture
             && !try_raster_to_canvas_with_scale(
                     milton->view, pointer, milton->view->scale,
                     &gui->perspective_drag_fixture_pointer) ) {
            gui->perspective_dragging_fixture = false;
            return false;
        }
    }

    if ( input->input_count > 0 ) {
        v2l point = {};
        if ( try_raster_to_canvas_with_scale(milton->view, input->points[input->input_count - 1],
                                             milton->view->scale, &point) ) {
            if ( gui->perspective_dragging_fixture ) {
                const double dx = canvas_coordinate_difference(
                    point.x, gui->perspective_drag_fixture_pointer.x);
                const double dy = canvas_coordinate_difference(
                    point.y, gui->perspective_drag_fixture_pointer.y);
                v2l translated[3] = {};
                bool translated_ok = true;
                for ( i32 i = 0; i < point_count; ++i ) {
                    translated_ok &= canvas_add_integral_offset(
                                         perspective->points[i].x, dx, &translated[i].x)
                                  && canvas_add_integral_offset(
                                         perspective->points[i].y, dy, &translated[i].y);
                }
                if ( translated_ok ) {
                    for ( i32 i = 0; i < point_count; ++i ) {
                        *changed |= perspective->points[i] != translated[i];
                        perspective->points[i] = translated[i];
                    }
                }
                gui->perspective_drag_fixture_pointer = point;
            } else {
                v2l* dragged = &perspective->points[gui->perspective_dragging];
                if ( gui->perspective_dragging_radius ) {
                    dragged = &perspective->five_point_radius;
                }
                *changed = point != *dragged;
                if ( gui->perspective_dragging_opposite_radius ) {
                    const v2l center = perspective->points[0];
                    const v2l reflected = center - (point - center);
                    *changed = reflected != *dragged;
                    *dragged = reflected;
                } else {
                    if ( perspective->mode == PerspectiveMode_5_POINT
                         && gui->perspective_dragging == 0
                         && !gui->perspective_dragging_radius ) {
                        const v2l delta = point - *dragged;
                        perspective->five_point_radius += delta;
                    }
                    *dragged = point;
                }
            }
        }
    }
    if ( input->flags & (MiltonInputFlags_END_STROKE | MiltonInputFlags_CLICKUP) ) {
        gui->perspective_dragging = -1;
        gui->perspective_dragging_radius = false;
        gui->perspective_dragging_opposite_radius = false;
        gui->perspective_dragging_fixture = false;
    }
    return true;
}

b32
milton_perspective_control_hovered(Milton* milton, v2i point)
{
    PerspectiveState* perspective = &milton->canvas->perspective;
    if ( !perspective->enabled || !perspective->initialized
         || (perspective->mode != PerspectiveMode_1_POINT
             && perspective->mode != PerspectiveMode_2_POINT
             && perspective->mode != PerspectiveMode_3_POINT
             && perspective->mode != PerspectiveMode_5_POINT) ) {
        return false;
    }
    const i32 point_count = perspective->mode == PerspectiveMode_3_POINT ? 3
                            : perspective->mode == PerspectiveMode_2_POINT ? 2 : 1;
    const double radius = max(12.0f, milton->gui->scale * 12.0f);
    for ( i32 i = 0; i < point_count; ++i ) {
        v2l raster = {};
        if ( !try_canvas_to_raster_with_scale(milton->view, perspective->points[i],
                                             milton->view->scale, &raster) ) {
            continue;
        }
        const double dx = canvas_coordinate_difference((i64)point.x, raster.x);
        const double dy = canvas_coordinate_difference((i64)point.y, raster.y);
        if ( dx*dx + dy*dy <= radius*radius ) { return true; }
    }
    if ( perspective->mode == PerspectiveMode_2_POINT
         || perspective->mode == PerspectiveMode_3_POINT ) {
        v2l center = {}, raster = {};
        if ( perspective_fixture_center(perspective->points[0], perspective->points[1], &center)
             && try_canvas_to_raster_with_scale(milton->view, center, milton->view->scale,
                                                &raster) ) {
            const double dx = canvas_coordinate_difference((i64)point.x, raster.x);
            const double dy = canvas_coordinate_difference((i64)point.y, raster.y);
            if ( dx*dx + dy*dy <= radius*radius ) { return true; }
        }
    }
    if ( perspective->mode == PerspectiveMode_5_POINT ) {
        v2l center = {}, radius_end = {};
        if ( try_canvas_to_raster_with_scale(milton->view, perspective->points[0],
                                             milton->view->scale, &center)
             && try_canvas_to_raster_with_scale(milton->view, perspective->five_point_radius,
                                                milton->view->scale, &radius_end) ) {
            const double dx = canvas_coordinate_difference((i64)point.x, radius_end.x);
            const double dy = canvas_coordinate_difference((i64)point.y, radius_end.y);
            if ( dx*dx + dy*dy <= radius*radius ) { return true; }
            const v2l opposite = center - (radius_end - center);
            const double ox = canvas_coordinate_difference((i64)point.x, opposite.x);
            const double oy = canvas_coordinate_difference((i64)point.y, opposite.y);
            if ( ox*ox + oy*oy <= radius*radius ) { return true; }
        }
    }
    return false;
}

void
milton_update_and_render(Milton* milton, MiltonInput const* input)
{
    imm_begin_frame(milton->renderer);

    PROFILE_GRAPH_BEGIN(update);

    b32 end_stroke = (input->flags & MiltonInputFlags_END_STROKE) || (milton->flags & MiltonStateFlags_FINISH_CURRENT_STROKE);

    milton->flags &= ~MiltonStateFlags_FINISH_CURRENT_STROKE;

    milton->render_settings.do_full_redraw = false;

    b32 brush_outline_should_draw = false;
    int render_flags = RenderBackendFlags_NONE;

    b32 draw_custom_rectangle = false;  // Custom rectangle used for new strokes, undo/redo.

    b32 should_save =
            ((input->flags & MiltonInputFlags_OPEN_FILE)) ||
            ((input->flags & MiltonInputFlags_SAVE_FILE)) ||
            ((input->flags & MiltonInputFlags_END_STROKE)) ||
            ((input->flags & MiltonInputFlags_UNDO)) ||
            ((input->flags & MiltonInputFlags_REDO)) ||
            ((input->flags & MiltonInputFlags_BACKGROUND_CHANGED)) ||
            ((input->flags & MiltonInputFlags_BOOKMARKS_CHANGED)) ||
            ((input->flags & MiltonInputFlags_PERSPECTIVE_CHANGED));

    if ( input->flags & MiltonInputFlags_OPEN_FILE ) {
        milton_load(milton);
        upload_gui(milton);
        milton->render_settings.do_full_redraw = true;
    }

    i32 now = (i32)SDL_GetTicks();
    milton_flight_video_tick(milton);
    milton_flight_path_tick(milton, (u32)now);

    // Set GUI visibility
    {
        size_t idx = get_gui_visibility_index(milton);

        milton->gui->visible = milton->mode_gui_visibility[idx];
    }

    if ( input->flags & MiltonInputFlags_FULL_REFRESH ) {
        milton->render_settings.do_full_redraw = true;
    }

    milton_update_brushes(milton);  // Latch canvas-relative reference sizes before any zoom this frame.

    if ( input->scale ) {
        milton->render_settings.do_full_redraw = true;

        f32 scale_factor = SCALE_FACTOR;
        i64 view_scale_limit = milton_max_scale(milton);

        i64 min_scale = milton_min_scale(milton);

        if ( input->scale > 0 && milton->view->scale > min_scale ) {
            // At small scales the ratio alone can round back to the same value, so always step by at least 1.
            i64 next = (i64)(ceil((double)milton->view->scale / scale_factor));
            if ( next >= milton->view->scale ) { next = milton->view->scale - 1; }
            milton->view->scale = max(next, min_scale);
        }
        else if ( input->scale < 0 && milton->view->scale < view_scale_limit ) {
            milton->view->scale = (i64)((double)milton->view->scale * scale_factor) + 1;
        }

        milton_update_brushes(milton);
        gpu_update_scale(milton->renderer, milton->view->scale);
    }
    else if ( (input->flags & MiltonInputFlags_PANNING) ) {
        // If we are *not* zooming and we are panning, we can copy most of the
        // framebuffer
        if ( !(input->pan_delta == v2l{}) ) {
            milton->render_settings.do_full_redraw = true;
        }
    }

    bool perspective_changed = false;
    bool perspective_consumed = milton_perspective_control_input(milton, input, &perspective_changed);
    should_save = should_save || perspective_changed;
    bool drawing_blocked = perspective_consumed || block_drawing_for_interaction(milton, input);
    if ( drawing_blocked && is_user_drawing(milton) ) {
        end_stroke = true;
        should_save = true;
        milton->primitive_fsm = Primitive_WAITING;
    }

    if ( input->mode_to_set != milton->current_mode
         && mode_is_for_drawing(input->mode_to_set)) {
        end_stroke = true;
    }

    { // Undo / Redo
        if ( (input->flags & (MiltonInputFlags_UNDO | MiltonInputFlags_REDO)) ) {
            selection_prepare_history(milton);
        }
        if ( (input->flags & MiltonInputFlags_UNDO) ) {
            // Grab undo elements. They might be from deleted layers, so discard dead results.
            while ( milton->canvas->history.count > 0 ) {
                HistoryElement h = pop(&milton->canvas->history);
                if ( h.type == HistoryElement_SELECTION_OP ) {
                    if ( selection_undo_op(milton) ) {
                        push(&milton->canvas->redo_stack, h);
                        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                        break;
                    }
                    // Selection details are not saved, so entries loaded from a file are dead.
                    continue;
                }
                if ( h.type == HistoryElement_BACKGROUND_COLOR ) {
                    if ( h.layer_id >= 0 && h.layer_id < milton->canvas->background_changes.count ) {
                        milton_set_background_color(milton, milton->canvas->background_changes[h.layer_id].before);
                        push(&milton->canvas->redo_stack, h);
                        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                        milton->render_settings.do_full_redraw = true;
                    } else {
                        milton_log("Invalid background color undo history entry %d\n", h.layer_id);
                    }
                    break;
                }
                Layer* l = layer::get_by_id(milton->canvas->root_layer, h.layer_id);
                // found a thing to undo.
                if ( l ) {
                    if ( l->strokes.count > 0 ) {
                        Stroke* stroke_ptr = peek(&l->strokes);
                        selection_auto_undo(milton, milton->canvas->history.count + 1);
                        Stroke stroke = pop(&l->strokes);
                        push(&milton->canvas->stroke_graveyard, stroke);
                        push(&milton->canvas->redo_stack, h);

                        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                        milton->render_settings.do_full_redraw = true;
                    }
                    // Joined entries go together with the one before them.
                    if ( h.type == HistoryElement_STROKE_ADD_JOINED ) { continue; }
                    break;
                }
            }
        }
        else if ( (input->flags & MiltonInputFlags_REDO) ) {
            b32 redo_next = milton->canvas->redo_stack.count > 0;
            while ( redo_next ) {
                HistoryElement h = pop(&milton->canvas->redo_stack);
                switch ( h.type ) {
                case HistoryElement_SELECTION_OP: {
                    if ( selection_redo_op(milton) ) {
                        push(&milton->canvas->history, h);
                        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                    }
                } break;
                case HistoryElement_BACKGROUND_COLOR: {
                    if ( h.layer_id >= 0 && h.layer_id < milton->canvas->background_changes.count ) {
                        milton_set_background_color(milton, milton->canvas->background_changes[h.layer_id].after);
                        push(&milton->canvas->history, h);
                        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                        milton->render_settings.do_full_redraw = true;
                    } else {
                        milton_log("Invalid background color redo history entry %d\n", h.layer_id);
                    }
                } break;
                case HistoryElement_STROKE_ADD:
                case HistoryElement_STROKE_ADD_JOINED: {
                    Layer* l = layer::get_by_id(milton->canvas->root_layer, h.layer_id);
                    if ( l && count(&milton->canvas->stroke_graveyard) > 0 ) {
                        Stroke stroke = pop(&milton->canvas->stroke_graveyard);
                        if ( stroke.layer_id == h.layer_id ) {
                            push(&l->strokes, stroke);
                            push(&milton->canvas->history, h);
                            selection_auto_redo(milton, milton->canvas->history.count);

                            render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                            milton->render_settings.do_full_redraw = true;

                            break;
                        }

                        stroke = pop(&milton->canvas->stroke_graveyard);  // Keep popping in case the graveyard has info from deleted layers
                    }

                } break;
                /* case HistoryElement_LAYER_DELETE: { */
                /* } break; */
                }
                // Joined entries go together with the one before them.
                redo_next = milton->canvas->redo_stack.count > 0
                            && peek(&milton->canvas->redo_stack)->type == HistoryElement_STROKE_ADD_JOINED;
            }
        }
    }

    // If the current mode is Pen or Eraser, we show the hover. It can be unset under various conditions later.
    if ( current_mode_is_for_drawing(milton) ) {
        brush_outline_should_draw = true;
    }


    if ( gui_point_hovers(milton->gui, milton->platform->pointer) ) {
        brush_outline_should_draw = false;
    }

    if ( (input->flags & MiltonInputFlags_IMGUI_GRABBED_INPUT) ) {
        // Start drawing the preview if we just grabbed a slider.
        brush_outline_should_draw = false;

        if ( (milton->gui->flags & MiltonGuiFlags_SHOWING_PREVIEW) ) {
            auto preview_pos = milton->gui->preview_pos;
            mlt_assert(preview_pos.x >= 0);
            mlt_assert(preview_pos.y >= 0);
            i32 outline_shape = 0; f32 outline_aspect = 1.0f; f32 outline_angle = 0.0f;
            get_outline_shape(milton, &outline_shape, &outline_aspect, &outline_angle);
            v4f color = {};
            color.rgb = milton->view->background_color;
            color.a = 1;
            if ( milton->current_mode == MiltonMode::PEN ) {
                color = to_premultiplied(hsv_to_rgb(milton->gui->picker.data.hsv),
                                         milton_get_brush_alpha(milton));
            }
            gpu_update_brush_outline(milton->renderer,
                                     preview_pos.x, preview_pos.y,
                                     milton_get_brush_radius(milton), BrushOutline_FILL, color,
                                     outline_shape, outline_aspect, outline_angle);
        }
    } else {
        gui_imgui_set_ungrabbed(milton->gui);
    }

    if ( gui_picker_shown(milton->gui) ) {
        render_flags |= RenderBackendFlags_GUI_VISIBLE;
    } else {
        render_flags &= ~RenderBackendFlags_GUI_VISIBLE;
    }

    b32 sel_consumed = perspective_consumed ? false : selection_tick(milton, input);
    if ( selection_take_dirty(milton) ) {
        should_save = true;
    }

    // Mode tick
    if ( milton->working_stroke.num_points == 0 ) {
        milton->blur_repeat_due_ms = 0;
        milton->blur_repeat_count = 0;
        if ( milton->current_mode == MiltonMode::BLUR ) {
            if ( milton->settings->blur_opacity_smoothing ) {
                milton->working_stroke.flags |= StrokeFlag_OPACITY_SMOOTH;
                milton->working_stroke.flags &= ~StrokeFlag_BLUR;
            } else {
                milton->working_stroke.flags |= StrokeFlag_BLUR;
                milton->working_stroke.flags &= ~StrokeFlag_OPACITY_SMOOTH;
            }
        } else {
            milton->working_stroke.flags &= ~StrokeFlag_BLUR;
            milton->working_stroke.flags &= ~StrokeFlag_OPACITY_SMOOTH;
        }
        if ( milton->current_mode == MiltonMode::PEN && milton->settings->preserve_opacity ) {
            milton->working_stroke.flags |= StrokeFlag_PRESERVE_OPACITY;
        } else {
            milton->working_stroke.flags &= ~StrokeFlag_PRESERVE_OPACITY;
        }
    }
    if ( milton->current_mode == MiltonMode::ERASER && milton->settings->eraser_cut ) {
        milton->working_stroke.flags |= StrokeFlag_CUT;
    } else {
        milton->working_stroke.flags &= ~StrokeFlag_CUT;
    }
    if ( milton->working_stroke.num_points == 0 ) {
        // New strokes are clipped to the marching-ants area; cutting erasers act on geometry instead.
        milton->working_stroke.mask = (milton->working_stroke.flags & StrokeFlag_CUT) ? NULL : selection_region(milton);
    }
    if (milton->current_mode == MiltonMode::ERASER || milton->current_mode == MiltonMode::BLUR) {
        bool eraser = milton->current_mode == MiltonMode::ERASER;
        if ( eraser ) { milton->working_stroke.flags |= StrokeFlag_ERASER; }
        else { milton->working_stroke.flags &= ~StrokeFlag_ERASER; }
        if ( !milton->flags_in_eraser_mode && !milton->flags_in_blur_mode ) {
            milton->pen_pressure_opacity_stash = (milton->working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY) != 0;
        }
        milton->flags_in_eraser_mode = eraser;
        milton->flags_in_blur_mode = !eraser;
        if ( eraser ? milton->eraser_pressure_opacity : milton->blur_pressure_opacity ) {
            milton->working_stroke.flags |= StrokeFlag_PRESSURE_TO_OPACITY;
        } else {
            milton->working_stroke.flags &= ~StrokeFlag_PRESSURE_TO_OPACITY;
        }
    }
    else {
        milton->working_stroke.flags &= ~StrokeFlag_ERASER;
        if ( milton->flags_in_eraser_mode || milton->flags_in_blur_mode ) {
            if ( milton->pen_pressure_opacity_stash ) {
                milton->working_stroke.flags |= StrokeFlag_PRESSURE_TO_OPACITY;
            } else {
                milton->working_stroke.flags &= ~StrokeFlag_PRESSURE_TO_OPACITY;
            }
            milton->flags_in_eraser_mode = false;
            milton->flags_in_blur_mode = false;
        }
    }
    if ( current_mode_is_for_drawing(milton) ) {
        // Feathered edges are needed for any tool whose brush is softer than max hardness.
        if ( milton->brushes[milton_get_brush_enum(milton)].hardness < k_max_hardness ) {
            milton->working_stroke.flags |= StrokeFlag_DISTANCE_TO_OPACITY;
        } else {
            milton->working_stroke.flags &= ~StrokeFlag_DISTANCE_TO_OPACITY;
        }
    }
    // The Fill tool takes no canvas input, but its colour comes from the picker.
    const b32 fill_mode = milton->current_mode == MiltonMode::FILL;
    if ( (current_mode_is_for_drawing(milton) || fill_mode) && !drawing_blocked && !sel_consumed &&
        (input->input_count > 0 || end_stroke) ) {
        if ( !is_user_drawing(milton)
             && gui_consume_input(milton->gui, input) ) {
            milton_update_brushes(milton);
            gpu_update_picker(milton->renderer, &milton->gui->picker);
        }
        else if ( !fill_mode && !milton->gui->owns_user_input
                  && (milton->canvas->working_layer->flags & LayerFlags_VISIBLE) ) {
            if ( milton->current_mode == MiltonMode::PRIMITIVE_LINE ) {
                milton_primitive_line_input(milton, input, end_stroke);
            }
            else if ( milton->current_mode == MiltonMode::PRIMITIVE_RECTANGLE ) {
                milton_primitive_rectangle_input(milton, input, end_stroke);
            }
            else if ( milton->current_mode == MiltonMode::PRIMITIVE_GRID ) {
                milton_primitive_grid_input(milton, input, end_stroke);
            }
            else if ( milton->current_mode != MiltonMode::DRAG_BRUSH_SIZE
                      && milton->current_mode != MiltonMode::DRAG_ZOOM )  {  // Input for eraser and pen
                Stroke* ws = &milton->working_stroke;
                auto prev_num_points = ws->num_points;
                milton_stroke_input(milton, input);
                if ( prev_num_points == 0 && ws->num_points > 0 ) {
                    // New stroke. Clear screen without blur.
                    milton->render_settings.do_full_redraw = true;
                }
            }
        }
    }

    if ( milton->current_mode == MiltonMode::EXPORTING ) {
        Exporter* exporter = &milton->gui->exporter;
        b32 changed = exporter_input(exporter, input);

        {
            i32 x = min(exporter->pivot.x, exporter->needle.x);
            i32 y = min(exporter->pivot.y, exporter->needle.y);
            i32 w = MLT_ABS(exporter->pivot.x - exporter->needle.x);
            i32 h = MLT_ABS(exporter->pivot.y - exporter->needle.y);

            float left = 2*((float)    x / (milton->view->screen_size.w))-1;
            float right = 2*((GLfloat)(x+w) / (milton->view->screen_size.w))-1;
            float top = -(2*((GLfloat)y     / (milton->view->screen_size.h))-1);
            float bottom = -(2*((GLfloat)(y+h) / (milton->view->screen_size.h))-1);

            imm_rect(milton->renderer, left, right, top, bottom, 2.0);
        }

        milton->gui->flags &= ~(MiltonGuiFlags_SHOWING_PREVIEW);
    }
    else if ( milton->current_mode == MiltonMode::EYEDROPPER ) {
        eyedropper_sample(milton);
        if( input->flags & MiltonInputFlags_CLICKUP ) {
            milton_update_brushes(milton);
            milton_leave_mode(milton);
        }
    }
    else if (milton->current_mode == MiltonMode::PEEK_OUT) {
        peek_out_tick(milton, input);
    }
    else if (milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE) {
        drag_brush_size_tick(milton, input);
    }
    else if (milton->current_mode == MiltonMode::DRAG_ZOOM) {
        drag_zoom_tick(milton, input);
        milton_update_brushes(milton);
    }
    else if (milton->current_mode == MiltonMode::TRANSFORM) {
        transform_tick(milton, input);
    }

    // ---- End stroke
    if ( end_stroke ) {
        if ( milton->gui->owns_user_input ) {
            gui_deactivate(milton->gui);
            brush_outline_should_draw = false;
        } else {
            if ( milton->working_stroke.num_points > 0 && (milton->working_stroke.flags & StrokeFlag_CUT) ) {
                selection_cut(milton, &milton->working_stroke);
                reset_working_stroke(milton);
                milton->render_settings.do_full_redraw = true;
            }
            else if ( milton->working_stroke.num_points > 0 ) {
                // We used the selected color to draw something. Push.
                if (  (milton->current_mode == MiltonMode::PEN ||
                       mode_is_for_primitives(milton->current_mode))
                     && gui_mark_color_used(milton->gui) ) {
                    // Tell the renderer to update the picker
                    gpu_update_picker(milton->renderer, &milton->gui->picker);
                }
                // Copy current stroke.
                Stroke new_stroke = {};
                CanvasState* canvas = milton->canvas;
                copy_stroke(&canvas->arena, milton->view, &milton->working_stroke, &new_stroke);
                {
                    new_stroke.layer_id = milton->view->working_layer_id;
                    new_stroke.bounding_rect = bounding_box_for_stroke(&new_stroke);

                    new_stroke.id = milton->canvas->stroke_id_count++;
                }

                mlt_assert(new_stroke.num_points > 0);
                mlt_assert(new_stroke.num_points <= STROKE_MAX_POINTS);
                auto* stroke = layer::layer_push_stroke(milton->canvas->working_layer, new_stroke);

                // Invalidate working stroke render element

                HistoryElement h = { milton->blur_repeat_count > 0 ? HistoryElement_STROKE_ADD_JOINED
                                                                   : HistoryElement_STROKE_ADD,
                                     milton->canvas->working_layer->id };
                push(&milton->canvas->history, h);
                milton->blur_repeat_count = 0;

                reset_working_stroke(milton);

                clear_stroke_redo(milton);
                selection_auto_cleanup(milton, milton->canvas->working_layer);

                // Make sure we show blurred layers when finishing a stroke.
                milton->render_settings.do_full_redraw = true;
            }
        }
    }
    else if ( is_user_drawing(milton) ) {
        Rect previous_bounds = milton->working_stroke.bounding_rect;
        Rect new_bounds = bounding_box_for_stroke(&milton->working_stroke);

        new_bounds.left = min(new_bounds.left, previous_bounds.left);
        new_bounds.top = min(new_bounds.top, previous_bounds.top);
        new_bounds.right = max(new_bounds.right, previous_bounds.right);
        new_bounds.bottom = max(new_bounds.bottom, previous_bounds.bottom);

        milton->working_stroke.bounding_rect  = new_bounds;
        blur_continuous_tick(milton, SDL_GetTicks());
    }
    if ( (input->flags & MiltonInputFlags_END_STROKE)
         || (milton->platform && !milton->platform->is_pointer_down) ) {
        milton->flags &= ~MiltonStateFlags_STROKE_INPUT_ERROR;
    }

    MiltonMode current_mode = milton->current_mode;
    if ( input->mode_to_set == MiltonMode::PEN || input->mode_to_set == MiltonMode::ERASER
         || input->mode_to_set == MiltonMode::BLUR || input->mode_to_set == MiltonMode::FILL
         || mode_is_for_primitives(input->mode_to_set) ) {
        selection_disarm_lasso(milton);
    }
    if ( input->mode_to_set < MiltonMode::MODE_COUNT ) {
        if ( current_mode == input->mode_to_set ) {
            // Modes we can toggle
            MiltonMode toggleable_modes[] = {
                MiltonMode::EYEDROPPER,
                MiltonMode::PRIMITIVE_LINE,
                MiltonMode::PRIMITIVE_RECTANGLE,
                MiltonMode::PRIMITIVE_GRID,
            };

            for ( size_t i = 0; i < array_count(toggleable_modes); ++i ) {
                MiltonMode toggle = toggleable_modes[i];
                if ( current_mode == toggle ) {
                    if ( milton->n_mode_stack > 0 && milton->mode_stack[milton->n_mode_stack - 1] != toggle ) {
                        milton_leave_mode(milton);
                    }
                    else {
                        // This is not supposed to happen but if we get here we won't crash and burn.
                        milton_enter_mode(milton, MiltonMode::PEN);
                        milton_log("Warning: Unexpected code path: Toggling modes. Toggleable mode was set twice. Switching to pen.\n");
                    }
                }
            }
        }
        // Change the current mode if it's different from the mode to set
        else {
            if ( mode_is_for_drawing(input->mode_to_set) || input->mode_to_set == MiltonMode::FILL ) {
                milton_update_brushes(milton);

                // There is no way of leaving a drawing mode to some previous
                // mode. Therefore, When entering a drawing mode we clear the
                // mode stack.
                while ( milton->n_mode_stack ) {
                    milton_leave_mode(milton);
                }
            }
            milton_enter_mode(milton, input->mode_to_set);
            if ( input->mode_to_set == MiltonMode::EYEDROPPER && (input->flags & MiltonInputFlags_CLICKUP) ) {
                eyedropper_sample(milton);
                milton_update_brushes(milton);
                milton_leave_mode(milton);
            }
        }
    }

    // Disable hover if panning.
    if ( input->flags & MiltonInputFlags_PANNING ) {
        brush_outline_should_draw = false;
    }
    if ( selection_cursor(milton) != 0 ) {
        brush_outline_should_draw = false;
    }
    if ( (SDL_GetModState() & KMOD_ALT) && current_mode_is_for_drawing(milton) && !selection_lasso_armed(milton)
         && milton->current_mode != MiltonMode::DRAG_BRUSH_SIZE && !milton->platform->is_right_button_down ) {
        brush_outline_should_draw = false;  // Alt primes the eyedropper
    }

    if ( !(milton->gui->flags & MiltonGuiFlags_SHOWING_PREVIEW) ) {
        float radius = -1;
        if (brush_outline_should_draw && current_mode_is_for_drawing(milton)) {
            radius = (float)milton_get_brush_radius(milton);
        }

        v2i brush_point = milton->platform->pointer;
        BrushOutlineEnum outline_fill = BrushOutline_NO_FILL;
        v4f outline_color = {};
        if ( milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE ) {
            MiltonDragBrush* drag = milton->drag_brush;
            brush_point = drag->outline_point;
            if ( drag->by_distance && drag->distance_engaged && radius > 0 ) {
                // SAI-style guide: a circle whose diameter spans the start point and the cursor,
                // filled with a preview of the brush at its new size.
                const v2i cursor = platform_cursor_get_position(milton->platform);
                brush_point = v2i{ (drag->outline_point.x + cursor.x) / 2, (drag->outline_point.y + cursor.y) / 2 };
                outline_fill = BrushOutline_FILL;
                outline_color.rgb = milton->view->background_color;
                outline_color.a = 1;
                if ( drag->brush_idx == BrushEnum_PEN ) {
                    outline_color = to_premultiplied(hsv_to_rgb(milton->gui->picker.data.hsv),
                                                     milton_get_brush_alpha(milton));
                }
                if ( ImGui::GetCurrentContext() ) {
                    const f32 dx = (f32)(cursor.x - drag->outline_point.x), dy = (f32)(cursor.y - drag->outline_point.y);
                    const ImVec2 a = ImVec2((f32)drag->outline_point.x, (f32)drag->outline_point.y);
                    const ImVec2 b = ImVec2((f32)cursor.x, (f32)cursor.y);
                    const ImVec2 mid = ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
                    const f32 thickness = max(1.0f, milton->gui->scale);
                    ImDrawList* dl = ImGui::GetOverlayDrawList();
                    dl->AddCircle(mid, 0.5f * sqrtf(dx*dx + dy*dy), IM_COL32(0, 0, 0, 150), 64, thickness + 2);
                    dl->AddCircle(mid, 0.5f * sqrtf(dx*dx + dy*dy), IM_COL32(255, 255, 255, 230), 64, thickness);
                    dl->AddLine(a, b, IM_COL32(255, 255, 255, 140), thickness);
                    dl->AddCircleFilled(a, 2.5f * thickness, IM_COL32(255, 255, 255, 230), 12);
                }
            }
        }

        i32 outline_shape = 0; f32 outline_aspect = 1.0f; f32 outline_angle = 0.0f;
        get_outline_shape(milton, &outline_shape, &outline_aspect, &outline_angle);
#if MILTON_HARDWARE_BRUSH_CURSOR
        if ( radius > 0 && platform_update_brush_cursor(milton->platform, (i32)radius,
                                                       outline_shape, outline_aspect, outline_angle) ) {
            radius = -1;
        }
#endif
        gpu_update_brush_outline(milton->renderer,
                                brush_point.x, brush_point.y,
                                radius, outline_fill, outline_color,
                                outline_shape, outline_aspect, outline_angle);
    }

    PROFILE_GRAPH_END(update);

    if ( !(milton->flags & MiltonStateFlags_RUNNING) ) {
        // Someone tried to kill milton from outside the update. Make sure we save.
        should_save = true;
        // Don't want to leave the system with the cursor hidden.
        platform_cursor_show();
    }

    b32 skip_write = false;
    if ( (input->flags & (MiltonInputFlags_SAVE_FILE | MiltonInputFlags_OPEN_FILE)) ) {
        milton->flags &= ~MiltonStateFlags_AUTOSAVE_BLOCKED;
    }
    if ( (milton->flags & MiltonStateFlags_AUTOSAVE_BLOCKED) ) {
        if ( !(milton->flags & MiltonStateFlags_RUNNING) ) {
            if ( platform_dialog_yesno("You have unsaved changes from an irreversible operation (autosave was paused). Save now?", "Save?") ) {
                milton->flags &= ~MiltonStateFlags_AUTOSAVE_BLOCKED;
            }
        }
        if ( (milton->flags & MiltonStateFlags_AUTOSAVE_BLOCKED) ) {
            skip_write = true;
#if MILTON_SAVE_ASYNC
            // Drop any save request queued before the irreversible edit.
            SDL_LockMutex(milton->save_mutex);
            if ( milton->save_flag == SaveEnum_SAVE_REQUESTED ) { milton->save_flag = SaveEnum_WAITING; }
            SDL_UnlockMutex(milton->save_mutex);
#endif
            // Quitting without saving still has to shut down cleanly.
            if ( !(milton->flags & MiltonStateFlags_RUNNING) ) { should_save = true; }
            else { should_save = false; }
        }
    }

    if ( should_save ) {
        if ( skip_write ) {
            // Autosave is paused. Do not touch the file.
        } else if ( !(milton->flags & MiltonStateFlags_RUNNING) ) {
            // Always save synchronously when exiting.
            milton_save(milton);
        } else {
#if MILTON_SAVE_ASYNC
            trigger_async_save(milton);
#else
            milton_save(milton);
#endif
        }
        // We're about to close and the last save failed and the drawing changed.
        if (    !skip_write
             && !(milton->flags & MiltonStateFlags_RUNNING)
             && (milton->flags & MiltonStateFlags_LAST_SAVE_FAILED)
             && (milton->flags & MiltonStateFlags_MOVE_FILE_FAILED)
             && milton->persist->last_save_stroke_count != layer::count_strokes(milton->canvas->root_layer) ) {
            // TODO: Stop using MoveFileEx?
            //  Why does MoveFileEx fail? Ask someone who knows this stuff.
            // Wait a moment and try again. If this fails, prompt to save somewhere else.
            SDL_Delay(3000);
            milton_save(milton);

            if (    (milton->flags & MiltonStateFlags_LAST_SAVE_FAILED)
                 && (milton->flags & MiltonStateFlags_MOVE_FILE_FAILED) ) {
                char msg[1024];
                WallTime lst = milton->persist->last_save_time;
                snprintf(msg, 1024, "Milton failed to save this canvas. The last successful save was at %.2d:%.2d:%.2d. Try saving to another file?",
                         lst.hours, lst.minutes, lst.seconds);
                b32 another = platform_dialog_yesno(msg, "Try another file?");
                if ( another ) {
                    // NOTE(possible refactor): There is similar code. Guipp.cpp save_milton_canvas
                    PATH_CHAR* name = platform_save_dialog(FileKind_MILTON_CANVAS);
                    if ( name ) {
                        milton_log("Saving to %s\n", name);
                        milton_set_canvas_file(milton, name);
                        milton_save(milton);
                        if ( (milton->flags & MiltonStateFlags_LAST_SAVE_FAILED) ) {
                            platform_dialog("Still can't save. Please contact us for help. miltonpaint.com", "Info");
                        } else {
                            platform_dialog("Success.", "Info");
                        }
                        b32 del = platform_delete_file_at_config(TO_PATH_STR("MiltonPersist.mlt"), DeleteErrorTolerance_OK_NOT_EXIST);
                        if ( del == false ) {
                            platform_dialog("Could not delete default canvas."
                                            " Contents will be still there when you create a new canvas.", "Info");
                        }
                    }
                }
            }
        }


        // About to quit.
        if ( !(milton->flags & MiltonStateFlags_RUNNING) ) {
            milton_kill_save_thread(milton);
            // Release resources
            milton_reset_canvas(milton);
            gpu_release_data(milton->renderer);

            debug_memory_dump_allocations();
        }
    }

#if MILTON_SAVE_ASYNC
    SDL_LockMutex(milton->save_mutex);
    SDL_CondSignal(milton->save_cond);
    SDL_UnlockMutex(milton->save_mutex);
#endif

    gpu_update_hud_picker(milton->renderer, milton->gui->hud_visible ? &milton->gui->hud : NULL);

    // Update render resources after loading
    if (milton->flags & MiltonStateFlags_JUST_SAVED) {
        milton_set_background_color(milton, milton->view->background_color);
        gpu_update_picker(milton->renderer, &milton->gui->picker);
        milton->flags &= ~MiltonStateFlags_JUST_SAVED;
    }

    i32 view_x = 0;
    i32 view_y = 0;
    i32 view_width = 0;
    i32 view_height = 0;

    ClipFlags clip_flags = ClipFlags_JUST_CLIP;

#if REDRAW_EVERY_FRAME
    milton->render_settings.do_full_redraw = true;
#endif

    b32 has_working_stroke = milton->working_stroke.num_points > 0;
    if ( brush_resize_active(milton, SDL_GetTicks()) ) {
        render_flags |= RenderBackendFlags_BRUSH_RESIZING;
        milton->platform->force_next_frame = true;
    }
    i64 render_scale = milton_render_scale(milton);
    bool transforming = canvas_transform_active(milton, input, render_scale);
    if ( transforming ) { render_flags |= RenderBackendFlags_CANVAS_TRANSFORMING; }
    bool selection_transforming = selection_is_dragging(milton);
    if ( selection_transforming ) { render_flags |= RenderBackendFlags_SELECTION_TRANSFORMING; }
    const bool playback_preview_frame = milton->flight_path->render_during_playback
                                      && milton->flight_path->preview_frame_pending;
    const bool rendered_playback = milton->flight_path->render_during_playback
                                 && (milton->flight_path->playing || playback_preview_frame);
    bool navigating = rendered_playback ? selection_transforming
                                        : transforming || selection_transforming;
    navigating = navigating || (render_flags & RenderBackendFlags_HISTORY_CHANGED);
    const bool needs_navigation_preview = update_navigation_preview(
        &milton->render_settings, *milton->view, render_scale,
        navigating, has_working_stroke, SDL_GetTicks());
    if ( rendered_playback ) {
        milton->render_settings.navigation_preview = false;
        if ( playback_preview_frame ) { milton->render_settings.do_full_redraw = true; }
    } else if ( needs_navigation_preview ) {
        render_flags |= RenderBackendFlags_NAVIGATION_PREVIEW;
    }

    if (has_working_stroke) {
        b32 has_blur = (milton->working_stroke.flags
                        & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH)) != 0;

        Layer* layer = milton->canvas->root_layer;
        while (layer) {
            if (layer->flags & LayerFlags_VISIBLE) {
                for ( i64 i = 0; !has_blur && i < layer->strokes.count; ++i ) {
                    has_blur = (get(&layer->strokes, i)->flags
                                & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH)) != 0;
                }
                LayerEffect* e = layer->effects;
                while (e) {
                    if (e->enabled && e->type == LayerEffectType_BLUR) {
                        has_blur = true;
                        break;
                    }
                    e = e->next;
                }
            }
            if (has_blur) { break; }
            layer = layer->next;
        }

        if (has_blur) {
            milton->render_settings.do_full_redraw = true;
        }
    }

    static u64 scale_of_last_full_redraw = 0;
    static f32 angle_of_last_full_redraw = 0.0f;

    if (scale_of_last_full_redraw != milton_render_scale(milton) ||
        angle_of_last_full_redraw != milton->view->angle ) {
        // We want to draw everything when we're scaling up and down.
        milton->render_settings.do_full_redraw = true;
    }

    Rect dirty_bounds = {};
    if ( !milton->render_settings.do_full_redraw && has_working_stroke ) {
        b32 valid = try_canvas_to_raster_bounding_rect(milton->view, milton->working_stroke.bounding_rect,
                                                      &dirty_bounds)
                    && dirty_bounds.left >= INT32_MIN && dirty_bounds.top >= INT32_MIN
                    && dirty_bounds.right <= INT32_MAX && dirty_bounds.bottom <= INT32_MAX
                    && dirty_bounds.top >= (i64)milton->view->screen_size.h - INT32_MAX
                    && canvas_coordinate_difference(dirty_bounds.right, dirty_bounds.left) <= INT32_MAX
                    && canvas_coordinate_difference(dirty_bounds.bottom, dirty_bounds.top) <= INT32_MAX;
        if ( !valid ) {
            if ( !milton->render_settings.dirty_bounds_precision_limited ) {
                milton_log("Working stroke bounds exceed raster precision; using a full redraw.\n");
            }
            milton->render_settings.do_full_redraw = true;
        }
        milton->render_settings.dirty_bounds_precision_limited = !valid;
    } else if ( !has_working_stroke ) {
        milton->render_settings.dirty_bounds_precision_limited = false;
    }

    // Note: We flip the rectangles. GL is bottom-left by default.
    if ( milton->render_settings.do_full_redraw ) {
        view_width = milton->view->screen_size.w;
        view_height = milton->view->screen_size.h;
        // Only update GPU data if we are redrawing the full screen. This means
        // that the size of the screen will be used to determine if each stroke
        // should be freed from GPU memory.
        clip_flags = ClipFlags_UPDATE_GPU_DATA;
        scale_of_last_full_redraw = milton_render_scale(milton);
        angle_of_last_full_redraw = milton->view->angle;
    }
    else if (has_working_stroke) {
        view_x = (i32)dirty_bounds.left;
        view_y = (i32)dirty_bounds.top;
        view_width = (i32)(dirty_bounds.right - dirty_bounds.left);
        view_height = (i32)(dirty_bounds.bottom - dirty_bounds.top);
    }

    PROFILE_GRAPH_BEGIN(clipping);

    if ( milton->render_settings.navigation_preview ) {
        clip_flags = (ClipFlags)(clip_flags | ClipFlags_NAVIGATION_PREVIEW);
    }
    clip_flags = (ClipFlags)(clip_flags | ClipFlags_TILE_SCENE);
    gpu_set_cook_budget(milton->renderer, 0.008f);

    gpu_clip_strokes_and_update(&milton->root_arena, milton->renderer, milton->view, render_scale,
                                milton->canvas->root_layer, &milton->working_stroke,
                                view_x, view_y, view_width, view_height, clip_flags);
    gpu_set_cook_budget(milton->renderer, 0);
    PROFILE_GRAPH_END(clipping);

    if ( milton->render_settings.navigation_preview ) {
        milton->platform->force_next_frame = true;
    }
    gpu_reset_render_flags(milton->renderer, render_flags);
    gpu_set_navigation_cache_budget(milton->renderer,
                                    (u64)clamp(milton->settings->navigation_cache_mb, 64, 2048) * 1024 * 1024);
    gpu_render(milton->renderer, view_x, view_y, view_width, view_height);
    milton->flight_path->preview_frame_pending = false;
    if ( gpu_tile_cache_pending(milton->renderer)
         || (milton->flight_path->render_during_playback && gpu_canvas_rendering(milton->renderer)) ) {
        milton->platform->force_next_frame = true;
    }

    ARENA_VALIDATE(&milton->root_arena);
}

static SDL_atomic_t g_stroke_mask_serial;

StrokeMask*
stroke_mask_create(const v2l* points, i32 count)
{
    if ( !points || count < 3 ) { return NULL; }
    StrokeMask* mask = (StrokeMask*)calloc(1, sizeof(StrokeMask));
    v2l* copy = (v2l*)calloc((size_t)count, sizeof(v2l));
    if ( !mask || !copy ) { milton_die_gracefully("Cannot allocate selection mask."); }
    memcpy(copy, points, (size_t)count * sizeof(v2l));
    mask->serial = (u64)SDL_AtomicAdd(&g_stroke_mask_serial, 1) + 1;
    mask->shape = mask->serial;
    mask->depth = 1;
    mask->count = count;
    mask->points = copy;
    mask->bounds = rect_without_size();
    for ( i32 i = 0; i < count; ++i ) {
        mask->bounds.left = min(mask->bounds.left, copy[i].x);
        mask->bounds.right = max(mask->bounds.right, copy[i].x);
        mask->bounds.top = min(mask->bounds.top, copy[i].y);
        mask->bounds.bottom = max(mask->bounds.bottom, copy[i].y);
    }
    return mask;
}

StrokeMask*
stroke_mask_chain(const StrokeMask* shape, b32 inverted, StrokeMask* parent)
{
    if ( !shape || (parent && parent->depth >= STROKE_MASK_MAX_DEPTH) ) { return NULL; }
    StrokeMask* mask = stroke_mask_create(shape->points, shape->count);
    mask->shape = shape->shape;
    mask->inverted = inverted;
    mask->parent = parent;
    mask->depth = parent ? parent->depth + 1 : 1;
    return mask;
}

StrokeMask*
stroke_mask_copy(const StrokeMask* mask)
{
    if ( !mask ) { return NULL; }
    StrokeMask* copy = stroke_mask_create(mask->points, mask->count);
    copy->serial = mask->serial;
    copy->shape = mask->shape;
    copy->inverted = mask->inverted;
    copy->depth = mask->depth;
    copy->parent = stroke_mask_copy(mask->parent);
    copy->owns_parent = copy->parent != NULL;
    return copy;
}

void
stroke_mask_free(StrokeMask* mask)
{
    if ( mask ) {
        if ( mask->owns_parent ) { stroke_mask_free(mask->parent); }
        free(mask->points);
        free(mask);
    }
}
