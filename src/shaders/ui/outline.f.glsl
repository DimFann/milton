// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

in vec2 v_sizes;

uniform int u_radius;
uniform bool u_fill;
uniform vec4 u_color;
uniform int u_shape;
uniform int u_bristle_count;
uniform vec4 u_bristles[64];
uniform vec4 u_tip_axes[64];
uniform vec2 u_shape_axis;
uniform float u_shape_aspect;
uniform float u_corner_radius;


uniform bool u_use_bitmap;
uniform sampler2D u_bitmap_tip;
uniform vec2 u_bitmap_size;
uniform float u_bitmap_y_sign;

float
bitmap_outline_mask(vec2 uv)
{
    return smoothstep(0.10, 0.22, texture(u_bitmap_tip, uv).r);
}

void
draw_bitmap_outline()
{
    // Use the same aspect-preserving fit as the bitmap stroke shader.
    vec2 local = vec2(dot(v_sizes, u_shape_axis),
                      u_bitmap_y_sign * dot(v_sizes, vec2(-u_shape_axis.y, u_shape_axis.x)));
    vec2 pixel = length(u_bitmap_size) / (2.0 * float(u_radius) * u_bitmap_size);
    vec2 uv = 0.5 + local * pixel;
    float center = bitmap_outline_mask(uv);
    float inner_sample = center;
    float outer_sample = center;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) { continue; }
            vec2 offset = normalize(vec2(float(x), float(y))) * pixel * 1.5;
            float sample_value = bitmap_outline_mask(uv + offset);
            inner_sample = min(inner_sample, sample_value);
            outer_sample = max(outer_sample, sample_value);
        }
    }

    float inner = center * (1.0 - inner_sample);
    float outer = (1.0 - center) * outer_sample;
    float edge = inner + outer;
    if (edge > 0.0) {
        out_color = vec4(vec3(outer), edge);
    } else {
        if (!u_fill) { discard; }
        float coverage = texture(u_bitmap_tip, uv).r;
        if (coverage <= 0.0) { discard; }
        out_color = u_color * coverage;
    }
}


void
main()
{
    if (u_use_bitmap) {
        draw_bitmap_outline();
        return;
    }
    float r = length(v_sizes);
    if ( u_bristle_count > 0 ) {
        vec2 q = vec2(dot(v_sizes, u_shape_axis), dot(v_sizes, vec2(-u_shape_axis.y, u_shape_axis.x)));
        float d = float(u_radius) + 4.0;
        for (int i = 0; i < u_bristle_count; ++i) {
            vec4 tip = u_bristles[i];
            vec2 v = q - tip.xy;
            if (dot(v, v) > (tip.z + 2.0) * (tip.z + 2.0)) { continue; }
            vec2 axis = u_tip_axes[i].xy;
            vec2 local = vec2(dot(v, axis), dot(v, vec2(-axis.y, axis.x)) * tip.w);
            float len = length(local);
            float gradient = length(local * vec2(1.0, tip.w)) / max(len, 0.0001);
            d = min(d, (len - tip.z) / max(gradient, 1.0));
        }
        r = float(u_radius) + d;
    } else if ( u_shape == 1 ) {
        // Rectangle: signed distance to the box, expressed as a radius so the ring logic below is shared.
        vec2 q = vec2(dot(v_sizes, u_shape_axis), dot(v_sizes, vec2(-u_shape_axis.y, u_shape_axis.x)));
        vec2 e = abs(q) - vec2(float(u_radius), float(u_radius) * u_shape_aspect);
        if ( u_corner_radius > 0.0 ) {
            float corner = float(u_radius) * u_shape_aspect * u_corner_radius;
            e += vec2(corner);
            r = float(u_radius) + length(max(e, vec2(0.0))) + min(max(e.x, e.y), 0.0) - corner;
        } else {
            r = float(u_radius) + max(e.x, e.y);
        }
    }

    float girth = u_fill ? 2.0 : 1.5;
    const float ring_alpha = 1.0;

    if ( r <= u_radius
         && r > u_radius - girth ) {
        out_color = vec4(0,0,0,ring_alpha);
    }
    else if ( r < u_radius + girth && r >= u_radius ) {
        out_color = vec4(1,1,1,ring_alpha);
    }
    else if ( u_fill && r < u_radius ) {
        out_color = u_color;
    }
    else {
        discard;
    }
}

