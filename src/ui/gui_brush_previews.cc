static void gui_brush_preview_slider(MiltonSettings* settings, bool compact = false);

static GLuint
gui_upload_thumbnail(const u8* pixels, int size, GLuint texture = 0)
{
    if (vulkan_presenter.renderer) {
        if (!texture) texture = vulkan_presenter.next_icon++;
        vulkan_presenter.upload(texture,pixels,size,size);
        return texture;
    }
    GLint previous_texture = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_texture);
    if ( !texture ) { glGenTextures(1, &texture); }
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, previous_texture);
    return texture;
}

// Full-pressure stamp in units of the long radius. Match the distance profile
// and feather function in stroke_info.f.glsl, including the rounded corners.
static f32
gui_stamp_coverage(const NamedBrushPreset& p, f32 x, f32 y)
{
    f32 profile;
    if ( p.shape == BrushShape_RECTANGLE ) {
        const f32 aspect = clamp(p.shape_aspect, 0.05f, 1.0f);
        profile = max(fabsf(x), fabsf(y) / aspect);
        if ( p.corner_radius > 0 ) {
            const f32 corner = p.corner_radius * aspect;
            const f32 dx = max(0.0f, fabsf(x) - 1.0f + corner);
            const f32 dy = max(0.0f, fabsf(y) - aspect + corner);
            if ( dx > 0 && dy > 0 ) {
                const f32 edge = sqrtf(dx*dx + dy*dy) - corner;
                profile = max(profile, 1.0f + edge / aspect);
            }
        }
    } else if ( p.shape == BrushShape_BRISTLE ) {
        profile = 1;
        for ( i32 i = 0; i < p.bristles.count; ++i ) {
            const Speckle& tip = p.bristles.tips[i];
            const f32 dx = x * 1000 - tip.x;
            const f32 dy = y * 1000 - tip.y * p.shape_aspect;
            const f32 c = cosf(tip.radians()), s = sinf(tip.radians());
            const f32 u = (dx*c + dy*s) / tip.radius;
            const f32 v = (dy*c - dx*s) / (tip.minor ? tip.minor : tip.radius);
            profile = min(profile, sqrtf(u*u + v*v));
        }
    } else {
        profile = sqrtf(x*x + y*y);
    }
    if ( profile >= 1.0f ) { return 0; }
    const f32 h = clamp((p.hardness - 1.0f) / (k_max_hardness - 1.0f), 0.0f, 1.0f);
    if ( profile <= h*h ) { return 1; }
    const f32 t = (profile - h*h) / (1.0f - h*h);
    const f32 cutoff = expf(-4.0f);
    return (expf(-4.0f*t*t) - cutoff) / (1.0f - cutoff);
}

static GLuint
gui_stamp_texture(int index, const NamedBrushPreset& p)
{
    // Reuse each library slot even after a preset is overwritten or removed.
    // Angle and opacity are applied at draw time.
    struct Stamp {
        GLuint texture;
        i32 shape;
        f32 aspect, corner, hardness;
        SpeckleMap bristles;
    };
    static Stamp stamps[MAX_BRUSH_PRESETS] = {};
    Stamp& stamp = stamps[index];
    if ( stamp.texture && stamp.shape == p.shape && stamp.aspect == p.shape_aspect
         && stamp.corner == p.corner_radius && stamp.hardness == p.hardness
         && (p.shape != BrushShape_BRISTLE || speckle_map_equal(stamp.bristles, p.bristles)) ) {
        return stamp.texture;
    }

    constexpr int size = 64; // Cache at the largest display size.
    constexpr f32 radius = size * 5.0f / 12.0f;
    u8 pixels[size * size * 4];
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            // Subpixel samples keep very thin, soft tips visible.
            f32 coverage = 0;
            for (int j = 0; j < 4; ++j) {
                for (int i = 0; i < 4; ++i) {
                    coverage += gui_stamp_coverage(p, (x + (i + 0.5f)/4 - size/2) / radius,
                                                      (y + (j + 0.5f)/4 - size/2) / radius);
                }
            }
            u8* pixel = pixels + 4 * (y * size + x);
            pixel[0] = pixel[1] = pixel[2] = 255;
            pixel[3] = (u8)(coverage * (255.0f / 16) + 0.5f);
        }
    }
    stamp = {gui_upload_thumbnail(pixels, size, stamp.texture), p.shape, p.shape_aspect,
             p.corner_radius, p.hardness, p.bristles};
    return stamp.texture;
}

static bool
gui_preset_preview(int index, const NamedBrushPreset& p, f32 side)
{
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton("##stamp", ImVec2(side, side));
    if ( !ImGui::IsItemVisible() ) { return pressed; }
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 end = pos + ImVec2(side, side);
    draw->AddRectFilled(pos, end, ImGui::GetColorU32(ImGuiCol_FrameBg));

    // Fit the diagonal at the saved angle, independent of live pen tilt.
    const bool rect = p.shape == BrushShape_RECTANGLE;
    const f32 aspect = rect ? clamp(p.shape_aspect, 0.05f, 1.0f) : 0.0f;
    const f32 angle = p.shape != BrushShape_ROUND ? p.shape_angle * 3.14159265f / 180.0f : 0;
    const f32 radius = side * 0.5f / sqrtf(1.0f + aspect*aspect);
    const ImVec2 center = (pos + end) * 0.5f;
    const ImVec2 u(cosf(angle) * radius, sinf(angle) * radius);
    const ImVec2 v(-u.y, u.x);
    draw->AddImageQuad(gui_texture_id(gui_stamp_texture(index, p)),
                       center - u - v, center + u - v, center + u + v, center - u + v,
                       ImVec2(0, 0), ImVec2(1, 0), ImVec2(1, 1), ImVec2(0, 1),
                       ImGui::GetColorU32(ImGuiCol_Text, clamp(p.alpha, 0.0f, 1.0f)));
    draw->AddRect(pos, end, ImGui::GetColorU32(ImGuiCol_Text, hovered ? 1.0f : 0.5f));
    if ( hovered ) { ImGui::SetTooltip(loc(TXT_ui_use_s), p.name); }
    return pressed;
}
