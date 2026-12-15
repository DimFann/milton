uniform sampler2D u_canvas;
uniform sampler2D u_blurred;
uniform sampler2D u_mask;
uniform vec2 u_screen_size;
uniform float u_step;
uniform int u_pass;
uniform vec4 u_preserve_color;
uniform float u_levels;
#ifdef TIP_BATCH
uniform vec4 u_grid;
uniform int u_tip_count;
#else
const int u_tip_count = 1;
#endif

vec4 quantize(vec4 color)
{
    return floor(clamp(color, 0.0, 1.0) * u_levels + 0.5) * (1.0 / u_levels);
}

vec4 preserve(vec4 dst, vec4 src, float limit)
{
    vec4 over = src + dst * (1.0 - src.a);
    float strongest = max(dst.a, src.a);
    // Source-over estimates the union of independent tip footprints.
    // Recover only part of the difference because nearby strands overlap.
    // A zero limit keeps the original max-alpha rule exactly.
    float opacity = strongest + 0.625 * max(0.0, min(over.a, limit) - strongest);
    return over.a > 0.0 ? over * (opacity / over.a) : vec4(0.0);
}

void main()
{
    vec2 uv = gl_FragCoord.xy / u_screen_size;
    if (u_pass == 2) {
        float strength = texture(u_mask, uv).a;
        out_color = mix(texture(u_canvas, uv), texture(u_blurred, uv), strength);
    } else if (u_pass == 4) {
        vec4 dst = texture(u_canvas, uv);
        if (dst.a <= 0.0001) {
            out_color = dst;
        } else {
            float strength = texture(u_mask, uv).a;
            float local_alpha = clamp(texture(u_blurred, uv).a, 0.05, 0.95);
            float alpha = mix(dst.a, local_alpha, strength);
            out_color = vec4(dst.rgb * (alpha / dst.a), alpha);
        }
    } else if (u_pass == 3) {
        out_color = preserve(texture(u_canvas, uv), texture(u_mask, uv), 0.0);
    } else if (u_pass == 5 || u_pass == 6) {
        // One accumulator per tip. Reproduce the normalized texture writes
        // between successive blends, including the original stroke fill.
        vec4 dst = u_pass == 6 ? vec4(0.0) : texture(u_canvas, uv);
        for (int i = 0; i < u_tip_count; ++i) {
            vec2 pos = gl_FragCoord.xy;
#ifdef TIP_BATCH
            if (u_tip_count > 1) {
                // Same row-major layout as stroke_raster.
                float columns = floor((u_screen_size.x + 0.25) / u_grid.z);
                float row = floor((float(i) + 0.25) / columns);
                pos += vec2(float(i) - row * columns, row) * u_grid.zw - u_grid.xy;
            }
#endif
            vec4 info = texture(u_mask, pos / u_screen_size);
            float alpha = max(info.g, min(info.a, info.r));
            vec4 src = quantize(u_preserve_color * alpha);
            dst = preserve(dst, src, info.b * u_preserve_color.a);
            if (i + 1 < u_tip_count) { dst = quantize(dst); }
        }
        out_color = dst;
    } else {
        // Cascaded binomial filters approximate a Gaussian without skipping
        // thin paint when zoom makes the blur radius larger than a few pixels.
        vec2 axis = u_pass == 0 ? vec2(1, 0) : vec2(0, 1);
        vec2 step_uv = axis * u_step / u_screen_size;
        vec2 lo = vec2(0.5) / u_screen_size;
        vec2 hi = vec2(1.0) - lo;
        // Filter premultiplied RGBA together to avoid fringes on transparent paint.
        out_color = texture(u_canvas, uv) * (6.0 / 16.0);
        out_color += texture(u_canvas, clamp(uv - step_uv, lo, hi)) * (4.0 / 16.0);
        out_color += texture(u_canvas, clamp(uv + step_uv, lo, hi)) * (4.0 / 16.0);
        out_color += texture(u_canvas, clamp(uv - 2.0 * step_uv, lo, hi)) * (1.0 / 16.0);
        out_color += texture(u_canvas, clamp(uv + 2.0 * step_uv, lo, hi)) * (1.0 / 16.0);
    }
}
