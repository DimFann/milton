// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license


// The triangle, in [-1,1].
uniform vec2 u_pointa;
uniform vec2 u_pointb;
uniform vec2 u_pointc;

uniform vec3 u_color;
uniform vec4 u_bg_color;
uniform vec3 u_canvas_color;
uniform float u_angle;

uniform vec2 u_triangle_point;

#define PICKER_HISTORY_COUNT 10
uniform vec4 u_colors[PICKER_HISTORY_COUNT];
uniform vec4 u_history_layout; // Left, top, square size, and horizontal stride.
uniform float u_history_border;

uniform vec2 u_screen_size;

// Wheel geometry in normalized picker coordinates.
uniform float u_wheel_radius;
uniform float u_wheel_half_width;

// > 0: draw as a translucent overlay with this opacity (Shift+Alt picker). 0: the docked picker.
uniform float u_hud_alpha;

in vec2 v_norm;


#define PI 3.14159

float
radians_to_degrees(float r)
{
    return (180.0 * r) / PI;
}

// http://lolengine.net/blog/2013/07/27/rgb-to-hsv-in-glsl
vec3
hsv2rgb(vec3 c)
{
    vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

vec3
hsv_to_rgb(vec3 hsv)
{
    vec3 rgb;

    float h = hsv.x;
    float s = hsv.y;
    float v = hsv.z;
    float hh = h / 60.0;
    int hi = int(floor(hh));
    float cr = v * s;
    float rem = mod(hh, 2.0);
    float x = cr * (1.0 - abs(rem - 1.0));
    float m = v - cr;

    if( hi == 0 || hi == 6 ) {
        rgb.r = cr;
        rgb.g = x;
        rgb.b = 0;
    }
    if( hi == 1 ) {
        rgb.r = x;
        rgb.g = cr;
        rgb.b = 0;
    }
    if( hi == 2 ) {
        rgb.r = 0;
        rgb.g = cr;
        rgb.b = x;
    }
    if( hi == 3 ) {
        rgb.r = 0;
        rgb.g = x;
        rgb.b = cr;
    }
    if( hi == 4 ) {
        rgb.r = x;
        rgb.g = 0;
        rgb.b = cr;
    }
    if( hi == 5 ) {
        rgb.r = cr;
        rgb.g = 0;
        rgb.b = x;
    }
    rgb.r += m;
    rgb.g += m;
    rgb.b += m;

    return rgb;
}

// Could be called a signed area. `orientation(a, b, c) / 2` is the area of the
// triangle.
// If positive, c is to the left of ab. Negative: right of ab. 0 if
// colinear.
float
orientation(vec2 a, vec2 b, vec2 c)
{
    return (b.x - a.x)*(c.y - a.y) - (c.x - a.x)*(b.y - a.y);
}

bool
is_inside_triangle(vec2 p)
{
    bool is_inside =
           (orientation(u_pointa, u_pointb, p) <= 0) &&
           (orientation(u_pointb, u_pointc, p) <= 0) &&
           (orientation(u_pointc, u_pointa, p) <= 0);
    return is_inside;
}

// Signed distance (positive inside) to coverage, antialiased over one pixel of width `px`.
float
coverage(float d, float px)
{
    return clamp(d / px + 0.5, 0.0, 1.0);
}

// Black-rimmed colour swatch circle.
vec4
swatch(vec4 color, vec2 center, vec3 fill, float px)
{
    const float swatch_radius = 0.17;
    const float rim = 0.02;
    float d = distance(center, v_norm);
    vec4 inner = mix(vec4(0,0,0,1), vec4(fill, 1), coverage(swatch_radius - rim - d, px));
    return mix(color, inner, coverage(swatch_radius - d, px));
}

void
main()
{
    float half_width = u_wheel_half_width;
    float radius = u_wheel_radius;
    // Size of a pixel in normalized picker units.
    float px = max(max(abs(dFdx(v_norm.x)), abs(dFdy(v_norm.y))), 1e-4);

    vec4 color = u_bg_color;
    float dist = distance(vec2(0), v_norm);

    if ( u_history_layout.z > 0.0 ) {
        vec2 p = v_norm - u_history_layout.xy;
        float size = u_history_layout.z;
        float stride = u_history_layout.w;
        if ( p.y >= 0.0 && p.y < size && p.x >= 0.0 && p.x < stride * float(PICKER_HISTORY_COUNT) ) {
            int index = int(p.x / stride);
            float x = p.x - float(index) * stride;
            if ( x < size ) {
                float edge = min(min(x, size - x), min(p.y, size - p.y));
                color = edge < u_history_border ? vec4(0,0,0,1) : mix(u_bg_color, u_colors[index], u_colors[index].a);
            }
        }
    }

    // Wheel
    float wheel_cov = coverage(min(radius + half_width - dist, dist - (radius - half_width)), px);
    if ( wheel_cov > 0.0 ) {
        vec2 n = v_norm;
        float angle = acos(clamp(n.x / max(length(n), 1e-6), -1.0, 1.0));
        if ( v_norm.y > 0 ) {
            angle = (2*PI) - angle;
        }
        vec3 rgb = hsv_to_rgb(vec3(radians_to_degrees(angle), 1.0, 1.0));
        color = mix(color, vec4(rgb, 1), wheel_cov);
    }

    // Triangle
    {
        float da = -orientation(u_pointa, u_pointb, v_norm) / max(distance(u_pointa, u_pointb), 1e-6);
        float db = -orientation(u_pointb, u_pointc, v_norm) / max(distance(u_pointb, u_pointc), 1e-6);
        float dc = -orientation(u_pointc, u_pointa, v_norm) / max(distance(u_pointc, u_pointa), 1e-6);
        float tri_cov = coverage(min(min(da, db), dc), px);
        if ( tri_cov > 0.0 ) {
            float area = orientation(u_pointa, u_pointb, u_pointc);
            // White and pure hue are the two non-black barycentric contributions.
            float white_weight = clamp(orientation(u_pointb, u_pointc, v_norm) / area, 0.0, 1.0);
            float hue_weight = clamp(orientation(u_pointa, u_pointb, v_norm) / area, 0.0, 1.0);
            vec3 pure_color = hsv_to_rgb(vec3(u_angle,1.0,1.0));
            vec3 tri = clamp(vec3(white_weight) + hue_weight * pure_color, 0.0, 1.0);
            color = mix(color, vec4(tri, 1.0), tri_cov);
        }
    }

    // Chosen colour at the bottom right, canvas background colour at the bottom left; both clear
    // of the wheel (outer edge at 0.9375) and inside the picker's bounds. Keep in sync with gui.cc.
    if ( u_hud_alpha <= 0.0 ) {
        color = swatch(color, vec2(0.80, 0.80), u_color, px);
        color = swatch(color, vec2(-0.80, 0.80), u_canvas_color, px);
    }

    // Selected point in the triangle: an inverted ring.
    {
        float d = distance(v_norm, u_triangle_point);
        const float point_radius = 0.05;
        const float girth = 0.01;
        float ring = coverage(girth - abs(d - point_radius), px);
        color.rgb = mix(color.rgb, vec3(1.0) - color.rgb, ring);
        color.a = max(color.a, ring);
    }

    // Hue indicator: a white-and-black ring on the wheel at the selected hue.
    {
        float a = u_angle * PI / 180.0;
        vec2 hue_pos = radius * vec2(cos(a), -sin(a));
        float dh = distance(v_norm, hue_pos);
        float hr = half_width * 0.85;
        vec3 base = color.rgb;
        vec3 ring = mix(vec3(1.0), vec3(0.0), coverage(hr - 0.02 - dh, px));
        ring = mix(ring, base, coverage(hr - 0.04 - dh, px));
        color.rgb = mix(base, ring, coverage(hr - dh, px));
        color.a = max(color.a, coverage(hr - dh, px));
    }

    // HUD mode: the background is transparent, so `color` is already premultiplied.
    if ( u_hud_alpha > 0.0 ) {
        color *= u_hud_alpha;
    }

    out_color = color;
}
