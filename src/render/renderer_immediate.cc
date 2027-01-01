// Portions from upstream src/renderer.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

void
gpu_release_data(RenderBackend* r)
{
    gpu_clear_onions(r);
    if (r->portable_canvas) {
        gpu_cancel_open_preview(r);
        portable_invalidate(r);
        release(&r->liquefy_preview_dabs);
        free(r->sampling_pixels);
        r->sampling_pixels = nullptr;
        return;
    }
    gpu_cancel_open_preview(r);
    if (r->moving_texture) glDeleteTextures(1,&r->moving_texture);
    if ( r->opening.icon ) { glDeleteTextures(1, &r->opening.icon); }
    if ( r->opening.program ) { glDeleteProgram(r->opening.program); }
    r->opening = {};
    glDeleteTextures(array_count(r->spectral_blur_textures), r->spectral_blur_textures);
    for ( GLuint& texture : r->spectral_blur_textures ) { texture = 0; }
    r->spectral_blur_size = {};
    if ( r->spectral_blur_fbo ) {
        glDeleteFramebuffersEXT(1, &r->spectral_blur_fbo);
        r->spectral_blur_fbo = 0;
    }
    glDeleteTextures(1, &r->liquefy_preview_texture);
    r->liquefy_preview_texture = 0;
    r->liquefy_preview_valid = false;
    release(&r->liquefy_preview_dabs);
    free(r->sampling_pixels);
    r->sampling_pixels = NULL;
    gpu_stop_canvas_worker(r);
    gpu_clear_tile_cache(r);
    release(&r->clip_array);
    release(&r->replay_elements);
    release(&r->replay_effects);
    for ( const GroupRenderTextures& group : r->group_textures ) {
        GLuint textures[] = {group.canvas, group.paint, group.eraser};
        glDeleteTextures(array_count(textures), textures);
    }
    release(&r->group_textures);
    GLuint textures[] = {r->replay_layer_texture, r->replay_canvas_texture};
    glDeleteTextures(array_count(textures), textures);
    r->replay_layer_texture = r->replay_canvas_texture = 0;
    stroke_buffer_trim(&r->stroke_buffer, 0);
    if ( r->stroke_buffer.read_fbo ) {
        glDeleteFramebuffersEXT(1, &r->stroke_buffer.read_fbo);
        r->stroke_buffer.read_fbo = 0;
    }
    r->replay_valid = false;
}


void
imm_begin_frame(RenderBackend* r)
{
    r->imm_flags = 0;
}

void
imm_rect(RenderBackend* r, float left, float right, float top, float bottom, float line_width)
{
    if ( r->vbo_exporter == 0 ) {
        glGenBuffers(1, &r->vbo_exporter);
        mlt_assert(r->exporter_indices == 0);
        glGenBuffers(1, &r->exporter_indices);
    }

    float toparr[] = {
        // Top quad
        left, top - line_width/r->height,
        left, top + line_width/r->height,
        right, top + line_width/r->height,
        right, top - line_width/r->height,

        // Bottom quad
        left, bottom-line_width/r->height,
        left, bottom+line_width/r->height,
        right, bottom+line_width/r->height,
        right, bottom-line_width/r->height,

        // Left
        left-line_width/r->width, top,
        left-line_width/r->width, bottom,
        left+line_width/r->width, bottom,
        left+line_width/r->width, top,

        // Right
        right-line_width/r->width, top,
        right-line_width/r->width, bottom,
        right+line_width/r->width, bottom,
        right+line_width/r->width, top,
    };
    glBindBuffer(GL_ARRAY_BUFFER, r->vbo_exporter);
    DEBUG_gl_mark_buffer(r->vbo_exporter);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)array_count(toparr)*sizeof(*toparr), toparr, GL_DYNAMIC_DRAW);

    u16 indices[] = {
        // top
        0,1,2,
        2,3,0,

        // bottom
        4,5,6,
        6,7,4,

        // left
        8,9,10,
        10,11,8,

        // right
        12,13,14,
        14,15,12,
    };
    glBindBuffer(GL_ARRAY_BUFFER, r->exporter_indices);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)array_count(indices)*sizeof(*indices), indices, GL_STATIC_DRAW);

    r->exporter_indices_count = array_count(indices);

    r->imm_flags |= ImmediateFlag_RECT;
}

void
gpu_reset_stroke(RenderBackend* r, RenderHandle handle)
{
    RenderElement* re = get_render_element(handle);
    if (re) {
        re->count = 0;
    }
}
