// Portions from upstream src/renderer.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

void
gpu_update_brush_outline(RenderBackend* r, i32 cx, i32 cy, i32 radius,
                         BrushOutlineEnum outline_enum, v4f color,
                         i32 shape, f32 shape_aspect, f32 shape_angle_deg,
                         f32 corner_radius, const SpeckleMap* bristles)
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
    const i32 count = bristles ? bristles->count : 0;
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
    float reach = (shape == 1) ? sqrtf(1.0f + shape_aspect*shape_aspect) : 1.0f;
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
