// Portions from upstream src/milton.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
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
                i32 px = (i32)min(double(MILTON_MAX_BRUSH_SIZE),milton->brush_ref_radius[i] / (double)milton->view->scale + 0.5);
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
brush_effective_angle(const Milton* milton, f32 angle, bool tilt)
{
    if (tilt && milton->platform && milton->platform->tablet.proximity && milton->platform->tablet.has_tilt) {
        angle += milton->platform->tablet.tilt_degrees + 90.0f;
    } else if ( tilt && EasyTab != NULL && EasyTab->PenInProximity && EasyTab->TiltValid ) {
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
    if ( brush.shape != BrushShape_RECTANGLE ) { brush.corner_radius = 0; }
    brush.pressure_size_min = clamp(brush.pressure_size_min, 0.0f, 1.0f);
    if ( brush_enum == BrushEnum_BLUR ) {
        // Bake the response into new strokes so existing saved blur keeps its appearance.
        float remaining = 1.0f - clamp(brush.alpha, 0.0f, 1.0f);
        brush.alpha = 1.0f - remaining * remaining * remaining;
    }

    // The angle is relative to the screen; strokes store the axis in canvas space.
    const float rad = brush_effective_angle(milton, brush.shape_angle, brush.tilt_angle != 0) * 3.14159265f / 180.0f;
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
static const SpeckleMap*
get_outline_shape(Milton const* milton, i32* shape, f32* aspect, f32* angle)
{
    int brush_enum = milton_get_brush_enum(milton);
    if ( brush_enum == BrushEnum_PEN || brush_enum == BrushEnum_ERASER ) {
        Brush const& b = milton->brushes[brush_enum];
        *shape = b.shape;
        *aspect = clamp(b.shape_aspect, 0.05f, 1.0f);
        *angle = brush_effective_angle(milton, b.shape_angle, b.tilt_angle != 0);
        if ( brush_enum == BrushEnum_PEN && b.shape == BrushShape_BRISTLE ) {
            return milton->brush_library ? &milton->brush_library->bristles : &DEFAULT_BRISTLES;
        }
    }
    return nullptr;
}

static f32
get_outline_corner_radius(const Milton* milton)
{
    const int kind = milton_get_brush_enum(milton);
    const Brush& brush = milton->brushes[kind];
    return (kind == BrushEnum_PEN || kind == BrushEnum_ERASER) && brush.shape == BrushShape_RECTANGLE
           ? brush.corner_radius : 0.0f;
}

static bool
liquefy_brush_size_active(const Milton* milton)
{
    return milton->current_mode == MiltonMode::LIQUEFY
           || (milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE && milton->n_mode_stack > 0
               && milton->mode_stack[milton->n_mode_stack - 1] == MiltonMode::LIQUEFY);
}

static i32*
pointer_to_brush_size(Milton* milton)
{
    int brush_enum = milton_get_brush_enum(milton);
    if ( liquefy_brush_size_active(milton) ) { return &milton->liquefy_radius; }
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
            mode == MiltonMode::LIQUEFY ||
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
        || milton->current_mode == MiltonMode::EYEDROPPER || milton->current_mode == MiltonMode::FILL
        || milton->current_mode == MiltonMode::MEMBRANE) {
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
    if (auto* t = milton->canvas->animation) { t->redo_rows.clear(); }
    selection_clear_redo(milton);
}

static void
milton_commit_animation_row(Milton* milton, const AnimationRow& previous, bool conversion)
{
    auto* canvas = milton->canvas;
    auto& t = *canvas->animation;
    const auto& current = t.keys[t.layer];
    // Ignore selection-only clicks and drags that returned to their origin.
    // The drag index distinguishes swaps between otherwise identical blocks.
    if (!conversion && current.size() == previous.size() &&
        std::equal(current.begin(),current.end(),previous.begin(),[](const auto& a, const auto& b) {
            return a.start == b.start && a.end == b.end && a.filled == b.filled && a.cel == b.cel && a.drag_index == b.drag_index;
        })) { return; }
    auto saved = std::make_shared<AnimationRow>(previous);
    auto* layer = layer::get_by_id(canvas->root_layer,t.layer);
    // A static state needs only its artwork ID in type-change history.
    if (conversion && layer->animated() && layer->static_cel) {
        saved->push_back({0,1,false});
        saved->back().cel = layer->static_cel;
    }
    t.undo_rows.push_back(saved);
    push(&canvas->history,HistoryElement{conversion ? HistoryElement_ANIMATION_TYPE : HistoryElement_ANIMATION_ROW,t.layer});
    clear_stroke_redo(milton);
    t.dirty = true;
}

static bool
milton_apply_animation_row(CanvasState* canvas, HistoryElement entry, bool redo)
{
    auto& t = *canvas->animation;
    auto& from = redo ? t.redo_rows : t.undo_rows;
    auto& to = redo ? t.undo_rows : t.redo_rows;
    if (from.empty()) { return false; }
    auto saved = from.back();
    from.pop_back();
    auto* layer = layer::get_by_id(canvas->root_layer,entry.layer_id);
    if (!layer) { return false; }
    if (entry.type == HistoryElement_ANIMATION_TYPE) { layer->flags ^= LayerFlags_ANIMATION; }
    if (t.layer != entry.layer_id) { animation_clear_selection(t.keys[t.layer]); }
    t.layer = entry.layer_id;
    auto& row = t.keys[t.layer];
    if (entry.type == HistoryElement_ANIMATION_TYPE && layer->animated() && layer->static_cel) {
        row.push_back({0,1,false});
        row.back().cel = layer->static_cel;
    }
    to.push_back(std::make_shared<AnimationRow>(std::move(row)));
    if (layer->animated()) { row = *saved; }
    else {
        layer->static_cel = saved->empty() ? 0 : saved->front().cel;
        row.clear();
    }
    push(redo ? &canvas->history : &canvas->redo_stack,entry);
    t.playing = false;
    t.handle = AnimationTimeline::NoDrag;
    t.snap_until = t.animate_until = 0;
    t.held_preview = false;
    return true;
}

static void
milton_commit_animation_range(Milton* milton, int previous)
{
    if (previous == milton->canvas->animation->range_value()) { return; }
    push(&milton->canvas->history,HistoryElement{HistoryElement_ANIMATION_RANGE,previous});
    clear_stroke_redo(milton);
}

// Exchange just the range with the opposite stack. Frame edits, zoom and
// timing controls may have changed independently since this entry was made.
static void
milton_apply_animation_range(CanvasState* canvas, HistoryElement entry, bool redo)
{
    auto& t = *canvas->animation;
    const int range = entry.layer_id;
    entry.layer_id = t.range_value();
    push(redo ? &canvas->history : &canvas->redo_stack,entry);
    const int edit_cell = t.edit_cell;
    const bool independent = edit_cell != t.frame;
    t.playback_start = range >> 16;
    t.set_range_end(range & 0xffff);
    if (independent) { t.edit_cell = edit_cell; }
}

void
milton_commit_background_color(Milton* milton, v3f background_color)
{
    if ( milton->view->background_color == background_color ) { return; }
    if ( milton->canvas->background_changes.count >= MAX_BACKGROUND_HISTORY ) {
        milton_die_gracefully(loc(TXT_fatal_background_history));
    }
    BackgroundColorChange change = {milton->view->background_color, background_color};
    i32 index = (i32)milton->canvas->background_changes.count;
    push(&milton->canvas->background_changes, change);
    push(&milton->canvas->history, HistoryElement{HistoryElement_BACKGROUND_COLOR, index});
    clear_stroke_redo(milton);
    milton_set_background_color(milton, background_color);
    milton->canvas->background_color_set = true;
}

void reset_working_stroke(Milton* milton);  // forward declaration
static void milton_reject_stroke(Milton* milton, b32 invalid_grid);

static void
