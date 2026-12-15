uniform sampler2D u_preview;
uniform sampler2D u_icon;
uniform vec2 u_screen;
uniform vec2 u_saved;
uniform vec2 u_animation;
uniform vec3 u_background;

void main()
{
    vec2 pixel = vec2(gl_FragCoord.x, u_screen.y - gl_FragCoord.y);
    vec2 offset = floor(u_screen * 0.5) - floor(u_saved * 0.5);
    vec2 uv = (pixel - offset) / u_saved;
    float opacity = 1.0 - smoothstep(0.0, 1.0, u_animation.y);
    vec3 color = u_background;
    if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)))) {
        vec2 d = vec2(3.0 * opacity) / u_saved;
        color = texture(u_preview, uv).rgb * 4.0;
        color += texture(u_preview, uv + d).rgb + texture(u_preview, uv - d).rgb;
        color += texture(u_preview, uv + vec2(d.x,-d.y)).rgb + texture(u_preview, uv - vec2(d.x,-d.y)).rgb;
        color *= 0.125;
    }
    float size = clamp(min(u_screen.x, u_screen.y) * 0.085, 52.0, 112.0);
    vec2 local = (pixel - u_screen * 0.5) / size;
    float radius = length(local);
    if (radius < 0.8) {
        color *= 1.0 - 0.22 * (1.0 - smoothstep(0.52, 0.8, radius));
        float disc = 1.0 - smoothstep(0.60, 0.60 + 1.3 / size, radius);
        color = mix(color, vec3(0.065, 0.082, 0.105), 0.88 * disc);
        vec4 mark = texture(u_icon, local + 0.5);
        float fill = 1.0 - smoothstep(u_animation.x - 0.008, u_animation.x + 0.008, mark.r);
        color = mix(color, mix(vec3(0.38, 0.42, 0.46), vec3(0.35, 0.86, 1.0), fill), mark.a);
    }
    out_color = vec4(color * opacity, opacity);
}
