uniform sampler2D u_canvas;
uniform sampler2D u_blurred;
uniform sampler2D u_mask;
uniform vec2 u_screen_size;
uniform float u_step;
uniform int u_pass;
uniform vec4 u_preserve_color;
uniform float u_levels;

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
    } else if (u_pass == 3 || u_pass == 5) {
        // Preserve opacity: the color of a normal over-blend at alpha max(layer, stroke).
        vec4 dst = texture(u_canvas, uv);
        vec4 src = texture(u_mask, uv);
        if (u_pass == 5) {
            // Resolve stroke_info as in stroke_fill and retain the normalized
            // intermediate texture's precision before compositing each tip.
            float alpha = max(src.g, min(src.a, src.r));
            vec4 scaled = clamp(u_preserve_color * alpha, 0.0, 1.0) * u_levels;
            src = floor(scaled + 0.5) * (1.0 / u_levels);
        }
        vec4 over = src + dst * (1.0 - src.a);
        out_color = over.a > 0.0 ? over * (max(dst.a, src.a) / over.a) : vec4(0.0);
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
