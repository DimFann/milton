// Portions from upstream src/renderer.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

// Each backend owns a bounded cache of bitmap tip textures.
static void
gpu_release_bitmap_textures(RenderBackend* r)
{
    if ( r->brush_outline_tip.texture ) { glDeleteTextures(1, &r->brush_outline_tip.texture); }
    r->brush_outline_tip = {};
    r->brush_outline_bitmap = false;
    for (BitmapTipTexture& entry : r->bitmap_textures) {
        if ( entry.texture ) { glDeleteTextures(1, &entry.texture); }
        entry = {};
    }
}

static const u8*
bitmap_mip_with_edge_bleed(const u8* pixels, i32 width, i32 height, std::vector<u8>* buffer)
{
    const i32 short_edge = min(width, height);
    if ( short_edge <= 3 ) { return pixels; }

    // Feather one texel outward along the four sides. The smallest mips keep
    // their average coverage, where dilation would fill most of the tip.
    const f32 strength = 0.30f * min(1.0f, (short_edge - 3) / 5.0f);
    buffer->resize((size_t)width * height * 2);
    for (i32 y = 0; y < height; ++y) {
        for (i32 x = 0; x < width; ++x) {
            const size_t index = 2 * ((size_t)y * width + x);
            const size_t left = 2 * ((size_t)y * width + max(0, x - 1));
            const size_t right = 2 * ((size_t)y * width + min(width - 1, x + 1));
            const size_t top = 2 * ((size_t)max(0, y - 1) * width + x);
            const size_t bottom = 2 * ((size_t)min(height - 1, y + 1) * width + x);
            for (i32 channel = 0; channel < 2; ++channel) {
                const int center = pixels[index + channel];
                const int neighbor = max(max(pixels[left + channel], pixels[right + channel]),
                                         max(pixels[top + channel], pixels[bottom + channel]));
                (*buffer)[index + channel] = (u8)(center + lroundf(strength * max(0, neighbor - center)));
            }
        }
    }
    return buffer->data();
}

static void
gpu_upload_bitmap_texture(GLuint texture, i32 width, i32 height, const u8* pixels, bool stroke_tip)
{
    glBindTexture(GL_TEXTURE_2D, texture);
    GLint alignment = 0;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    int level = 0;
    const int channels = stroke_tip ? 2 : 1;
    const GLenum format = stroke_tip ? GL_RG : GL_RED;
    const GLenum internal = stroke_tip ? GL_RG8 : GL_R8;
    std::vector<u8> mip;
    if ( stroke_tip ) {
        mip.resize((size_t)width * height * channels);
        for (size_t i = 0; i < (size_t)width * height; ++i) {
            mip[2 * i] = mip[2 * i + 1] = pixels[i];
        }
        pixels = mip.data();
    }
    std::vector<u8> feathered;
    for (;;) {
        // Downsample from the unmodified mip so the bleed never accumulates.
        const u8* upload = stroke_tip && level > 0
                         ? bitmap_mip_with_edge_bleed(pixels, width, height, &feathered) : pixels;
        glTexImage2D(GL_TEXTURE_2D, level, internal, width, height, 0, format, GL_UNSIGNED_BYTE, upload);
        if ( width == 1 && height == 1 ) { break; }
        const int next_width = max(width / 2, 1);
        const int next_height = max(height / 2, 1);
        if ( mip.empty() ) { mip.resize((size_t)next_width * next_height); }
        for (int y = 0; y < next_height; ++y) {
            const int top = y * height / next_height;
            const int bottom = (y + 1) * height / next_height;
            for (int x = 0; x < next_width; ++x) {
                const int left = x * width / next_width;
                const int right = (x + 1) * width / next_width;
                int sum = 0, sum_squares = 0;
                for (int row = top; row < bottom; ++row) {
                    for (int col = left; col < right; ++col) {
                        const u8* source = pixels + channels * (row * width + col);
                        sum += source[0];
                        if ( stroke_tip ) { sum_squares += source[1] * source[1]; }
                    }
                }
                const int area = (bottom - top) * (right - left);
                u8* dest = mip.data() + channels * (y * next_width + x);
                dest[0] = (u8)((sum + area / 2) / area);
                // RMS retains more of the variation hidden by a mean-only mip.
                if ( stroke_tip ) { dest[1] = (u8)lroundf(sqrtf((f32)sum_squares / area)); }
            }
        }
        pixels = mip.data();
        width = next_width;
        height = next_height;
        ++level;
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, level);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
}

static GLuint
gpu_bitmap_texture(RenderBackend* r, const BitmapTip* tip)
{
    for (const BitmapTipTexture& entry : r->bitmap_textures) {
        if ( entry.texture && entry.serial == tip->serial ) { return entry.texture; }
    }

    BitmapTipTexture& entry = r->bitmap_textures[r->bitmap_texture_next++ % array_count(r->bitmap_textures)];
    if ( !entry.texture ) { glGenTextures(1, &entry.texture); }
    entry.serial = tip->serial;
    gpu_upload_bitmap_texture(entry.texture, tip->width, tip->height, tip->pixels, true);
    return entry.texture;
}

void
gpu_update_brush_outline(RenderBackend* r, i32 cx, i32 cy, i32 radius,
                         BrushOutlineEnum outline_enum, v4f color,
                         i32 shape, f32 shape_aspect, f32 shape_angle_deg,
                         const BrushPattern* bitmap, bool flipped, f32 corner_radius, const SpeckleMap* bristles)
{
    if (r->portable_canvas) {
        if (radius < 0) return;
        auto* draw = ImGui::GetBackgroundDrawList();
        const float angle = shape_angle_deg*kPi/180;
        const float c = cosf(angle), s = sinf(angle);
        auto point = [&](float x, float y) { return ImVec2(cx+x*c-y*s,cy+x*s+y*c); };
        float inv = color.a > 0 ? 1/color.a : 0;
        auto ink = ImGui::ColorConvertFloat4ToU32({color.r*inv,color.g*inv,color.b*inv,color.a});
        auto fill = outline_enum == BrushOutline_FILL;
        if (bristles) {
            for (int i=0; i<bristles->count; ++i) {
                const auto& tip = bristles->tips[i];
                float k = radius/1000.f;
                auto center = point(k*tip.x,k*tip.y*shape_aspect);
                ImVec2 axes{k*tip.radius,k*(tip.minor ? tip.minor : tip.radius)};
                if (fill) draw->AddEllipseFilled(center,axes,ink,angle+tip.radians());
                draw->AddEllipse(center,axes,IM_COL32_BLACK,angle+tip.radians(),0,3);
                draw->AddEllipse(center,axes,IM_COL32_WHITE,angle+tip.radians());
            }
        } else if (shape == BrushShape_RECTANGLE) {
            float w = float(radius), h = w*shape_aspect;
            ImVec2 vertices[36];
            float r = corner_radius*h;
            for (int i=0; i<36; ++i) {
                float a = (i/9+i%9/8.f)*kPi/2;
                vertices[i] = point((i<9 || i>=27 ? w-r : r-w)+r*cosf(a),
                                    (i<18 ? h-r : r-h)+r*sinf(a));
            }
            if (fill) draw->AddConvexPolyFilled(vertices,36,ink);
            draw->AddPolyline(vertices,36,IM_COL32_BLACK,3.f,ImDrawFlags_Closed);
            draw->AddPolyline(vertices,36,IM_COL32_WHITE,1.f,ImDrawFlags_Closed);
        } else {
            auto center = point(0,0);
            if (fill) draw->AddCircleFilled(center,float(radius),ink);
            draw->AddCircle(center,float(radius),IM_COL32_BLACK,0,3);
            draw->AddCircle(center,float(radius),IM_COL32_WHITE);
        }
        return;
    }
    r->brush_outline_visible = radius >= 0;
    if ( !r->brush_outline_visible ) { return; }
    r->brush_outline_bitmap = bitmap && radius > 0;
    if ( r->brush_outline_bitmap ) {
        BitmapTipTexture& preview = r->brush_outline_tip;
        if ( !preview.texture || preview.serial != bitmap->serial ) {
            GLint previous_texture = 0;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_texture);
            if ( !preview.texture ) { glGenTextures(1, &preview.texture); }
            gpu_upload_bitmap_texture(preview.texture, bitmap->width, bitmap->height, bitmap->coverage.data(), false);
            glBindTexture(GL_TEXTURE_2D, previous_texture);
            preview.serial = bitmap->serial;
        }
        gl::set_uniform_i(r->outline_program, "u_bitmap_tip", 0);
        gl::set_uniform_vec2(r->outline_program, "u_bitmap_size", (f32)bitmap->width, (f32)bitmap->height);
        gl::set_uniform_f(r->outline_program, "u_bitmap_y_sign", flipped ? -1.0f : 1.0f);
    }
    gl::set_uniform_i(r->outline_program, "u_use_bitmap", r->brush_outline_bitmap);
    const i32 count = bristles && !r->brush_outline_bitmap ? bristles->count : 0;
    gl::set_uniform_i(r->outline_program, "u_bristle_count", count);
    if ( count ) {
        f32 tips[MAX_BRISTLES][4] = {}, axes[MAX_BRISTLES][4] = {};
        for ( i32 i = 0; i < count; ++i ) {
            const Speckle& tip = bristles->tips[i];
            tips[i][0] = radius * (tip.x / 1000.0f);
            tips[i][1] = radius * (tip.y / 1000.0f) * shape_aspect;
            tips[i][2] = radius * (tip.radius / 1000.0f);
            tips[i][3] = tip.minor ? (f32)tip.radius / tip.minor : 1;
            axes[i][0] = cosf(tip.radians());
            axes[i][1] = sinf(tip.radians());
        }
        gl::set_uniform_vec4(r->outline_program, "u_bristles[0]", count, &tips[0][0]);
        gl::set_uniform_vec4(r->outline_program, "u_tip_axes[0]", count, &axes[0][0]);
    }
    if ( r->vbo_outline == 0 ) {
        mlt_assert(r->vbo_outline_sizes == 0);
        glGenBuffers(1, &r->vbo_outline);
        glGenBuffers(1, &r->vbo_outline_sizes);
    }
    mlt_assert(r->vbo_outline_sizes != 0);

    // A rectangle's corners reach past its long half-extent.
    float reach = (!r->brush_outline_bitmap && shape == 1) ? sqrtf(1.0f + shape_aspect*shape_aspect) : 1.0f;
    float radius_plus_girth = radius*reach + 4.0f; // Girth defined in outline.f.glsl

    auto w = r->width;
    auto h = r->height;

    // Normalized to [-1,1]
    GLfloat data[] = {
        2*((cx-radius_plus_girth) / w)-1,  -2*((cy-radius_plus_girth) / h)+1,
        2*((cx-radius_plus_girth) / w)-1,  -2*((cy+radius_plus_girth) / h)+1,
        2*((cx+radius_plus_girth) / w)-1,  -2*((cy+radius_plus_girth) / h)+1,
        2*((cx+radius_plus_girth) / w)-1,  -2*((cy-radius_plus_girth) / h)+1,
    };

    GLfloat sizes[] = {
        -radius_plus_girth, -radius_plus_girth,
        -radius_plus_girth,  radius_plus_girth,
         radius_plus_girth,  radius_plus_girth,
         radius_plus_girth, -radius_plus_girth,
    };

    glBindBuffer(GL_ARRAY_BUFFER, r->vbo_outline_sizes);
    DEBUG_gl_mark_buffer(r->vbo_outline_sizes);
    glBufferData(GL_ARRAY_BUFFER, array_count(sizes)*sizeof(*sizes), sizes, GL_DYNAMIC_DRAW);

    glBindBuffer(GL_ARRAY_BUFFER, r->vbo_outline);
    DEBUG_gl_mark_buffer(r->vbo_outline);
    glBufferData(GL_ARRAY_BUFFER, array_count(data)*sizeof(*data), data, GL_DYNAMIC_DRAW);

    gl::set_uniform_i(r->outline_program, "u_radius", radius);
    gl::set_uniform_i(r->outline_program, "u_shape", shape);
    gl::set_uniform_vec2(r->outline_program, "u_shape_axis",
                         cosf(shape_angle_deg * 3.14159265f / 180.0f), sinf(shape_angle_deg * 3.14159265f / 180.0f));
    gl::set_uniform_f(r->outline_program, "u_shape_aspect", shape_aspect);
    gl::set_uniform_f(r->outline_program, "u_corner_radius", corner_radius);
    if ( outline_enum == BrushOutline_FILL ) {
        gl::set_uniform_i(r->outline_program, "u_fill", true);
        gl::set_uniform_vec4(r->outline_program, "u_color", 1, color.d);
    }
    else if ( outline_enum == BrushOutline_NO_FILL ) {
        gl::set_uniform_i(r->outline_program, "u_fill", false);
    }
}

static void
gpu_draw_brush_outline(RenderBackend* r)
{
    if ( !r->brush_outline_visible ) { return; }
    if ( r->brush_outline_bitmap ) {
        // Tile presentation can leave blending disabled. The filled mask is premultiplied.
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, r->brush_outline_tip.texture);
    }
    gl::use_program(r->outline_program);
    GLint loc = glGetAttribLocation(r->outline_program, "a_position");
    if ( loc >= 0 ) {
        DEBUG_gl_validate_buffer(r->vbo_outline);
        glBindBuffer(GL_ARRAY_BUFFER, r->vbo_outline);
        glVertexAttribPointer(/*attrib location*/(GLuint)loc,
                              /*size*/2, GL_FLOAT, /*normalize*/GL_FALSE,
                              /*stride*/0, /*ptr*/0);
        glEnableVertexAttribArray((GLuint)loc);
        GLint loc_s = glGetAttribLocation(r->outline_program, "a_sizes");
        if ( loc_s >= 0 ) {
            DEBUG_gl_validate_buffer(r->vbo_outline_sizes);
            glBindBuffer(GL_ARRAY_BUFFER, r->vbo_outline_sizes);
            glVertexAttribPointer(/*attrib location*/(GLuint)loc_s,
                                  /*size*/2, GL_FLOAT, /*normalize*/GL_FALSE,
                                  /*stride*/0, /*ptr*/0);
            glEnableVertexAttribArray((GLuint)loc_s);
        }
    }
    glDrawArrays(GL_TRIANGLE_FAN, 0,4);
}
