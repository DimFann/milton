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

double
perspective_motion_alignment(v2l control, v2l origin, v2l point)
{
    const double mx = canvas_coordinate_difference(point.x, origin.x);
    const double my = canvas_coordinate_difference(point.y, origin.y);
    const double movement = sqrt(mx*mx + my*my);
    const double rx = canvas_coordinate_difference(origin.x, control.x);
    const double ry = canvas_coordinate_difference(origin.y, control.y);
    const double radial = sqrt(rx*rx + ry*ry);
    return movement > 0.0 && radial > 0.0
           ? fabs((mx*rx + my*ry) / (movement*radial)) : 0.0;
}

double
perspective_motion_axis_alignment(v2f axis, v2l origin, v2l point)
{
    const double mx = canvas_coordinate_difference(point.x, origin.x);
    const double my = canvas_coordinate_difference(point.y, origin.y);
    const double movement = sqrt(mx*mx + my*my);
    return movement > 0.0 ? fabs((mx*axis.x + my*axis.y) / movement) : 0.0;
}

b32
perspective_horizon_normal(v2l a, v2l b, v2f* result)
{
    const double dx = canvas_coordinate_difference(b.x, a.x);
    const double dy = canvas_coordinate_difference(b.y, a.y);
    const double length = sqrt(dx*dx + dy*dy);
    if ( !(length > 0.0) ) {
        return false;
    }
    *result = v2f{(f32)(-dy / length), (f32)(dx / length)};
    return true;
}

b32
perspective_fixture_center(v2l a, v2l b, v2l* result)
{
    const double dx = canvas_coordinate_difference(b.x, a.x) * 0.5;
    const double dy = canvas_coordinate_difference(b.y, a.y) * 0.5;
    return canvas_add_integral_offset(a.x, trunc(dx), &result->x)
        && canvas_add_integral_offset(a.y, trunc(dy), &result->y);
}

b32
perspective_project_to_axis(v2l origin, v2f axis, v2l point, v2l* result)
{
    const double px = canvas_coordinate_difference(point.x, origin.x);
    const double py = canvas_coordinate_difference(point.y, origin.y);
    const double distance = px*axis.x + py*axis.y;
    return canvas_add_integral_offset(origin.x, round(distance * axis.x), &result->x)
        && canvas_add_integral_offset(origin.y, round(distance * axis.y), &result->y);
}

b32
perspective_fisheye_curve(CanvasView* view, v2l center, v2l radius_point, v2l origin, i32 curve, float horizontal_scalar,
                          float vertical_scalar, PerspectiveFisheyeCurve* result)
{
    v2l center_raster = {}, origin_raster = {}, radius_raster = {};
    if ( !try_canvas_to_raster_with_scale(view, center, view->scale, &center_raster)
         || !try_canvas_to_raster_with_scale(view, radius_point, view->scale, &radius_raster)
         || !try_canvas_to_raster_with_scale(view, origin, view->scale, &origin_raster) ) {
        return false;
    }
    const double radius_x = canvas_coordinate_difference(radius_raster.x, center_raster.x);
    const double radius_y = canvas_coordinate_difference(radius_raster.y, center_raster.y);
    const double radius = sqrt(radius_x*radius_x + radius_y*radius_y);
    if ( !(radius > 0.0) ) { return false; }
    const v2f axis = curve == 0
        ? v2f{(f32)(radius_x / radius), (f32)(radius_y / radius)}
        : v2f{(f32)(-radius_y / radius), (f32)(radius_x / radius)};
    const double scalar = curve == 0 ? clamp((double)horizontal_scalar, -1.0, 1.0)
                                    : clamp((double)vertical_scalar, -1.0, 1.0);
    const double factor = scalar + 1.0;
    const v2f extent = axis * (f32)(radius * factor);
    result->p0 = v2f{(f32)center_raster.x, (f32)center_raster.y} - extent;
    result->p1 = v2f{(f32)center_raster.x, (f32)center_raster.y} + extent;
    const v2f p = {(f32)origin_raster.x, (f32)origin_raster.y};
    const double d = 2.0 * (result->p0.x * (result->p1.y - p.y)
                           + result->p1.x * (p.y - result->p0.y)
                           + p.x * (result->p0.y - result->p1.y));
    if ( fabs(d) < 1e-6 ) {
        result->center = (result->p0 + result->p1) * 0.5f;
        result->radius = 0.0f;
        result->start_angle = 0.0f;
        result->sweep = 0.0f;
    } else {
        const double a2 = DOT(result->p0, result->p0);
        const double b2 = DOT(result->p1, result->p1);
        const double c2 = DOT(p, p);
        result->center = {
            (f32)((a2 * (result->p1.y - p.y)
                   + b2 * (p.y - result->p0.y)
                   + c2 * (result->p0.y - result->p1.y)) / d),
            (f32)((a2 * (p.x - result->p1.x)
                   + b2 * (result->p0.x - p.x)
                   + c2 * (result->p1.x - result->p0.x)) / d),
        };
        result->radius = magnitude(result->p0 - result->center);
        result->start_angle = atan2f(result->p0.y - result->center.y,
                                     result->p0.x - result->center.x);
        const float end_angle = atan2f(result->p1.y - result->center.y,
                                       result->p1.x - result->center.x);
        const float point_angle = atan2f(p.y - result->center.y,
                                         p.x - result->center.x);
        auto positive_angle = [](float value) {
            while ( value < 0.0f ) { value += 2.0f * kPi; }
            return value;
        };
        const float positive_end = positive_angle(end_angle - result->start_angle);
        const float positive_point = positive_angle(point_angle - result->start_angle);
        result->sweep = positive_point <= positive_end
            ? positive_end : positive_end - 2.0f * kPi;
    }
    return true;
}

v2f
perspective_fisheye_curve_point(PerspectiveFisheyeCurve curve, double parameter)
{
    const float t = clamp((f32)parameter, 0.0f, 1.0f);
    if ( curve.sweep == 0.0f ) {
        return curve.p0 + (curve.p1 - curve.p0) * t;
    }
    const float angle = curve.start_angle + curve.sweep * t;
    return curve.center + v2f{cosf(angle), sinf(angle)} * curve.radius;
}

v2f
perspective_fisheye_curve_tangent(PerspectiveFisheyeCurve curve, double parameter)
{
    const float t = clamp((f32)parameter, 0.0f, 1.0f);
    if ( curve.sweep == 0.0f ) { return curve.p1 - curve.p0; }
    const float angle = curve.start_angle + curve.sweep * t;
    return v2f{-sinf(angle), cosf(angle)} * (curve.radius * curve.sweep);
}

static double
perspective_fisheye_nearest_parameter(PerspectiveFisheyeCurve curve, v2f point,
                                      double preferred_parameter)
{
    if ( curve.sweep == 0.0f ) {
        const v2f direction = curve.p1 - curve.p0;
        const double length_squared = DOT(direction, direction);
        return length_squared > 0.0
            ? clamp((double)DOT(point - curve.p0, direction) / length_squared, 0.0, 1.0)
            : 0.0;
    }
    double parameter = clamp(preferred_parameter, 0.0, 1.0);
    double best_distance = DBL_MAX;
    auto consider = [&](double candidate) {
        candidate = clamp(candidate, 0.0, 1.0);
        const v2f p = perspective_fisheye_curve_point(curve, candidate);
        const double dx = (double)p.x - point.x;
        const double dy = (double)p.y - point.y;
        const double distance = dx*dx + dy*dy;
        if ( distance < best_distance ) {
            best_distance = distance;
            parameter = candidate;
        }
    };
    consider(parameter);
    consider(0.0);
    consider(1.0);
    const double angle = atan2((double)point.y - curve.center.y,
                               (double)point.x - curve.center.x);
    // Include both wraps so clockwise arcs and arcs crossing +/-pi use the same projection.
    for ( i32 wrap = -1; wrap <= 1; ++wrap ) {
        consider((angle - curve.start_angle + wrap * 2.0 * (double)kPi) / curve.sweep);
    }
    return parameter;
}

b32
perspective_project_to_fisheye_curve(CanvasView* view, PerspectiveFisheyeCurve fisheye,
                                     v2l point, double preferred_parameter, v2l* result)
{
    v2l point_raster = {};
    if ( !try_canvas_to_raster_with_scale(view, point, view->scale, &point_raster) ) {
        return false;
    }
    const double parameter = perspective_fisheye_nearest_parameter(
        fisheye, {(f32)point_raster.x, (f32)point_raster.y}, preferred_parameter);
    const v2f projected = perspective_fisheye_curve_point(fisheye, parameter);
    v2l raster = {(i64)llround(projected.x), (i64)llround(projected.y)};
    return try_raster_to_canvas_with_scale(view, raster, view->scale, result);
}

b32
perspective_project_to_fisheye(CanvasView* view, v2l center, v2l radius_point, v2l origin, v2l point,
                               i32 curve, float horizontal_scalar, float vertical_scalar, v2l* result)
{
    PerspectiveFisheyeCurve fisheye = {};
    return perspective_fisheye_curve(view, center, radius_point, origin, curve,
                                     horizontal_scalar, vertical_scalar, &fisheye)
        && perspective_project_to_fisheye_curve(view, fisheye, point, 0.5, result);
}

double
perspective_fisheye_alignment(CanvasView* view, v2l center, v2l radius_point, v2l origin, v2l point,
                              i32 curve, float horizontal_scalar, float vertical_scalar)
{
    PerspectiveFisheyeCurve fisheye = {};
    v2l point_raster = {}, origin_raster = {};
    if ( !perspective_fisheye_curve(view, center, radius_point, origin, curve,
                                    horizontal_scalar, vertical_scalar, &fisheye)
         || !try_canvas_to_raster_with_scale(view, point, view->scale, &point_raster)
         || !try_canvas_to_raster_with_scale(view, origin, view->scale, &origin_raster) ) {
        return 0.0;
    }
    const double parameter = perspective_fisheye_nearest_parameter(
        fisheye, {(f32)point_raster.x, (f32)point_raster.y}, 0.5);
    const v2f projected = perspective_fisheye_curve_point(fisheye, parameter);
    const double dx = canvas_coordinate_difference(point_raster.x, origin_raster.x);
    const double dy = canvas_coordinate_difference(point_raster.y, origin_raster.y);
    const double length_squared = dx*dx + dy*dy;
    const double error_x = (double)projected.x - point_raster.x;
    const double error_y = (double)projected.y - point_raster.y;
    return length_squared > 0.0
        ? clamp(1.0 - (error_x*error_x + error_y*error_y) / length_squared, 0.0, 1.0)
        : 0.0;
}

b32
perspective_motion_snaps(v2l control, v2l origin, v2l point, double minimum_motion)
{
    const double mx = canvas_coordinate_difference(point.x, origin.x);
    const double my = canvas_coordinate_difference(point.y, origin.y);
    const double movement = sqrt(mx*mx + my*my);
    return movement >= minimum_motion && perspective_motion_alignment(control, origin, point) >= 0.94;
}

i32
perspective_select_snap_point(const v2l* controls, i32 control_count, v2l origin, v2l point,
                              double minimum_motion, float upward_bias, CanvasView* view)
{
    const double mx = canvas_coordinate_difference(point.x, origin.x);
    const double my = canvas_coordinate_difference(point.y, origin.y);
    if ( sqrt(mx*mx + my*my) < minimum_motion ) { return -1; }

    i32 result = -1;
    double alignments[3] = {-1.0, -1.0, -1.0};
    b32 direction_matches[3] = {false, false, false};
    v2l decision_controls[3] = {};
    for ( i32 i = 0; i < control_count; ++i ) { decision_controls[i] = controls[i]; }
    v2l decision_origin = origin;
    v2l decision_point = point;
    if ( view ) {
        for ( i32 i = 0; i < control_count; ++i ) {
            if ( !try_canvas_to_raster_with_scale(view, controls[i], view->scale,
                                                  &decision_controls[i]) ) {
                decision_controls[i] = controls[i];
            }
        }
        if ( !try_canvas_to_raster_with_scale(view, origin, view->scale, &decision_origin)
             || !try_canvas_to_raster_with_scale(view, point, view->scale, &decision_point) ) {
            decision_origin = origin;
            decision_point = point;
        }
    }

    const double dmx = canvas_coordinate_difference(decision_point.x, decision_origin.x);
    const double dmy = canvas_coordinate_difference(decision_point.y, decision_origin.y);
    double horizon_x = canvas_coordinate_difference(decision_controls[1].x, decision_controls[0].x);
    double horizon_y = canvas_coordinate_difference(decision_controls[1].y, decision_controls[0].y);
    double horizon_length = control_count >= 2 ? sqrt(horizon_x*horizon_x + horizon_y*horizon_y) : 0.0;
    if ( horizon_length > 0.0 ) {
        horizon_x /= horizon_length;
        horizon_y /= horizon_length;
    }
    double normal_x = -horizon_y;
    double normal_y = horizon_x;
    const double origin_from_midpoint_x =
        (canvas_coordinate_difference(decision_origin.x, decision_controls[0].x)
         + canvas_coordinate_difference(decision_origin.x, decision_controls[1].x)) * 0.5;
    const double origin_from_midpoint_y =
        (canvas_coordinate_difference(decision_origin.y, decision_controls[0].y)
         + canvas_coordinate_difference(decision_origin.y, decision_controls[1].y)) * 0.5;
    if ( origin_from_midpoint_x * normal_x + origin_from_midpoint_y * normal_y < 0.0 ) {
        normal_x = -normal_x;
        normal_y = -normal_y;
    }
    const double motion_horizontal = dmx*horizon_x + dmy*horizon_y;
    const double raw_motion_vertical = dmx*normal_x + dmy*normal_y;
    const double upward_shift = (clamp((double)upward_bias, 0.0, 1.0) - 0.5) * 0.7
                                * fabs(motion_horizontal);
    const double motion_vertical = raw_motion_vertical - upward_shift;
    for ( i32 i = 0; i < control_count; ++i ) {
        const double rx = canvas_coordinate_difference(decision_origin.x, decision_controls[i].x);
        const double ry = canvas_coordinate_difference(decision_origin.y, decision_controls[i].y);
        if ( !(sqrt(rx*rx + ry*ry) > 0.0) ) { continue; }
        const double alignment = perspective_motion_alignment(controls[i], origin, point);
        alignments[i] = alignment;
        if ( control_count >= 2 && i < 2 && horizon_length > 0.0 ) {
            const double toward_horizontal = rx*horizon_x + ry*horizon_y;
            double toward_vertical = rx*normal_x + ry*normal_y;
            if ( (motion_horizontal < 0.0 && toward_horizontal > 0.0)
                 || (motion_horizontal > 0.0 && toward_horizontal < 0.0) ) {
                toward_vertical = -toward_vertical;
            }
            if ( fabs(motion_vertical) > 0.1
                 && toward_vertical * motion_vertical > 0.0 ) {
                direction_matches[i] = true;
            }
        }
        if ( alignment > (result >= 0 ? alignments[result] : -1.0) ) {
            result = i;
        }
    }
    if ( control_count >= 2 && result >= 0 && result < 2 ) {
        const i32 other = result == 0 ? 1 : 0;
        const double angular_tie = 0.08
            + 0.30 * clamp((double)upward_bias, 0.0, 1.0);
        if ( alignments[other] >= 0.0
             && alignments[result] - alignments[other] <= angular_tie
             && direction_matches[other] && !direction_matches[result] ) {
            result = other;
        }
    }
    return result;
}

b32
perspective_project_to_line(v2l control, v2l origin, v2l point, v2l* result)
{
    const double dx = canvas_coordinate_difference(origin.x, control.x);
    const double dy = canvas_coordinate_difference(origin.y, control.y);
    const double length_squared = dx*dx + dy*dy;
    if ( !(length_squared > 0.0) ) { return false; }

    const double px = canvas_coordinate_difference(point.x, control.x);
    const double py = canvas_coordinate_difference(point.y, control.y);
    const double t = (px*dx + py*dy) / length_squared;
    return canvas_add_integral_offset(control.x, round(t*dx), &result->x)
        && canvas_add_integral_offset(control.y, round(t*dy), &result->y);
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
