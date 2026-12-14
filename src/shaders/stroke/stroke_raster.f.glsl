// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

in vec4 v_pointa;
in vec4 v_pointb;

// 0: opaque core only. 1: anti-aliased rim only.
uniform int u_aa_rim;

void
main()
{
    vec2 screen_point = vec2(gl_FragCoord.x, u_screen_size.y - gl_FragCoord.y);

    vec2 canvas_point = raster_to_canvas_gl(screen_point);
    vec2 a = v_pointa.xy;
    vec2 b = v_pointb.xy;

    vec2 ab = b - a;
    float len_ab = length(ab);

    float coverage;
    if (u_bristle != 0) {
        vec2 center_metric = bristle_metric(canvas_point, a, b, v_pointa.w, v_pointb.w);
        float metric_scale = bristle_pixel_metric(canvas_point, a, b, v_pointa.w, v_pointb.w, center_metric);
        float subpixel_aa = max(metric_scale * 0.5, 0.001);
        coverage = 0.0;
        for (int sy = 0; sy < 2; ++sy) {
            for (int sx = 0; sx < 2; ++sx) {
                vec2 offset = (vec2(float(sx), float(sy)) + 0.5) * 0.5 - 0.5;
                vec2 point = raster_to_canvas_gl(screen_point + offset);
                vec2 metric = bristle_metric(point, a, b, v_pointa.w, v_pointb.w);
                float pressure = mix(v_pointa.z, v_pointb.z, metric.y);
                float radius = u_radius * mix(1.0, mix(u_size_min, 1.0, pressure), float(u_size_pressure));
                if (u_shape == 3) { radius *= u_shape_aspect; }
                coverage += (clamp(0.5 + (radius - metric.x) / subpixel_aa, 0.0, 1.0)
                             - clamp(0.5 - (radius + metric.x) / subpixel_aa, 0.0, 1.0)) / 4.0;
            }
        }
    } else {
    float dist;
    float aa = float(u_scale);
    if ( u_shape == 1 && u_corner_radius > 0.0 ) {
        dist = rounded_rect_distance(canvas_point, v_pointa, v_pointb);
    } else if ( u_shape == 1 || u_shape == 3 ) {
        vec2 rm = rect_metric(canvas_point, a, b, v_pointa.w, v_pointb.w);
        float metric = rm.x;
        float pressure = mix(v_pointa.z, v_pointb.z, rm.y);
        dist = metric - u_radius * mix(1.0, mix(u_size_min, 1.0, pressure), float(u_size_pressure)) * u_shape_aspect;
        aa = max(length(vec2(dFdx(metric), dFdy(metric))), 0.001);
    } else {
        float t = clamp(dot((canvas_point - a)/len_ab, ab / len_ab), 0.0, 1.0);
        vec2 stroke_point = mix(a, b, t);
        float pressure = mix(v_pointa.z, v_pointb.z, t);
        // Distance between fragment and stroke
        dist = distance(stroke_point, canvas_point) - u_radius * mix(1.0, mix(u_size_min, 1.0, pressure), float(u_size_pressure));
    }

    coverage = clamp(0.5 - dist / aa, 0.0, 1.0);
    }
    if ( u_aa_rim == 0 ) {
        if ( coverage < 1.0 ) {
            discard;
        }
        out_color = u_brush_color;
    } else {
        if ( coverage <= 0.0 || coverage >= 1.0 ) {
            discard;
        }
        out_color = u_brush_color * coverage;
    }
}