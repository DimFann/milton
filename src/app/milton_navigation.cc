// Portions from upstream src/milton.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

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

#include "milton_animation.cc"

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
    bool created = animation_assign_stroke(milton,canvas->working_layer,repeat);
    layer::layer_push_stroke(canvas->working_layer, repeat);

    if ( milton->blur_repeat_count == 0 ) { clear_stroke_redo(milton); }
    HistoryElement h = { created || milton->blur_repeat_count > 0 ? HistoryElement_STROKE_ADD_JOINED : HistoryElement_STROKE_ADD,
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
        auto* p = milton->platform;
        milton->drag_brush->pen = p->tablet.proximity && p->tablet.down && !p->is_right_button_down;
        milton->drag_brush->start_point = milton->drag_brush->pen
            ? (p->pen_pressed ? p->pen_start : p->pen_point) : platform_cursor_get_position(p);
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
        if ( !milton->drag_brush->by_distance && !milton->drag_brush->pen ) {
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

static v2i
drag_brush_position(Milton* milton)
{
    auto* p = milton->platform;
    return milton->drag_brush->pen ? p->pen_point : platform_cursor_get_position(p);
}

static void
drag_brush_size_tick(Milton* milton, MiltonInput const* input)
{
    MiltonDragBrush* drag = milton->drag_brush;
    if ( drag->by_distance ) {
        i32 radius = 0;
        if ( drag_brush_distance_radius(drag, drag_brush_position(milton), &radius) ) {
            milton_set_brush_size_for_enum(milton, radius, drag->brush_idx);
            milton_update_brushes(milton);
        }
        return;
    }
    f32 drag_factor = milton->settings->brush_scrub_speed;
    i64 cursor_x = drag_brush_position(milton).x;

    f32 new_size = drag->start_size + drag_factor * (cursor_x - drag->start_point.x);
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
    if ( milton->current_mode != MiltonMode::DRAG_ZOOM
         && (current_mode_is_for_drawing(milton) || milton->current_mode == MiltonMode::MEMBRANE) ) {
        auto* drag = milton->drag_zoom;
        drag->dragging = false;
        drag->pen = milton->platform->tablet.proximity;
        drag->start_point = drag->pen ? pointer : platform_cursor_get_position(milton->platform);
        drag->new_zoom_center = pointer;
        milton_enter_mode(milton, MiltonMode::DRAG_ZOOM);
        milton->drag_zoom->start_size = milton->view->scale;
    }
}

void
drag_zoom_stop(Milton* milton)
{
    if (milton->current_mode == MiltonMode::DRAG_ZOOM) {
        if (!milton->drag_zoom->pen)
            platform_cursor_set_position(milton->platform, milton->drag_zoom->start_point);
        milton_leave_mode(milton);
    }
}

static void
drag_zoom_tick(Milton* milton, MiltonInput const* input)
{
    MiltonDragZoom* drag = milton->drag_zoom;
    auto* p = milton->platform;
    const bool pen = p->tablet.proximity && p->tablet.down;
    if (!pen && !p->is_pointer_down) {
        drag->dragging = false;
        if (!drag->pen && !p->tablet.proximity) drag->start_point = platform_cursor_get_position(p);
        return;
    }
    v2i cursor = pen ? p->pen_point : platform_cursor_get_position(p);
    if (!drag->dragging || pen!=bool(drag->pen) || (pen && p->pen_pressed)) {
        drag->dragging = true;
        drag->pen = pen;
        drag->start_point = pen && p->pen_pressed ? p->pen_start : cursor;
        drag->start_size = milton->view->scale;
        drag->new_zoom_center = pen ? drag->start_point : p->pointer;
        if (cursor == drag->start_point) return;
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
    if (canvas_infinite_enabled(milton) && scaled>0 && std::isfinite(scaled)) {
        if (!milton_set_zoom_at_point_with_scale(milton,drag->new_zoom_center,previous_scale)) return;
        if (canvas_normalize_zoom(milton,scaled)) {
            // Setting the anchor uploaded the previous scale. Keep foreground
            // replay in sync with the worker even if this is the last drag event.
            gpu_update_scale(milton->renderer,milton->view->scale);
            drag->start_point = cursor;
            drag->start_size = milton->view->scale;
            return;
        }
    }
    milton->view->scale = new_size;
    if ( !milton_set_zoom_at_point_with_scale(milton, drag->new_zoom_center, previous_scale) ) {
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
    if (!canvas_enter_frame(milton,0)) return;
    CanvasView* view = milton->view;
    milton->canvas->continuous_units = 0;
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
            if ( !layer->shows(*stroke) || stroke->num_points <= 0 || !stroke->points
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
    u32 frame = canvas_frame(milton->canvas);
    for (int i=0; i<3; ++i) bookmark->reserved[i] = u8(frame>>(8*i));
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
        snprintf(bookmark.name, VIEW_BOOKMARK_NAME_LEN, loc(TXT_bookmark_format), (long long)n);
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
    if (!canvas_enter_frame(milton,bookmark_frame(bookmark))) return false;
    milton->canvas->continuous_units = 0;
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
