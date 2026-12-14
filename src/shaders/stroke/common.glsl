// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license


// Per-stroke uniforms
uniform vec4 u_brush_color;

// CanvasView elements:
uniform mat2 u_rotation;
uniform mat2 u_rotation_inverse;
uniform vec2  u_pan_center;
uniform ivec2 u_zoom_center;
uniform vec2  u_screen_size;
uniform int   u_scale;
#ifdef TIP_BATCH
uniform vec4 u_shapes[TIP_BATCH];
uniform vec4 u_grid;
float u_radius;
int u_shape;
vec2 u_shape_axis;
float u_shape_aspect;

void set_shape(int slot)
{
    vec4 shape = u_shapes[slot];
    u_radius = shape.w;
    u_shape_axis = shape.xy;
    u_shape_aspect = shape.z;
    u_shape = shape.z > 0.0 ? 3 : 0;
}
#else
uniform float u_radius;

// Brush shape. 0: round. 1: rectangle with its long half-extent along u_shape_axis (canvas space).
// For rectangles u_radius is the long half-extent and u_shape_aspect the short/long ratio.
uniform int   u_shape;
uniform vec2  u_shape_axis;
uniform float u_shape_aspect;
#endif
uniform float u_size_min;       // Minimum size fraction when pressure controls size.
uniform int   u_size_pressure;  // 0: pressure does not change the brush size.
uniform int   u_dynamic_angle;
uniform float u_corner_radius;
uniform int   u_bristle;

vec2
canvas_to_raster_gl(vec2 cp)
{
    vec2 xy = (cp - u_pan_center) / u_scale;

    vec2 rp = ( (u_rotation_inverse * xy) + u_zoom_center ) / u_screen_size;

    // rp in [0, 1]x[0, 1]

    rp *= 2.0;
    rp -= 1.0;
    /* // rp in [-1, 1]x[-1, 1] */

    rp.y *= -1.0;

    return vec2(rp);
}

vec2
raster_to_canvas_gl(vec2 raster_point)
{
    vec2 canvas_point = (u_rotation * (raster_point - u_zoom_center) * u_scale) + vec2(u_pan_center);

    return canvas_point;
}

// Rectangle space: scaled so the rectangle becomes a square and its half-extent is
// u_radius * pressure * u_shape_aspect, with 1 unit = 1 canvas unit along the short axis.
vec2
shape_q(vec2 v)
{
    return vec2(dot(v, u_shape_axis) * u_shape_aspect,
                dot(v, vec2(-u_shape_axis.y, u_shape_axis.x)));
}

// Chebyshev distance from p to the segment ab in rectangle space. Returns (distance, closest t).
// (No out parameters: the shader prelude defines 'out' away on the GLSL 1.20 path.)
// The distance along the segment is convex and piecewise linear, so the minimum is at an endpoint
// or at one of the points where a coordinate crosses zero or the two coordinates are equal in size.
vec2
rect_metric_axis(vec2 p, vec2 a, vec2 b, vec2 axis)
{
    vec2 normal = vec2(-axis.y, axis.x);
    vec2 d0 = vec2(dot(p - a, axis) * u_shape_aspect, dot(p - a, normal));
    vec2 e = vec2(dot(b - a, axis) * u_shape_aspect, dot(b - a, normal));
    if ( u_shape == 3 ) {
        float t = clamp(dot(d0, e) / max(dot(e, e), 1e-20), 0.0, 1.0);
        return vec2(length(d0 - t * e), t);
    }
    float ts[6];
    ts[0] = 0.0;
    ts[1] = 1.0;
    ts[2] = abs(e.x) > 1e-6 ? d0.x / e.x : 0.0;
    ts[3] = abs(e.y) > 1e-6 ? d0.y / e.y : 0.0;
    float s = e.x - e.y;
    ts[4] = abs(s) > 1e-6 ? (d0.x - d0.y) / s : 0.0;
    s = e.x + e.y;
    ts[5] = abs(s) > 1e-6 ? (d0.x + d0.y) / s : 0.0;
    float best = 1e30;
    float t_best = 0.0;
    for ( int i = 0; i < 6; ++i ) {
        float t = clamp(ts[i], 0.0, 1.0);
        vec2 d = d0 - t * e;
        float f = max(abs(d.x), abs(d.y));
        if ( f < best ) {
            best = f;
            t_best = t;
        }
    }
    return vec2(best, t_best);
}

vec2
rect_metric(vec2 p, vec2 a, vec2 b, float angle_a, float angle_b)
{
    if ( u_dynamic_angle == 0 ) { return rect_metric_axis(p, a, b, u_shape_axis); }
    float delta = mod(angle_b - angle_a + 1.570796327, 3.141592654) - 1.570796327;
    if ( abs(delta) < 0.00001 ) {
        return rect_metric_axis(p, a, b, vec2(cos(angle_a), sin(angle_a)));
    }
    int pieces = int(clamp(ceil(abs(delta) / 0.196349541), 1.0, 8.0));
    vec2 best = vec2(1e30, 0.0);
    for ( int i = 0; i < 8; ++i ) {
        if ( i >= pieces ) { break; }
        float t0 = float(i) / float(pieces);
        float t1 = float(i + 1) / float(pieces);
        float angle = angle_a + delta * (t0 + t1) * 0.5;
        vec2 axis = vec2(cos(angle), sin(angle));
        vec2 candidate = rect_metric_axis(p, mix(a, b, t0), mix(a, b, t1), axis);
        if ( candidate.x < best.x ) { best = vec2(candidate.x, mix(t0, t1, candidate.y)); }
    }
    for ( int i = 0; i < 2; ++i ) {
        float t = float(i);
        float angle = angle_a + delta * t;
        vec2 candidate = rect_metric_axis(p, mix(a, b, t), mix(a, b, t), vec2(cos(angle), sin(angle)));
        if ( candidate.x < best.x ) { best = vec2(candidate.x, t); }
    }
    return best;
}

vec2
bristle_metric(vec2 p, vec2 a, vec2 b, float angle_a, float angle_b)
{
    if (u_shape == 3) { return rect_metric(p, a, b, angle_a, angle_b); }
    vec2 ab = b - a;
    float t = clamp(dot(p - a, ab) / max(dot(ab, ab), 1e-20), 0.0, 1.0);
    return vec2(length(p - mix(a, b, t)), t);
}

float
bristle_pixel_metric(vec2 p, vec2 a, vec2 b, float angle_a, float angle_b, vec2 metric)
{
    if (u_shape != 3) { return float(u_scale); }
    vec2 axis = u_shape_axis;
    if (u_dynamic_angle != 0) {
        float delta = mod(angle_b - angle_a + 1.570796327, 3.141592654) - 1.570796327;
        float angle = angle_a + delta * metric.y;
        axis = vec2(cos(angle), sin(angle));
    }
    vec2 normal = vec2(-axis.y, axis.x);
    vec2 offset = p - mix(a, b, metric.y);
    vec2 local = vec2(dot(offset, axis) * u_shape_aspect, dot(offset, normal));
    float magnitude = length(local);
    if (magnitude > max(0.0001, float(u_scale) * 0.0001)) {
        local /= magnitude;
    } else {
        vec2 motion = vec2(dot(b - a, axis) * u_shape_aspect, dot(b - a, normal));
        float motion_length = length(motion);
        if (motion_length <= 0.0001) { return float(u_scale); }
        local = vec2(-motion.y, motion.x) / motion_length;
    }
    return max(length(axis * (local.x * u_shape_aspect) + normal * local.y) * float(u_scale), 0.001);
}
// A rounded tip is an inset box expanded by a disk. Along a fixed-axis
// segment, the center, box extents and disk radius are all linear in t.
float
rounded_rect_at(vec2 offset, vec2 motion, vec2 inset, vec2 inset_change,
                float corner, float corner_change, float t)
{
    t = clamp(t, 0.0, 1.0);
    vec2 d = abs(offset + motion * t) - (inset + inset_change * t);
    return length(max(d, vec2(0.0))) + min(max(d.x, d.y), 0.0) - (corner + corner_change * t);
}

float
rounded_rect_axis(vec2 p, vec2 a, vec2 b, vec2 axis, vec2 radius)
{
    vec2 normal = vec2(-axis.y, axis.x);
    vec2 offset = vec2(dot(p - a, axis), dot(p - a, normal));
    vec2 motion = vec2(dot(a - b, axis), dot(a - b, normal));
    float corner_ratio = u_shape_aspect * u_corner_radius;
    vec2 inset_ratio = vec2(1.0, u_shape_aspect) - vec2(corner_ratio);
    float radius_change = radius.y - radius.x;
    vec2 inset = inset_ratio * radius.x;
    vec2 inset_change = inset_ratio * radius_change;
    float corner = corner_ratio * radius.x;
    float corner_change = corner_ratio * radius_change;

    float best = min(rounded_rect_at(offset, motion, inset, inset_change, corner, corner_change, 0.0),
                     rounded_rect_at(offset, motion, inset, inset_change, corner, corner_change, 1.0));
    if ( abs(motion.x) > 1e-6 ) {
        best = min(best, rounded_rect_at(offset, motion, inset, inset_change, corner, corner_change, -offset.x / motion.x));
    }
    if ( abs(motion.y) > 1e-6 ) {
        best = min(best, rounded_rect_at(offset, motion, inset, inset_change, corner, corner_change, -offset.y / motion.y));
    }
    // Face regions are linear. The minimum lies at a region boundary or
    // at a stationary point of the Euclidean corner distance.
    for ( int i = 0; i < 4; ++i ) {
        vec2 side = vec2(i < 2 ? -1.0 : 1.0, (i == 0 || i == 2) ? -1.0 : 1.0);
        vec2 d = side * offset - inset;
        vec2 v = side * motion - inset_change;
        if ( abs(v.x) > 1e-6 ) {
            best = min(best, rounded_rect_at(offset, motion, inset, inset_change, corner, corner_change, -d.x / v.x));
        }
        if ( abs(v.y) > 1e-6 ) {
            best = min(best, rounded_rect_at(offset, motion, inset, inset_change, corner, corner_change, -d.y / v.y));
        }
        if ( abs(v.x - v.y) > 1e-6 ) {
            best = min(best, rounded_rect_at(offset, motion, inset, inset_change, corner, corner_change,
                                            (d.y - d.x) / (v.x - v.y)));
        }
        float speed = length(v);
        if ( speed > abs(corner_change) + 1e-6 ) {
            vec2 direction = v / speed;
            float perpendicular = abs(dot(d, vec2(-direction.y, direction.x)));
            float slope = corner_change / speed;
            float t = (-dot(d, direction) + perpendicular * slope / sqrt(1.0 - slope * slope)) / speed;
            best = min(best, rounded_rect_at(offset, motion, inset, inset_change, corner, corner_change, t));
        }
    }
    return best;
}

float
rounded_rect_distance(vec2 p, vec4 a, vec4 b)
{
    vec2 radius = u_radius * mix(vec2(1.0), mix(vec2(u_size_min), vec2(1.0), vec2(a.z, b.z)),
                                 float(u_size_pressure));
    if ( u_dynamic_angle == 0 ) { return rounded_rect_axis(p, a.xy, b.xy, u_shape_axis, radius); }
    float delta = mod(b.w - a.w + 1.570796327, 3.141592654) - 1.570796327;
    if ( abs(delta) < 0.00001 ) {
        return rounded_rect_axis(p, a.xy, b.xy, vec2(cos(a.w), sin(a.w)), radius);
    }
    int pieces = int(clamp(ceil(abs(delta) / 0.196349541), 1.0, 8.0));
    float best = 1e30;
    for ( int i = 0; i < 8; ++i ) {
        if ( i >= pieces ) { break; }
        float t0 = float(i) / float(pieces);
        float t1 = float(i + 1) / float(pieces);
        float angle = a.w + delta * (t0 + t1) * 0.5;
        best = min(best, rounded_rect_axis(p, mix(a.xy, b.xy, t0), mix(a.xy, b.xy, t1),
                                          vec2(cos(angle), sin(angle)), mix(vec2(radius.x), vec2(radius.y), vec2(t0, t1))));
    }
    best = min(best, rounded_rect_axis(p, a.xy, a.xy, vec2(cos(a.w), sin(a.w)), vec2(radius.x)));
    return min(best, rounded_rect_axis(p, b.xy, b.xy, vec2(cos(b.w), sin(b.w)), vec2(radius.y)));
}
