// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#include "canvas.h"
#include "utils.h"

double
canvas_coordinate_difference(i64 a, i64 b)
{
    if ( a >= b ) { return (double)((u64)a - (u64)b); }
    return -(double)((u64)b - (u64)a);
}

b32
canvas_add_integral_offset(i64 origin, double offset, i64* result)
{
    if ( !(offset > -18446744073709551616.0 && offset < 18446744073709551616.0)
         || trunc(offset) != offset ) {
        return false;
    }
    if ( offset >= 0 ) {
        u64 amount = (u64)offset;
        u64 to_zero = origin < 0 ? (u64)0 - (u64)origin : 0;
        if ( origin < 0 && amount < to_zero ) {
            u64 remaining = to_zero - amount;
            *result = remaining == ((u64)1 << 63) ? INT64_MIN : -(i64)remaining;
        } else {
            u64 positive = amount - to_zero;
            if ( origin >= 0 ) {
                if ( positive > (u64)INT64_MAX - (u64)origin ) { return false; }
                positive += (u64)origin;
            } else if ( positive > (u64)INT64_MAX ) {
                return false;
            }
            *result = (i64)positive;
        }
    } else {
        u64 amount = (u64)-offset;
        u64 to_zero = origin > 0 ? (u64)origin : 0;
        if ( origin > 0 && amount < to_zero ) {
            *result = origin - (i64)amount;
        } else {
            u64 negative = amount - to_zero;
            if ( origin <= 0 ) {
                u64 initial = (u64)0 - (u64)origin;
                if ( negative > ((u64)1 << 63) - initial ) { return false; }
                negative += initial;
            } else if ( negative > ((u64)1 << 63) ) {
                return false;
            }
            *result = negative == ((u64)1 << 63) ? INT64_MIN : -(i64)negative;
        }
    }
    return true;
}

b32
try_raster_to_canvas_with_scale(CanvasView* view, v2l raster_point, i64 scale, v2l* result)
{
    if ( scale <= 0 || scale > INT32_MAX ) { return false; }
    double x = canvas_coordinate_difference(raster_point.x, view->zoom_center.x);
    double y = canvas_coordinate_difference(raster_point.y, view->zoom_center.y);
    // Keep intermediate products well below double's unit-resolution limit.
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    if ( !(fabs(x) <= limit / scale && fabs(y) <= limit / scale) ) { return false; }
    if ( view->flipped ) { x = -x; }
    double cos_angle = cos((double)view->angle);
    double sin_angle = sin((double)view->angle);
    double dx = (x * cos_angle - y * sin_angle) * scale;
    double dy = (y * cos_angle + x * sin_angle) * scale;
    if ( !(fabs(dx) <= limit && fabs(dy) <= limit) ) { return false; }
    v2l point;
    if ( !canvas_add_integral_offset(view->pan_center.x, round(dx), &point.x)
         || !canvas_add_integral_offset(view->pan_center.y, round(dy), &point.y) ) {
        return false;
    }
    *result = point;
    return true;
}

b32
try_canvas_to_raster_with_scale(CanvasView* view, v2l canvas_point, i64 scale, v2l* result)
{
    if ( scale <= 0 || scale > INT32_MAX ) { return false; }
    double x = canvas_coordinate_difference(canvas_point.x, view->pan_center.x);
    double y = canvas_coordinate_difference(canvas_point.y, view->pan_center.y);
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    if ( !(fabs(x) <= limit && fabs(y) <= limit) ) { return false; }
    double cos_angle = cos(-(double)view->angle);
    double sin_angle = sin(-(double)view->angle);
    double dx = (x * cos_angle - y * sin_angle) / scale;
    double dy = (y * cos_angle + x * sin_angle) / scale;
    if ( !(fabs(dx) <= limit && fabs(dy) <= limit) ) { return false; }
    dx = trunc(dx);
    if ( view->flipped ) { dx = -dx; }
    v2l point;
    if ( !canvas_add_integral_offset(view->zoom_center.x, dx, &point.x)
         || !canvas_add_integral_offset(view->zoom_center.y, trunc(dy), &point.y) ) {
        return false;
    }
    *result = point;
    return true;
}

v2l
canvas_to_raster_with_scale(CanvasView* view, v2l canvas_point, i64 scale)
{

    double x = canvas_coordinate_difference(canvas_point.x, view->pan_center.x);
    double y = canvas_coordinate_difference(canvas_point.y, view->pan_center.y);


    double cos_angle = cos(-(double)view->angle);
    double sin_angle = sin(-(double)view->angle);

    v2l raster_point = {
        i64((x * cos_angle - y * sin_angle) / scale),
        i64((y * cos_angle + x * sin_angle) / scale) + view->zoom_center.y,
    };
    if ( view->flipped ) { raster_point.x = -raster_point.x; }
    raster_point.x += view->zoom_center.x;
    return raster_point;
}

v2l
raster_to_canvas_with_scale(CanvasView* view, v2l raster_point, i64 scale)
{
    double cos_angle = cos((double)view->angle);
    double sin_angle = sin((double)view->angle);

    i64 x = (raster_point.x - view->zoom_center.x);
    i64 y = (raster_point.y - view->zoom_center.y);
    if ( view->flipped ) { x = -x; }

    v2l canvas_point = {
        (i64)llround((x * cos_angle - y * sin_angle) * scale) + view->pan_center.x,
        (i64)llround((y * cos_angle + x * sin_angle) * scale) + view->pan_center.y,
    };

    return canvas_point;
}

v2l
raster_to_canvas(CanvasView* view, v2l raster_point)
{
    return raster_to_canvas_with_scale(view, raster_point, view->scale);
}

v2l
canvas_to_raster(CanvasView* view, v2l canvas_point)
{
    return canvas_to_raster_with_scale(view, canvas_point, view->scale);
}

b32
try_raster_to_canvas_bounding_rect(CanvasView* view, i32 x, i32 y, i32 w, i32 h, i64 scale, Rect* result)
{
    v2l corners[4] = {
        {(i64)x, (i64)y},
        {(i64)x + w, (i64)y},
        {(i64)x + w, (i64)y + h},
        {(i64)x, (i64)y + h},
    };
    Rect bounds = rect_without_size();
    for ( int i = 0; i < 4; ++i ) {
        v2l p;
        if ( !try_raster_to_canvas_with_scale(view, corners[i], scale, &p) ) { return false; }
        bounds.left = min(bounds.left, p.x);
        bounds.right = max(bounds.right, p.x);
        bounds.top = min(bounds.top, p.y);
        bounds.bottom = max(bounds.bottom, p.y);
    }
    *result = bounds;
    return true;
}

Rect
raster_to_canvas_bounding_rect(CanvasView* view, i32 x, i32 y, i32 w, i32 h, i64 scale)
{
    Rect result = rect_without_size();

    v2l corners[4] = {
        v2l{ x, y },
        v2l{ x+w, y },
        v2l{ x+w, y+h },
        v2l{ x, y+h },
    };

    for (int i = 0; i < 4; ++i) {
        v2l p = raster_to_canvas_with_scale(view, corners[i], scale);
        if (p.x < result.left) {
            result.left = p.x;
        }
        if (p.x > result.right) {
            result.right = p.x;
        }
        if (p.y < result.top) {
            result.top = p.y;
        }
        if (p.y > result.bottom) {
            result.bottom = p.y;
        }
    }

    return result;
}

b32
try_canvas_to_raster_bounding_rect(CanvasView* view, Rect rect, Rect* result)
{
    v2l corners[] = {
        {rect.left, rect.top}, {rect.right, rect.top},
        {rect.right, rect.bottom}, {rect.left, rect.bottom},
    };
    Rect bounds = rect_without_size();
    for ( v2l corner : corners ) {
        v2l point;
        if ( !try_canvas_to_raster_with_scale(view, corner, view->scale, &point) ) { return false; }
        bounds.left = min(bounds.left, point.x);
        bounds.right = max(bounds.right, point.x);
        bounds.top = min(bounds.top, point.y);
        bounds.bottom = max(bounds.bottom, point.y);
    }
    *result = bounds;
    return true;
}

Rect
canvas_to_raster_bounding_rect(CanvasView* view, Rect rect)
{
    Rect result = rect_without_size();

    v2l corners[4] = {
        v2l{ rect.left, rect.top },
        v2l{ rect.right, rect.top },
        v2l{ rect.right, rect.bottom },
        v2l{ rect.left, rect.bottom },
    };

    for (int i = 0; i < 4; ++i) {
        v2l p = canvas_to_raster(view, corners[i]);
        if (p.x < result.left) {
            result.left = p.x;
        }
        if (p.x > result.right) {
            result.right = p.x;
        }
        if (p.y < result.top) {
            result.top = p.y;
        }
        if (p.y > result.bottom) {
            result.bottom = p.y;
        }
    }

    return result;
}

void
reset_transform_at_origin(v2l* pan_center, i64* scale, f32* angle)
{
    *pan_center = {};
    *scale = 1024;
    *angle = 0.0f;
}


// Does point p0 with radius r0 contain point p1 with radius r1?
b32
stroke_point_contains_point(v2l p0, i64 r0, v2l p1, i64 r1)
{
    v2l d = p1 - p0;
    // using manhattan distance, less chance of overflow. Still works well enough for this case.
    u64 m = (u64)MLT_ABS(d.x) + MLT_ABS(d.y) + r1;
    //i32 m = magnitude_i(d) + r1;
    b32 contained = false;
    if ( r0 >= 0 ) {
        contained = (m < (u64)r0);
    } else {
        contained = true;
    }
    return contained;
}

Rect
bounding_box_for_stroke(Stroke* stroke)
{
    Rect bb = bounding_rect_for_points(stroke->points, stroke->num_points);
    Rect bb_enlarged = rect_enlarge(bb, stroke->brush.radius);
    return bb_enlarged;
}

Rect
bounding_box_for_last_n_points(Stroke* stroke, i32 last_n)
{
    i32 forward = max(stroke->num_points - last_n, 0);
    i32 num_points = min(last_n, stroke->num_points);
    Rect bb = bounding_rect_for_points(stroke->points + forward, num_points);
    Rect bb_enlarged = rect_enlarge(bb, stroke->brush.radius);
    return bb_enlarged;
}

Rect
canvas_rect_to_raster_rect(CanvasView* view, Rect canvas_rect)
{
    Rect raster_rect;
    raster_rect.bot_right = canvas_to_raster(view, canvas_rect.bot_right);
    raster_rect.top_left = canvas_to_raster(view, canvas_rect.top_left);
    return raster_rect;
}


namespace layer
{
    LayerGroup*
    find_group(LayerGroup* groups, i32 id)
    {
        for ( LayerGroup* group = groups; group; group = group->next ) {
            if ( group->id == id ) { return group; }
            if ( LayerGroup* found = find_group(group->children, id) ) { return found; }
        }
        return NULL;
    }

    i32
    group_count(LayerGroup* groups)
    {
        i32 count = 0;
        for ( LayerGroup* group = groups; group; group = group->next ) {
            count += 1 + group_count(group->children);
        }
        return count;
    }

    i32
    group_depth(LayerGroup* groups)
    {
        i32 depth = 0;
        for ( LayerGroup* group = groups; group; group = group->next ) {
            depth = max(depth, 1 + group_depth(group->children));
        }
        return depth;
    }

    i64
    count_strokes(Layer* root)
    {
        i64 count = 0;
        for ( Layer *layer = root;
              layer != NULL;
              layer = layer->next ) {
            count += layer->strokes.count;
        }
        return count;
    }

    Layer*
    get_topmost(Layer* root)
    {
        Layer* layer = root;
        while ( layer->next ) {
            layer = layer->next;
        }
        return layer;
    }
    Layer*
    get_by_id(Layer* root_layer, i32 id)
    {
        Layer* l = NULL;
        for ( Layer* layer = root_layer; layer; layer = layer->next ) {
            if ( layer->id == id ) {
                l = layer;
            }
        }
        return l;
    }

    // Push stroke at the top of the current layer
    Stroke*
    layer_push_stroke(Layer* layer, Stroke stroke)
    {
        push(&layer->strokes, stroke);
        return peek(&layer->strokes);
    }

    b32
    layer_has_blur_effect(Layer* layer)
    {
        b32 result = false;
        for ( LayerEffect* e = layer->effects; e != NULL; e = e->next ) {
            if ( e->enabled && e->type == LayerEffectType_BLUR ) {
                result = true;
                break;
            }
        }
        return result;
    }


    void
    layer_toggle_visibility(Layer* layer)
    {
        b32 visible = layer->flags & LayerFlags_VISIBLE;
        if ( visible ) {
            layer->flags &= ~LayerFlags_VISIBLE;
        } else {
            layer->flags |= LayerFlags_VISIBLE;
        }
    }

    i32
    number_of_layers(Layer* layer)
    {
        int n = 0;
        while ( layer ) {
            ++n;
            layer = layer->next;
        }
        return n;
    }

}  // namespace layer
