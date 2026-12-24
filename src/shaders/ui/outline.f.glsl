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


void
main()
{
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

