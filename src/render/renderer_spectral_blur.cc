static void
gpu_filter_brush_blur(RenderBackend* r, GLuint source, GLuint first, GLuint second, int stages, float first_step)
{
    GLuint program = r->blur_brush_program;
    gl::use_program(program);
    gl::vertex_attrib_v2f(program, "a_position", r->vbo_screen_quad);
    for ( int pass = 0; pass < 2 * stages; ++pass ) {
        GLuint destination = pass % 2 == 0 ? first : second;
        glBindTexture(GL_TEXTURE_2D, source);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, destination, 0);
        gl::set_uniform_i(program, "u_pass", pass / stages);
        gl::set_uniform_f(program, "u_step", ldexpf(first_step, pass % stages));
        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        source = destination;
    }
}

static void
gpu_prepare_spectral_blur(RenderBackend* r, GLuint target, Rect bounds, int padding, int stages, float first_step)
{
    // Pigment textures only need the stroke and the filter's sampling margin.
    i32 left = (i32)min(max(bounds.left - padding, (i64)0), (i64)r->width - 1);
    i32 bottom = (i32)min(max((i64)r->height - bounds.bottom - padding, (i64)0), (i64)r->height - 1);
    i32 width = (i32)min(max(bounds.right + padding - left, (i64)1), (i64)r->width);
    i32 height = (i32)min(max((i64)r->height - bounds.top + padding - bottom, (i64)1), (i64)r->height);
    // Round up to avoid reallocating as a stroke grows. Release excess capacity
    // when a smaller stroke would otherwise run the filter over a much larger area.
    auto workspace_extent = [](i32 needed, i32 capacity, i32 limit) {
        i32 rounded = (needed + 63) / 64 * 64;
        return min(limit, capacity > rounded * 2 ? rounded : max(rounded, capacity));
    };
    v2i size = {workspace_extent(width, r->spectral_blur_size.w, r->width),
                workspace_extent(height, r->spectral_blur_size.h, r->height)};
    if ( size != r->spectral_blur_size ) {
        for ( GLuint& texture : r->spectral_blur_textures ) {
            if ( texture ) {
                gl::resize_color_texture(texture, size.w, size.h, GL_RGBA16F);
            } else {
                texture = gl::new_color_texture(size.w, size.h, GL_RGBA16F);
            }
        }
        r->spectral_blur_size = size;
    }

    float origin[] = {(float)min(left, r->width - size.w), (float)min(bottom, r->height - size.h)};
    float workspace[] = {(float)size.w, (float)size.h};
    GLuint encode = r->spectral_blur_program;
    GLuint filter = r->blur_brush_program;
    gl::set_uniform_vec2(encode, "u_origin", 1, origin);
    gl::set_uniform_vec2(encode, "u_workspace_size", 1, workspace);
    gl::set_uniform_vec2(filter, "u_screen_size", 1, workspace);
    if ( !r->spectral_blur_fbo ) { glGenFramebuffersEXT(1, &r->spectral_blur_fbo); }
    glBindFramebufferEXT(GL_FRAMEBUFFER, r->spectral_blur_fbo);
    glViewport(0, 0, size.w, size.h);
    glScissor(0, 0, size.w, size.h);

    GLuint scratch = r->spectral_blur_textures[3];
    for ( int group = 0; group < 3; ++group ) {
        GLuint pigment = r->spectral_blur_textures[group];
        gl::use_program(encode);
        gl::vertex_attrib_v2f(encode, "a_position", r->vbo_screen_quad);
        gl::set_uniform_i(encode, "u_group", group);
        glBindTexture(GL_TEXTURE_2D, target);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, pigment, 0);
        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);

        gpu_filter_brush_blur(r, pigment, scratch, pigment, stages, first_step);
    }
    float screen[] = {(float)r->width, (float)r->height};
    gl::set_uniform_vec2(filter, "u_screen_size", 1, screen);
    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
    glViewport(0, 0, r->width, r->height);
}

static void
gpu_composite_spectral_blur(RenderBackend* r)
{
    GLuint program = r->spectral_blur_program;
    gl::use_program(program);
    gl::vertex_attrib_v2f(program, "a_position", r->vbo_screen_quad);
    gl::set_uniform_i(program, "u_group", 3);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, r->spectral_blur_textures[1]);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D, r->spectral_blur_textures[2]);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, 0);
}
