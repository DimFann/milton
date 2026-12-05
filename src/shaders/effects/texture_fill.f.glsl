// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license


uniform float u_alpha;
uniform int u_preview_background;
uniform vec3 u_background_from;
uniform vec3 u_background_to;

uniform sampler2D u_canvas;
uniform vec2 u_screen_size;

void
main()
{
    vec2 screen_point = vec2(gl_FragCoord.x, gl_FragCoord.y);
    vec2 coord = screen_point / u_screen_size;
    vec4 color = texture(u_canvas, coord);
    if (u_preview_background != 0) {
        float distance_from_background = length(color.rgb - u_background_from);
        float weight = 1.0 - smoothstep(0.0, 0.15, distance_from_background);
        color.rgb = clamp(color.rgb + (u_background_to - u_background_from) * weight, 0.0, 1.0);
    }
    out_color = color;
    out_color *= u_alpha;
}
