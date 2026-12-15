// Copyright (c) 2019 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

in vec4 v_pointa;
in vec4 v_pointb;
in float v_bitmap_phase;
#ifdef TIP_BATCH
in vec3 v_tile;
#endif

uniform float u_opacity_min;
uniform float u_hardness;
uniform float u_master_alpha;
uniform int u_use_pressure;
uniform int u_use_distance;
uniform int u_use_bitmap;
uniform sampler2D u_bitmap_tip;
uniform vec2 u_bitmap_tip_size;
uniform float u_bitmap_spacing;

// Opacity profile across the brush. x is distance / radius in [0, 1].
float
feather(float x, float h)
{
    float core = h * h;
    float t = clamp((x - core) / max(1.0 - core, 0.0001), 0.0, 1.0);
    float g = exp(-4.0 * t * t);
    float g1 = exp(-4.0);
    return (g - g1) / (1.0 - g1);
}

float
bitmap_dab(vec2 offset, float pressure, float t, bool along_stroke)
{
    float size_pressure = mix(1.0, mix(u_size_min, 1.0, pressure), float(u_size_pressure));
    float radius = u_radius * size_pressure;
    if (radius <= 0.0) { return 0.0; }

    // Fit the tip's diagonal inside the brush diameter and preserve its aspect ratio.
    vec2 axis = u_shape_axis;
    if (u_dynamic_angle != 0) {
        float angle = mix(v_pointa.w, v_pointb.w, t);
        axis = vec2(cos(angle), sin(angle));
    }
    vec2 local = vec2(dot(offset, axis), dot(offset, vec2(-axis.y, axis.x)));
    float texels_per_unit = length(u_bitmap_tip_size) / (2.0 * radius);
    vec2 uv = 0.5 + local * texels_per_unit / u_bitmap_tip_size;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) { return 0.0; }

    float footprint = texels_per_unit * float(u_scale);
#if __VERSION__ >= 130
    vec2 tip = textureLod(u_bitmap_tip, uv, log2(max(1.0, footprint))).rg;
#elif defined(GL_ARB_shader_texture_lod)
    vec2 step_uv = footprint / u_bitmap_tip_size;
    vec2 tip = texture2DGradARB(u_bitmap_tip, uv, vec2(step_uv.x, 0.0), vec2(0.0, step_uv.y)).rg;
#else
    vec2 tip = texture2D(u_bitmap_tip, uv).rg;
#endif
    // Taking the strongest dab after averaging each one can lose coverage from
    // different dabs filling different parts of a pixel. Use the second moment
    // to recover some of that coverage where dabs are close and detail is minified.
    float coverage = tip.r;
    if (along_stroke && footprint > 1.0) {
        float overlap = 1.0 - smoothstep(0.4, 1.0, u_bitmap_spacing / radius);
        float minification = smoothstep(1.0, 4.0, footprint);
        coverage = mix(tip.r, max(tip.r, tip.g), overlap * minification);
    }
    float opacity = u_use_pressure != 0 ? mix(u_opacity_min, 1.0, pressure) : 1.0;
    return coverage * opacity * u_master_alpha;
}

float
bitmap_segment(vec2 point, vec2 a, vec2 delta, float segment_length)
{
    float phase = v_bitmap_phase;
    if (segment_length <= 0.0) {
        if (phase > 0.0001 && phase < 0.9999) { return 0.0; }
        float t = v_pointb.z > v_pointa.z ? 1.0 : 0.0;
        return bitmap_dab(point - a, mix(v_pointa.z, v_pointb.z, t), t, false);
    }

    // Visit only dabs within the full-pressure radius of the fragment. Very tight
    // spacing uses the output pixel size and can require more than 101 samples.
    vec2 direction = delta / segment_length;
    vec2 offset = point - a;
    float along = dot(offset, direction);
    if (abs(dot(offset, vec2(-direction.y, direction.x))) > u_radius) { return 0.0; }
    float first = max(0.0, along - u_radius);
    float last = min(segment_length, along + u_radius);
    float stamp = (ceil(first / u_bitmap_spacing + phase - 0.0001) - phase) * u_bitmap_spacing;
    int dab_count = int(clamp(floor((last - stamp) / u_bitmap_spacing + 0.0001) + 1.0, 0.0, 4097.0));
    float opacity = 0.0;
    for (int i = 0; i < dab_count; ++i) {
        float distance_along = stamp + float(i) * u_bitmap_spacing;
        float t = clamp(distance_along / segment_length, 0.0, 1.0);
        float pressure = mix(v_pointa.z, v_pointb.z, t);
        opacity = max(opacity, bitmap_dab(offset - direction * distance_along, pressure, t, true));
        if (opacity >= u_master_alpha) { break; }
    }
    return opacity;
}

void
main()
{
    vec2 pixel = gl_FragCoord.xy;
#ifdef TIP_BATCH
    vec3 tile = floor(v_tile + 0.5);
    pixel -= tile.xy;
    // Geometry clipped at the edge of the view must not touch adjacent tips.
    if (any(lessThan(pixel, vec2(0.0))) || any(greaterThanEqual(pixel, u_grid.zw))) { discard; }
    pixel += u_grid.xy;
    set_shape(int(tile.z));
#endif
    vec2 screen_point = vec2(pixel.x, u_screen_size.y - pixel.y);

    vec2 canvas_point = raster_to_canvas_gl(screen_point);
    vec2 a = v_pointa.xy;
    vec2 b = v_pointb.xy;

    vec2 ab = b - a;
    float len_ab = length(ab);
    if (u_use_bitmap != 0) {
        float opacity = bitmap_segment(canvas_point, a, ab, len_ab);
        if (opacity <= 0.0) { discard; }
        // The stroke accumulator takes the strongest dab and applies stroke opacity once.
        out_color = vec4(opacity, opacity, 0.0, 0.0);
        return;
    }

    if (u_bristle != 0) {
        vec2 center_metric = bristle_metric(canvas_point, a, b, v_pointa.w, v_pointb.w);
        float metric_scale = bristle_pixel_metric(canvas_point, a, b, v_pointa.w, v_pointb.w, center_metric);
        float subpixel_aa = max(metric_scale * 0.5, 0.001);
        float h = clamp((u_hardness - 1.0) / 9.0, 0.0, 1.0);
        float shape_mean = 1.0;
        if (u_use_distance != 0) {
            shape_mean = 0.0;
            for (int k = 0; k < 8; ++k) {
                shape_mean += feather((float(k) + 0.5) / 8.0, h) / 8.0;
            }
        }
        vec2 accumulated = vec2(0.0);
        for (int sy = 0; sy < 2; ++sy) {
            for (int sx = 0; sx < 2; ++sx) {
                vec2 offset = (vec2(float(sx), float(sy)) + 0.5) * 0.5 - 0.5;
                vec2 point = raster_to_canvas_gl(screen_point + offset);
                vec2 metric = bristle_metric(point, a, b, v_pointa.w, v_pointb.w);
                float pressure = mix(v_pointa.z, v_pointb.z, metric.y);
                float radius = u_radius * mix(1.0, mix(u_size_min, 1.0, pressure), float(u_size_pressure));
                if (u_shape == 3) { radius *= u_shape_aspect; }
                if (radius <= 0.0) { continue; }
                float coverage = clamp(0.5 + (radius - metric.x) / subpixel_aa, 0.0, 1.0)
                                 - clamp(0.5 - (radius + metric.x) / subpixel_aa, 0.0, 1.0);
                float t_raw = dot(point - a, ab) / max(dot(ab, ab), 1e-20);
                float cap_pressure = pressure;
                if (t_raw < 0.0) {
                    cap_pressure = clamp(mix(v_pointa.z, v_pointb.z, t_raw), 0.0, v_pointa.z);
                } else if (t_raw > 1.0) {
                    cap_pressure = clamp(mix(v_pointa.z, v_pointb.z, t_raw), 0.0, v_pointb.z);
                }
                float opacity = u_master_alpha * (u_use_pressure != 0
                    ? mix(u_opacity_min, 1.0, cap_pressure) : 1.0);
                float profile_distance = min(metric.x, max(0.0, radius - 0.25 * subpixel_aa));
                float shape = u_use_distance != 0 ? feather(clamp(profile_distance / radius, 0.0, 1.0), h) : 1.0;
                accumulated += coverage * opacity * vec2(shape, sqrt(shape)) / 4.0;
            }
        }
        float center_pressure = mix(v_pointa.z, v_pointb.z, center_metric.y);
        float radius = u_radius * mix(1.0, mix(u_size_min, 1.0, center_pressure), float(u_size_pressure));
        float seg_len = len_ab;
        if (u_shape == 3) {
            radius *= u_shape_aspect;
            seg_len = length(shape_q(ab));
        }
        float weight = min(seg_len, radius) / max(2.0 * radius * shape_mean, 0.0001);
        // Preserve Opacity normally keeps the strongest tip. For fine tips
        // covering different parts of one pixel, store a pressure-limited
        // coverage ceiling in the unused blue channel of the max blend.
        float limit = u_use_pressure != 0 ? mix(u_opacity_min, 1.0, center_pressure) : 1.0;
        // Fade out between half a pixel and one and a half pixels.
        limit *= clamp(1.5 - 2.0 * radius / metric_scale, 0.0, 1.0);
        if (accumulated.x == 0.0) { limit = 0.0; }
        out_color = vec4(accumulated.y, accumulated.x, limit, accumulated.x * weight);
        return;
    }

    float t_raw = dot((canvas_point - a)/len_ab, ab / len_ab);
    float t = clamp(t_raw, 0.0, 1.0);

    float dist;
    float rad;
    float pressure;
    float aa = float(u_scale);
    if ( u_shape == 1 || u_shape == 3 ) {
        // Rectangle: dist and rad are in rectangle space (see rect_metric).
        vec2 rm = rect_metric(canvas_point, a, b, v_pointa.w, v_pointb.w);
        dist = rm.x;
        pressure = mix(v_pointa.z, v_pointb.z, rm.y);
        rad = u_radius * mix(1.0, mix(u_size_min, 1.0, pressure), float(u_size_pressure)) * u_shape_aspect;
        aa = max(length(vec2(dFdx(dist), dFdy(dist))), 0.001);
    } else {
        vec2 stroke_point = mix(a, b, t);
        pressure = mix(v_pointa.z, v_pointb.z, t);
        // Distance between fragment and stroke
        dist = distance(stroke_point, canvas_point);
        rad = u_radius * mix(1.0, mix(u_size_min, 1.0, pressure), float(u_size_pressure));
    }
    float edge = dist - rad;
    bool rounded = u_shape == 1 && u_corner_radius > 0.0;
    if ( rounded ) {
        edge = rounded_rect_distance(canvas_point, v_pointa, v_pointb);
        aa = float(u_scale);
    }
    if (rounded ? edge >= 0.5 * aa : dist >= rad + 0.5 * aa) {
        discard;
    }
    // In the round caps, continue the pressure gradient instead of holding it flat. A flat cap
    // stamps a disc of constant opacity over the neighboring segment, which shows as banding.
    // The extrapolation is capped at the endpoint's pressure so it never exceeds it, which would
    // stamp darker discs whenever pressure is changing.
    float cap_pressure = pressure;
    if (t_raw < 0.0) {
        cap_pressure = clamp(mix(v_pointa.z, v_pointb.z, t_raw), 0.0, v_pointa.z);
    } else if (t_raw > 1.0) {
        cap_pressure = clamp(mix(v_pointa.z, v_pointb.z, t_raw), 0.0, v_pointb.z);
    }
    // Channels (see the blend setup in the renderer):
    //   R (MAX): feathered pressure opacity. It caps the accumulated opacity.
    //   G (MAX): strongest single-segment opacity at this pixel.
    //   A (ADD): arc-length weighted sum of opacities, which fills the gap between nearby passes.
    // The result is max(G, min(A, R)): a re-tread at the same pressure can never exceed R.
    float pressure_opacity = 1.0;
    if (u_use_pressure != 0) {
        pressure_opacity = (1.0 - u_opacity_min) * cap_pressure + u_opacity_min;
    }
    pressure_opacity *= u_master_alpha;
    float h = clamp((u_hardness - 1.0) / 9.0, 0.0, 1.0);
    float shape = 1.0;
    float shape_mean = 1.0;
    if (u_use_distance != 0) {
        float profile = dist / rad;
        // Keep the rectangle's existing hardness profile along the straight edges.
        if ( rounded ) { profile = max(profile, 1.0 + edge / max(rad, 0.0001)); }
        shape = feather(clamp(profile, 0.0, 1.0), h);
        shape_mean = 0.0;
        for (int k = 0; k < 8; ++k) {
            shape_mean += feather((float(k) + 0.5) / 8.0, h) / 8.0;
        }
    }
    float coverage = clamp(0.5 + (rounded ? -edge : rad - dist) / aa, 0.0, 1.0);
    float alpha = coverage * pressure_opacity * shape;

    // Weight so that a straight pass sums to about the single-segment profile.
    float seg_len = len_ab;
    if ( u_shape == 1 || u_shape == 3 ) {
        vec2 eq = shape_q(ab);
        seg_len = u_shape == 3 ? length(eq) : max(abs(eq.x), abs(eq.y));
    }
    float weight = min(seg_len, rad) / max(2.0 * rad * shape_mean, 0.0001);
    // The ceiling is feathered too (with a wider profile than a single segment, so it can fill the
    // gaps between passes). A flat ceiling would show as a hard-edged plateau.
    float ceiling_opacity = coverage * pressure_opacity * sqrt(shape);
    if ( u_shape == 1 ) {
        // The sum channel counts overlapping segments, which changes in steps along a rectangle's
        // slanted edge and shows as a sawtooth. Rectangles use the smooth per-segment max only.
        weight = 0.0;
    }
    out_color = vec4(ceiling_opacity, alpha, 0.0, alpha * weight);
}