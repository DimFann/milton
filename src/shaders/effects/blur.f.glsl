// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

uniform sampler2D u_canvas;
uniform vec2 u_screen_size;
uniform int u_kernel_size;
uniform int u_direction;
uniform int u_large_kernel;
uniform int u_large_odd;
uniform float u_large_inverse;
uniform float u_large_half_weight;

void
main()
{
    vec2 screen_point = vec2(gl_FragCoord.x, gl_FragCoord.y);
    // LINEAR
    vec2 half_pixel_size = 1 / (2*u_screen_size);
    int n_samples = 0;
    out_color = vec4(0);
    if ( u_large_kernel != 0 ) {
        // Samples beyond the texture clamp to its edge; combine their weights.
        int pos = int(u_direction == 0 ? screen_point.y : screen_point.x);
        int extent = int(u_direction == 0 ? u_screen_size.y : u_screen_size.x);
        int first = 1 - pos;
        int last = extent - 1 - pos;
        int parity = 1 - u_large_odd;
        if ( mod(float(first - parity), 2.0) != 0.0 ) { first += 1; }

        vec2 axis = u_direction == 0 ? vec2(0.0, 1.0) : vec2(1.0, 0.0);
        vec2 low = screen_point / u_screen_size;
        vec2 high = low;
        if ( u_direction == 0 ) { low.y = 0.0; high.y = 1.0; }
        else { low.x = 0.0; high.x = 1.0; }
        vec4 lo = texture(u_canvas, low);
        vec4 hi = texture(u_canvas, high);
        float left_weight = u_large_half_weight
                            + floor(float(u_large_odd + 1 - pos) * 0.5) * u_large_inverse;
        int inside = 0;
        for ( int offset = first; offset <= last; offset += 2 ) {
            vec2 coord = (screen_point + axis * (float(offset) - 0.5)) / u_screen_size;
            vec4 sample = texture(u_canvas, coord);
            out_color += sample * sample;
            inside += 1;
        }
        float right_weight = 1.0 - left_weight - float(inside) * u_large_inverse;
        out_color = sqrt(out_color * u_large_inverse + lo * lo * left_weight + hi * hi * right_weight);
    } else if ( u_kernel_size > 1 ) {
        if ( u_direction == 0 ) {
            for ( int y = -u_kernel_size+1; y < u_kernel_size; y+=2 ) {
                vec2 coord = (screen_point+vec2(0.0,y-0.5)) / u_screen_size;
                vec4 sample = texture(u_canvas, coord);
                out_color += sample * sample;
            }
        } else {
            for ( int x = -u_kernel_size+1; x < u_kernel_size; x+=2 ) {
                vec2 coord = (screen_point+vec2(x-0.5,0.0)) / u_screen_size;
                vec4 sample = texture(u_canvas, coord);
                out_color += sample * sample;
            }
        }
        out_color /= u_kernel_size;
        out_color = sqrt(out_color);
    } else {
        out_color = texture(u_canvas, screen_point / u_screen_size);
    }
}
