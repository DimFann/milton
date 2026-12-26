// Portions from upstream src/renderer.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

static void restore_export_display(Milton* milton)
{
    auto* r=milton->renderer;
    // A worker-backed display only needs the restored scene references.
    gpu_clip_strokes_and_update(&milton->root_arena,
                                r, milton->view, milton->view->scale, milton->canvas->root_layer,
                                &milton->working_stroke, 0, 0, r->width,
                                r->height,r->canvas_worker ? ClipFlags_TILE_SCENE : ClipFlags_JUST_CLIP);
    gpu_render(r, 0, 0, r->width, r->height);
}

static bool
gpu_read_export_view(Milton* milton, u8* buffer, const CanvasView& export_view, f32 background_alpha,
                     v2i dest={}, double sx=1, double sy=1,double left=0,double top=0,
                     const mlt::ExportClip* clip=nullptr)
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

    // Resolve an output tile directly from the source texture, including
    // fractional framing. OpenGL uses bottom-up texture coordinates.
    GLuint scaled=0, fbo=0;
    bool ok=true;
    GLboolean blend=glIsEnabled(GL_BLEND);
    gl::use_program(r->postproc_program);
    GLint transform=glGetUniformLocation(r->postproc_program,"u_export_transform");
    if (dest.w) {
        scaled=gl::new_color_texture(dest.w,dest.h,GL_RGBA8);
        fbo=gl::new_fbo(scaled,0,GL_TEXTURE_2D);
        glBindFramebufferEXT(GL_FRAMEBUFFER,fbo);
        ok=fbo && scaled && glCheckFramebufferStatusEXT(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
        f32 map[4]={f32(sx/buf_w),f32(sy/buf_h),f32(left/buf_w),f32(1-(top+dest.h*sy)/buf_h)};
        glUniform4fv(transform,1,map);
        buf_w=dest.w; buf_h=dest.h;
        glViewport(0,0,buf_w,buf_h);
        glScissor(0,0,buf_w,buf_h);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
    }
    glBindTexture(GL_TEXTURE_2D, r->canvas_texture);

    GLint loc = glGetAttribLocation(r->postproc_program, "a_position");
    if ( ok && loc >= 0 ) {
        DEBUG_gl_validate_buffer(r->vbo_screen_quad);
        glBindBuffer(GL_ARRAY_BUFFER, r->vbo_screen_quad);
        glVertexAttribPointer((GLuint)loc, 2, GL_FLOAT, GL_FALSE, 0, 0);
        glEnableVertexAttribArray((GLuint)loc);

        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    }

    glEnable(GL_DEPTH_TEST);

    if (ok && clip && !clip->spans.empty()) {
        GLfloat clear[4];
        glGetFloatv(GL_COLOR_CLEAR_VALUE,clear);
        bool scissor=glIsEnabled(GL_SCISSOR_TEST);
        glEnable(GL_SCISSOR_TEST);
        auto c=clip->rgba;
        glClearColor(c[0]/255.f,c[1]/255.f,c[2]/255.f,c[3]/255.f);
        for (auto span:clip->spans) {
            glScissor(span.first,buf_h-1-span.row,span.end-span.first,1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        glScissor(0,0,buf_w,buf_h);
        if (!scissor) glDisable(GL_SCISSOR_TEST);
        glClearColor(clear[0],clear[1],clear[2],clear[3]);
    }

    // Read onto buffer
    if (ok) glReadPixels(0,0,
                 buf_w, buf_h,
                 GL_RGBA,
                 GL_UNSIGNED_BYTE,
                 (GLvoid*)buffer);

    if (ok) {  // Flip texture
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

    if (dest.w) {
        if (blend) glEnable(GL_BLEND);
        f32 reset[4]={};
        glUniform4fv(transform,1,reset);
        glDeleteFramebuffersEXT(1,&fbo);
        glDeleteTextures(1,&scaled);
    }

    r->fbo = saved_fbo;
    *milton->view = saved_view;
    r->width = saved_width;
    r->height = saved_height;

    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);

    gpu_resize(r, view);
    gpu_update_canvas(r, milton->canvas, view);

    if (!dest.w) restore_export_display(milton);
    return ok;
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
gpu_resample_export(const u8* source, v2i size, double width, double height, u8* output, v2i resolution, double left=-1, double top=-1)
{
    double dx = width / resolution.w;
    double dy = height / resolution.h;
    if (left<0) left = (size.w - width) * 0.5;
    if (top<0) top = (size.h - height) * 0.5;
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

// All output tiles use one global projection and one sampling phase. Only
// the anchor moves between tiles, so rotation and mirroring stay continuous.
struct ImageTiles {
    CanvasView output{};
    v2i resolution{};
    double source_w=0, source_h=0;
    int edge=0,cols=0,rows=0;

    ExportContour contour;
    Milton* restore=nullptr;

    ImageTiles()=default;
    ImageTiles(const ImageTiles&)=delete;
    ImageTiles& operator=(const ImageTiles&)=delete;
    ~ImageTiles() { finish(); }

    void finish() {
        if (restore) restore_export_display(restore);
        restore=nullptr;
    }

    bool init(Milton* milton, Rect bounds, v2i size, int preferred=2048,const StrokeMask* selection=nullptr) {
        resolution=size;
        CanvasView* view = milton->view;
        double world_w = canvas_coordinate_difference(bounds.right, bounds.left) * view->scale;
        double world_h = canvas_coordinate_difference(bounds.bottom, bounds.top) * view->scale;

        if ( world_w <= 0 || world_h <= 0 || resolution.w <= 0 || resolution.h <= 0
             || resolution.w>65535 || resolution.h>65535 ) {
            return false;
        }

        // The canvas renderer uses an integer zoom. Render a view that covers the crop,
        // then sample exactly the requested bounds at the requested resolution.
        double scale = max(1.0, ceil(max(world_w / resolution.w, world_h / resolution.h)));
        if ( scale > INT32_MAX ) { return false; }
        source_w = world_w / scale;
        source_h = world_h / scale;
        output = *view;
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

        float limits[2];
        gpu_get_viewport_limits(milton->renderer,limits);
        // Keep ordinary wide displays within the same allocation area.
        if (preferred==2048 &&
            i64(size.w)*size.h<=2048*2048 && max(size.w,size.h)<=3072)
            preferred=max(size.w,size.h);
        edge=min(preferred,(int)min(limits[0],limits[1])-2*margin-2);
        if (edge<1) return false;
        cols=(size.w+edge-1)/edge;
        rows=(size.h+edge-1)/edge;
        return contour.project(view,selection,bounds,size);
    }

    static constexpr int margin=256;
    bool render(Milton* m,int index,u8* dest,int stride,float alpha) {
        int x=(index%cols)*edge,y=(index/cols)*edge;
        v2i size{min(edge,resolution.w-x),min(edge,resolution.h-y)};
        double sx=source_w/resolution.w,sy=source_h/resolution.h;
        double u=(output.screen_size.w-source_w)*0.5+x*sx;
        double v=(output.screen_size.h-source_h)*0.5+y*sy;
        // Vulkan computes blur halos internally. FXAA preset 39 can
        // search 26.5 source pixels plus the linear sampling footprint.
        int pad=m->renderer->portable_canvas ? 28 : margin;
        int left=max(0,int(floor(u))-pad), top=max(0,int(floor(v))-pad);
        int right=min(output.screen_size.w,int(ceil(u+sx*size.w))+pad);
        int bottom=min(output.screen_size.h,int(ceil(v+sy*size.h))+pad);
        CanvasView tile=output;
        tile.screen_size={right-left,bottom-top};
        tile.zoom_center.x-=left;
        tile.zoom_center.y-=top;
        u-=left; v-=top;
        std::vector<u8> staging;
        if (stride!=size.w) staging.resize(size_t(size.w)*size.h*4);
        auto* pixels=staging.empty() ? dest : staging.data();
        mlt::ExportClip clip;
        if (!contour.polygon.empty()) {
            auto bg=alpha ? color_rgb_to_rgba(m->renderer->background_color,alpha) : v4f{};
            for (int c=0;c<4;++c) clip.rgba[c]=u8(lroundf(clamp(bg.d[c],0.f,1.f)*255));
            contour.outside(x,y,size.w,size.h,[&](int row,int first,int end) {
                clip.spans.push_back({row,first,end});
            });
        }
        bool ok;
        if (m->renderer->portable_canvas) {
            double cw=sx*size.w,ch=sy*size.h;
            ok=portable_export(m,pixels,tile,alpha,size,cw,ch,
                               u+(cw-tile.screen_size.w)*0.5,v+(ch-tile.screen_size.h)*0.5,&clip);
            if (!ok) {
                milton_log("Scaled GPU export failed at (%d, %d), retrying tile at native resolution.\n",x,y);
                std::vector<u8> src(size_t(tile.screen_size.w)*tile.screen_size.h*4);
                if (!gpu_read_export_view(m,src.data(),tile,alpha)) return false;
                gpu_resample_export(src.data(),tile.screen_size,cw,ch,pixels,size,u,v);
                for (auto span:clip.spans)
                    for (int i=span.first;i<span.end;++i)
                        memcpy(pixels+4*(span.row*size.w+i),clip.rgba,4);
                ok=true;
            }
        } else {
            restore=m;
            ok=gpu_read_export_view(m,pixels,tile,alpha,size,sx,sy,u,v,&clip);
        }
        if (!ok || staging.empty()) return ok;
        for (int line=0;line<size.h;++line)
            memcpy(dest+size_t(line)*stride*4,pixels+size_t(line)*size.w*4,size.w*4);
        return true;
    }
};

bool
gpu_render_image_to_buffer(Milton* milton,u8* buffer,Rect bounds,v2i resolution,
                           f32 background_alpha,const StrokeMask* selection)
{
    ImageTiles plan;
    if (!buffer || !plan.init(milton,bounds,resolution,2048,selection)) return false;
    for (int i=0;i<plan.cols*plan.rows;++i) {
        size_t row=size_t(i/plan.cols)*plan.edge;
        int col=i%plan.cols*plan.edge;
        if (!plan.render(milton,i,buffer+(row*resolution.w+col)*4,resolution.w,background_alpha)) return false;
    }
    return true;
}
