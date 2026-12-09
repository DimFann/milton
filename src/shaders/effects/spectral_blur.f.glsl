//  MIT License
//
//  Copyright (c) 2025 Ronald van Wijnen
//
//  Permission is hereby granted, free of charge, to any person obtaining a
//  copy of this software and associated documentation files (the "Software"),
//  to deal in the Software without restriction, including without limitation
//  the rights to use, copy, modify, merge, publish, distribute, sublicense,
//  and/or sell copies of the Software, and to permit persons to whom the
//  Software is furnished to do so, subject to the following conditions:
//
//  The above copyright notice and this permission notice shall be included in
//  all copies or substantial portions of the Software.
//
//  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
//  FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
//  DEALINGS IN THE SOFTWARE.

// RGB reflectance bases and D65 color matching weights reduced to seven bands
// from Spectral.js 3.0.0 (https://github.com/rvanwijnen/spectral.js).

const vec4 w0 = vec4(1.00111566, 1.00080133, 1.00010612, 0.99975659);
const vec4 w1 = vec4(0.99981523, 1.00019368, 1.00047910, 0.00000000);
const vec4 c0 = vec4(0.97435891, 0.98677549, 0.99512042, 0.99538614);
const vec4 c1 = vec4(0.98140843, 0.41280016, 0.02302742, 0.00000000);
const vec4 m0 = vec4(0.98928574, 0.94022045, 0.18731658, 0.02352284);
const vec4 m1 = vec4(0.04734548, 0.61619429, 0.95906337, 0.00000000);
const vec4 y0 = vec4(0.02383300, 0.09257170, 0.76918202, 0.96809978);
const vec4 y1 = vec4(0.98516522, 0.98637885, 0.98514715, 0.00000000);
const vec4 r0 = vec4(0.02731433, 0.01371285, 0.00488888, 0.00457184);
const vec4 r1 = vec4(0.01837766, 0.58744050, 0.97727316, 0.00000000);
const vec4 g0 = vec4(0.01097857, 0.06103436, 0.81336220, 0.97618892);
const vec4 g1 = vec4(0.95209039, 0.38424219, 0.04149828, 0.00000000);
const vec4 b0 = vec4(0.97667715, 0.90870057, 0.23040641, 0.03158568);
const vec4 b1 = vec4(0.01481157, 0.01382181, 0.01525908, 0.00000000);
const vec4 match_r0 = vec4(0.05316852, -0.03173027, -0.19375722, -0.22721152);
const vec4 match_r1 = vec4(0.11630960, 0.74974683, 0.53298905, 0.00000000);
const vec4 match_g0 = vec4(-0.05027331, -0.00524279, 0.19836142, 0.42401309);
const vec4 match_g1 = vec4(0.36002685, 0.11389109, -0.04053190, 0.00000000);
const vec4 match_b0 = vec4(0.39310801, 0.64453605, 0.07604302, -0.03375709);
const vec4 match_b1 = vec4(-0.04601606, -0.02917273, -0.00573430, 0.00000000);

uniform sampler2D u_canvas;
uniform sampler2D u_absorption0;
uniform sampler2D u_mask;
uniform sampler2D u_absorption1;
uniform sampler2D u_residual;
uniform vec2 u_screen_size;
uniform vec2 u_origin;
uniform vec2 u_workspace_size;
uniform int u_group;

vec3 spectral_rgb(vec4 a, vec4 b)
{
    return vec3(dot(a, match_r0) + dot(b, match_r1),
                dot(a, match_g0) + dot(b, match_g1),
                dot(a, match_b0) + dot(b, match_b1));
}

vec4 absorption(vec4 reflectance)
{
    vec4 loss = 1.0 - reflectance;
    return loss * loss / (2.0 * reflectance);
}

vec4 reflectance(vec4 ks)
{
    // Stable form of 1 + K/S - sqrt((K/S)^2 + 2 K/S).
    return 1.0 / (1.0 + ks + sqrt(ks * (ks + 2.0)));
}

struct Pigment {
    vec4 absorption0;
    vec4 absorption1; // The last component is pigment concentration.
    vec4 residual;    // RGB correction and paint opacity.
};

Pigment encode_pigment(vec4 paint)
{
    vec3 rgb = clamp(paint.rgb / max(paint.a, 0.000001), 0.0, 1.0);
    vec3 linear = mix(rgb / 12.92, pow((rgb + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), rgb));
    float white = min(linear.r, min(linear.g, linear.b));
    vec3 p = linear - white;
    float cyan = min(p.g, p.b);
    float magenta = min(p.r, p.b);
    float yellow = min(p.r, p.g);
    vec3 primary = max(p - vec3(max(p.g, p.b), max(p.r, p.b), max(p.r, p.g)), 0.0);

    vec4 r_a = white * w0 + cyan * c0 + magenta * m0 + yellow * y0
             + primary.r * r0 + primary.g * g0 + primary.b * b0;
    vec4 r_b = white * w1 + cyan * c1 + magenta * m1 + yellow * y1
             + primary.r * r1 + primary.g * g1 + primary.b * b1;
    // A small reflectance floor limits absorption for very dark bands.
    r_a = mix(vec4(0.005), vec4(1.0), clamp(r_a, 0.0, 1.0));
    r_b = mix(vec4(0.005), vec4(1.0), clamp(r_b, 0.0, 1.0));
    float concentration = paint.a * sqrt(max(0.025, dot(linear, vec3(0.2126, 0.7152, 0.0722))));
    // Preserve the original RGB when the blur kernel covers a uniform color.
    return Pigment(absorption(r_a) * concentration,
                   vec4(absorption(r_b).xyz * concentration, concentration),
                   vec4((linear - spectral_rgb(r_a, r_b)) * concentration, paint.a));
}

void main()
{
    if (u_group < 3) {
        vec2 canvas_uv = (gl_FragCoord.xy + u_origin) / u_screen_size;
        Pigment paint = encode_pigment(texture(u_canvas, canvas_uv));
        out_color = u_group == 0 ? paint.absorption0 : (u_group == 1 ? paint.absorption1 : paint.residual);
        return;
    }

    vec2 canvas_uv = gl_FragCoord.xy / u_screen_size;
    vec4 original = texture(u_canvas, canvas_uv);
    float strength = texture(u_mask, canvas_uv).a;
    if (strength <= 0.0) {
        out_color = original;
        return;
    }

    Pigment paint = encode_pigment(original);
    vec2 workspace_uv = (gl_FragCoord.xy - u_origin) / u_workspace_size;
    vec4 a = mix(paint.absorption0, texture(u_absorption0, workspace_uv), strength);
    vec4 b = mix(paint.absorption1, texture(u_absorption1, workspace_uv), strength);
    vec4 residual = mix(paint.residual, texture(u_residual, workspace_uv), strength);
    if (b.w <= 0.000001) {
        out_color = vec4(0.0);
        return;
    }

    vec3 linear = spectral_rgb(reflectance(max(a, 0.0) / b.w),
                               reflectance(vec4(max(b.xyz, 0.0) / b.w, 0.0)));
    linear = clamp(linear + residual.rgb / b.w, 0.0, 1.0);
    vec3 rgb = mix(linear * 12.92, 1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055,
                   step(vec3(0.0031308), linear));
    out_color = vec4(rgb * residual.a, residual.a);
}
