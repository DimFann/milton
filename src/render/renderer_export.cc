// Portions from upstream src/renderer.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

static bool
gpu_read_export_view(Milton* milton, u8* buffer, const CanvasView& export_view, f32 background_alpha)
{
    if (milton->renderer->portable_canvas) return portable_export(milton,buffer,export_view,background_alpha);
    CanvasView saved_view = *milton->view;
    RenderBackend* r = milton->renderer;
    CanvasView* view = milton->view;
    i32 saved_width = r->width;
    i32 saved_height = r->height;
    GLuint saved_fbo = r->fbo;

    *view = export_view;
    i32 buf_w = view->screen_size.w;
    i32 buf_h = view->screen_size.h;
    r->width = buf_w;
    r->height = buf_h;

    gpu_resize(r, view);
    gpu_update_canvas(r, milton->canvas, view);

    // TODO: Check for out-of-memory errors.

    mlt_assert(buf_w == r->width);
    mlt_assert(buf_h == r->height);

    glViewport(0, 0, buf_w, buf_h);
    glScissor(0, 0, buf_w, buf_h);
    gpu_clip_strokes_and_update(&milton->root_arena, r, milton->view, milton->view->scale, milton->canvas->root_layer,
                                &milton->working_stroke, 0, 0, buf_w, buf_h);

    gpu_render_canvas(r, 0, 0, buf_w, buf_h, background_alpha);

    // Post processing
    gl::use_program(r->postproc_program);
    glBindTexture(GL_TEXTURE_2D, r->canvas_texture);

    GLint loc = glGetAttribLocation(r->postproc_program, "a_position");
    if ( loc >= 0 ) {
        DEBUG_gl_validate_buffer(r->vbo_screen_quad);
        glBindBuffer(GL_ARRAY_BUFFER, r->vbo_screen_quad);
        glVertexAttribPointer((GLuint)loc, 2, GL_FLOAT, GL_FALSE, 0, 0);
        glEnableVertexAttribArray((GLuint)loc);

        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    }

    glEnable(GL_DEPTH_TEST);

    // Read onto buffer
    glReadPixels(0,0,
                 buf_w, buf_h,
                 GL_RGBA,
                 GL_UNSIGNED_BYTE,
                 (GLvoid*)buffer);

    {  // Flip texture
        u32* pixels = (u32*)buffer;
        for ( i64 j = 0; j < buf_h / 2; ++j ) {
            for ( i64 i = 0; i < buf_w; ++i ) {
                i64 idx_up = j * buf_w + i;
                i64 j_down = buf_h - 1 - j;
                i64 idx_down = j_down * buf_w + i;
                // Swap
                u32 pixel = pixels[idx_down];
                pixels[idx_down] = pixels[idx_up];
                pixels[idx_up] = pixel;
            }
        }
    }

    // Cleanup.

    r->fbo = saved_fbo;
    *milton->view = saved_view;
    r->width = saved_width;
    r->height = saved_height;

    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);

    gpu_resize(r, view);
    gpu_update_canvas(r, milton->canvas, view);

    // Re-render
    gpu_clip_strokes_and_update(&milton->root_arena,
                                r, milton->view, milton->view->scale, milton->canvas->root_layer,
                                &milton->working_stroke, 0, 0, r->width,
                                r->height);
    gpu_render(r, 0, 0, r->width, r->height);
    return true;
}

bool
gpu_render_to_buffer(Milton* milton, u8* buffer, i32 scale, i32 x, i32 y, i32 w, i32 h, f32 background_alpha)
{
    i64 wide_w = (i64)w * scale;
    i64 wide_h = (i64)h * scale;
    if ( !buffer || scale <= 0 || w <= 0 || h <= 0
         || wide_w > INT32_MAX || wide_h > INT32_MAX ) {
        milton_log("Export failed: invalid image dimensions.\n");
        return false;
    }
    i32 buf_w = (i32)wide_w;
    i32 buf_h = (i32)wide_h;

    CanvasView output = *milton->view;
    CanvasView* view = &output;
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    v2l pan;
    v2i center = view->screen_size / 2;
    v2l pan_delta = {(i64)x + w / 2 - center.x, (i64)y + h / 2 - center.y};
    v2l anchored;
    f32 cos_angle = cosf(view->angle);
    f32 sin_angle = sinf(view->angle);
    f32 pdx = view->flipped ? -(f32)pan_delta.x : (f32)pan_delta.x;
    f32 pdy = (f32)pan_delta.y;
    double dx = trunc((double)(pdx * cos_angle - pdy * sin_angle)) * (double)view->scale;
    double dy = trunc((double)(pdy * cos_angle + pdx * sin_angle)) * (double)view->scale;
    if ( !try_raster_to_canvas_with_scale(view, VEC2L(center), view->scale, &anchored)
         || !(fabs(dx) <= limit && fabs(dy) <= limit)
         || !canvas_add_integral_offset(anchored.x, dx, &pan.x)
         || !canvas_add_integral_offset(anchored.y, dy, &pan.y) ) {
        milton_log("Export failed: canvas coordinate limit exceeded.\n");
        return false;
    }
    view->pan_center = pan;
    view->screen_size = {buf_w, buf_h};
    view->zoom_center = view->screen_size / 2;
    if ( scale > 1 ) {
        view->scale = (i32)ceill(((f32)view->scale / (f32)scale));
    }
    return gpu_read_export_view(milton, buffer, output, background_alpha);
}

static void
gpu_resample_export(const u8* source, v2i size, double width, double height, u8* output, v2i resolution)
{
    double dx = width / resolution.w;
    double dy = height / resolution.h;
    double left = (size.w - width) * 0.5;
    double top = (size.h - height) * 0.5;
    for ( i32 y = 0; y < resolution.h; ++y ) {
        double sy = max(0.0, min(top + (y + 0.5) * dy - 0.5, (double)size.h - 1));
        i32 y0 = (i32)sy;
        i32 y1 = min(y0 + 1, size.h - 1);
        double fy = sy - y0;
        const u8* top_row = source + (size_t)y0 * size.w * 4;
        const u8* bottom_row = source + (size_t)y1 * size.w * 4;
        for ( i32 x = 0; x < resolution.w; ++x ) {
            double sx = max(0.0, min(left + (x + 0.5) * dx - 0.5, (double)size.w - 1));
            i32 x0 = (i32)sx * 4;
            i32 x1 = min(x0 + 4, (size.w - 1) * 4);
            double fx = sx - (i32)sx;
            for ( i32 channel = 0; channel < 4; ++channel ) {
                double a = top_row[x0 + channel] * (1.0 - fx) + top_row[x1 + channel] * fx;
                double b = bottom_row[x0 + channel] * (1.0 - fx) + bottom_row[x1 + channel] * fx;
                *output++ = (u8)(a * (1.0 - fy) + b * fy + 0.5);
            }
        }
    }
}

bool
gpu_render_image_to_buffer(Milton* milton, u8* buffer, Rect bounds, v2i resolution,
                           f32 background_alpha, const StrokeMask* selection)
{
    CanvasView* view = milton->view;
    double world_w = canvas_coordinate_difference(bounds.right, bounds.left) * view->scale;
    double world_h = canvas_coordinate_difference(bounds.bottom, bounds.top) * view->scale;
    float limits[2];
    gpu_get_viewport_limits(milton->renderer, limits);
    if ( !buffer || world_w <= 0 || world_h <= 0 || resolution.w <= 0 || resolution.h <= 0
         || resolution.w > limits[0] || resolution.h > limits[1] ) {
        return false;
    }

    // The canvas renderer uses an integer zoom. Render a view that covers the crop,
    // then sample exactly the requested bounds at the requested resolution.
    double scale = max(1.0, ceil(max(world_w / resolution.w, world_h / resolution.h)));
    if ( scale > INT32_MAX ) { return false; }
    double source_w = world_w / scale;
    double source_h = world_h / scale;
    CanvasView output = *view;
    output.scale = (i64)scale;
    output.screen_size = {(i32)ceil(source_w), (i32)ceil(source_h)};
    output.zoom_center = output.screen_size / 2;

    double px = (canvas_coordinate_difference(bounds.left, view->zoom_center.x)
                 + canvas_coordinate_difference(bounds.right, bounds.left) * 0.5) * view->scale
              + (output.zoom_center.x - output.screen_size.w * 0.5) * scale;
    double py = (canvas_coordinate_difference(bounds.top, view->zoom_center.y)
                 + canvas_coordinate_difference(bounds.bottom, bounds.top) * 0.5) * view->scale
              + (output.zoom_center.y - output.screen_size.h * 0.5) * scale;
    if ( view->flipped ) { px = -px; }
    double cs = cos((double)view->angle), sn = sin((double)view->angle);
    double dx = px * cs - py * sn;
    double dy = px * sn + py * cs;
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    if ( !(fabs(dx) <= limit && fabs(dy) <= limit)
         || !canvas_add_integral_offset(view->pan_center.x, round(dx), &output.pan_center.x)
         || !canvas_add_integral_offset(view->pan_center.y, round(dy), &output.pan_center.y) ) {
        return false;
    }

    if ( source_w == resolution.w && source_h == resolution.h ) {
        if (!gpu_read_export_view(milton, buffer, output, background_alpha)) return false;
    } else if (!milton->renderer->portable_canvas ||
               !portable_export(milton,buffer,output,background_alpha,resolution,source_w,source_h)) {
        size_t bytes = (size_t)output.screen_size.w * output.screen_size.h * 4;
        u8* source = (u8*)mlt_calloc(1, bytes, "Image export pixels");
        if ( !source ) { return false; }
        if (!gpu_read_export_view(milton, source, output, background_alpha)) {
            mlt_free(source, "Image export pixels");
            return false;
        }
        gpu_resample_export(source, output.screen_size, source_w, source_h, buffer, resolution);
        mlt_free(source, "Image export pixels");
    }

    if ( selection ) {
        v4f background = background_alpha == 0.0f
                        ? v4f{} : color_rgb_to_rgba(milton->renderer->background_color, background_alpha);
        selection_clip_export(view, selection, bounds, resolution, buffer, background);
    }
    return true;
}
