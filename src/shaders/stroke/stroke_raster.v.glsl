// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

in vec4 a_position;
in vec4 a_pointa;
in vec4 a_pointb;

out vec4 v_pointa;
out vec4 v_pointb;
out float v_bitmap_phase;

#if STROKE_DEBUG_VIZ
in vec3 a_debug_color;
out vec3 v_debug_color;
#endif

#define MAX_DEPTH_VALUE 1048576.0


// w is zero for pre-expanded geometry, otherwise it is the tip depth.
#ifdef TIP_BATCH
uniform vec4 u_tips[TIP_BATCH];
vec4 u_tip;
out vec3 v_tile;
#else
uniform vec4 u_tip;
#endif
uniform float u_tip_padding;

vec4
tip_endpoint(vec4 point, vec2 low)
{
    vec2 offset = u_tip.xy;
    float angle = point.w + u_tip.z;
    if (u_dynamic_angle != 0) {
        vec2 axis = vec2(cos(point.w), sin(point.w));
        offset = mat2(axis, vec2(-axis.y, axis.x)) * offset;
    }
    if (u_size_pressure != 0) { offset *= mix(u_size_min, 1.0, point.z); }
    offset = sign(offset) * floor(abs(offset) + 0.5);
    return vec4(point.xy + (low + offset), point.z, angle);
}

void
main()
{
#ifdef TIP_BATCH
#if __VERSION__ >= 330
    int slot = gl_InstanceID;
#else
    int slot = gl_InstanceIDARB;
#endif
    // Match the integer tile layout. Bias into each cell so a rounded
    // division cannot send the first tip on a row to the previous row.
    float columns = floor((u_screen_size.x + 0.25) / u_grid.z);
    float row = floor((float(slot) + 0.25) / columns);
    vec2 origin = vec2(float(slot) - row * columns, row) * u_grid.zw;
    v_tile = vec3(origin, float(slot));
    u_tip = u_tips[slot];
    set_shape(slot);
#endif
    if (u_tip.w > 0.0) {
        vec2 corner = sign(a_position.xy);
        vec4 low = abs(a_position) - 1.0;
        v_pointa = tip_endpoint(a_pointa, low.xy);
        v_pointb = tip_endpoint(a_pointb, low.zw);
        vec2 delta = v_pointb.xy - v_pointa.xy;
        vec2 axis = dot(delta, delta) > 0.0 ? normalize(delta) : vec2(1.0, 0.0);
        float radius = u_radius;
        if (u_size_pressure != 0) { radius *= mix(u_size_min, 1.0, max(a_pointa.z, a_pointb.z)); }
        vec2 endpoint = corner.x < 0.0 ? v_pointa.xy : v_pointb.xy;
        vec2 edge = corner.x * axis + corner.y * vec2(axis.y, -axis.x);
        gl_Position = vec4(canvas_to_raster_gl(endpoint + edge * (radius + u_tip_padding)),
                           u_tip.w / MAX_DEPTH_VALUE, 1.0);
#ifdef TIP_BATCH
        gl_Position.xy += 2.0 * (origin - u_grid.xy) / u_screen_size;
#endif
        v_bitmap_phase = 0.0;
        return;
    }
    v_pointa = a_pointa;
    v_pointb = a_pointb;
    v_bitmap_phase = a_position.w;

#if STROKE_DEBUG_VIZ
    v_debug_color = a_debug_color;
#endif
    gl_Position.xy = canvas_to_raster_gl(a_position.xy);
    gl_Position.w = 1;

    gl_Position.z = a_position.z / MAX_DEPTH_VALUE;
}

