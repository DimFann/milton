// Save only a completed image of the requested document and camera.
// sampling_pixels already contains top-down canvas pixels without overlays.
bool
gpu_preview_source(Milton* m, const u8** pixels)
{
    RenderBackend* r = m->renderer;
    if ( !r || r->onions || r->moving || r->moving_visible || m->working_stroke.num_points
         || r->tile_root != m->canvas->root_layer || !r->tile_root
         || r->preview_background || r->liquefy_preview_valid
         || memcmp(&r->sampling_view, m->view, sizeof(CanvasView)) ) { return false; }
    if ( CanvasWorker* worker = r->canvas_worker ) {
        if ( !worker->requested || worker->front_generation != worker->requested_generation
             || worker->front_scene != worker->scene_revision
             || !canvas_snapshot_matches(worker->scene, r) ) { return false; }
    } else if ( r->cook_pending || (r->tiles && r->tiles->pending) ) { return false; }
    CanvasView sampled{};
    return gpu_get_last_rendered_canvas(r,pixels,&sampled);
}

static GLuint
open_preview_texture(int w, int h, const u8* pixels)
{
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    return texture;
}

// Preserve the PNG's alpha. Encode distance along its centerline in red so
// the reveal follows the loop from the left inner tail to the right one.
static u8*
open_preview_mark(int& w,int& h)
{
    int channels;
    u8* pixels = stbi_load_from_memory(g_icon_milton_icon_stroke_png, sizeof(g_icon_milton_icon_stroke_png),
                                       &w, &h, &channels, 4);
    if ( !pixels ) { return 0; }
    const v2f path[] = {
        {103,127}, {68,124}, {44,129}, {30,140}, {26,154}, {30,174}, {45,194},
        {65,213}, {86,224}, {105,228}, {119,222}, {127,206}, {129,181},
        {125,150}, {114,98}, {112,70}, {118,51}, {133,40}, {165,38},
        {166,88}, {216,89}, {215,116}, {207,132}, {189,141}, {143,146}
    };
    f32 lengths[array_count(path)] = {};
    for ( int i = 1; i < array_count(path); ++i ) {
        f32 dx = path[i].x - path[i-1].x, dy = path[i].y - path[i-1].y;
        lengths[i] = lengths[i-1] + sqrtf(dx*dx + dy*dy);
    }
    for ( int y = 0; y < h; ++y ) {
        for ( int x = 0; x < w; ++x ) {
            u8* px = pixels + 4 * (y*w + x);
            if ( !px[3] ) { continue; }
            f32 u = 256.0f * x / w, v = 256.0f * y / h;
            f32 best = 1e9f, along = 0;
            for ( int i = 1; i < array_count(path); ++i ) {
                v2f a = path[i-1], b = path[i];
                f32 dx = b.x - a.x, dy = b.y - a.y;
                f32 t = clamp(((u-a.x)*dx + (v-a.y)*dy) / (dx*dx + dy*dy), 0.0f, 1.0f);
                f32 ex = u-a.x-t*dx, ey = v-a.y-t*dy;
                f32 d = ex*ex + ey*ey;
                if ( d < best ) {
                    best = d;
                    along = lengths[i-1] + t * (lengths[i] - lengths[i-1]);
                }
            }
            // The detached upper-right cap fills alongside the crossbar.
            if ( u > 182 && v < 76 ) { along = lengths[19] + clamp((u+v-220)/75, 0.0f, 1.0f)*50; }
            px[0] = (u8)(255 * along / lengths[array_count(path)-1]);
        }
    }
    return pixels;
}

static GLuint
open_preview_icon()
{
    int w,h;
    auto* pixels = open_preview_mark(w,h);
    if (!pixels) return 0;
    GLuint texture = open_preview_texture(w, h, pixels);
    stbi_image_free(pixels);
    return texture;
}

bool
gpu_open_preview_active(RenderBackend* r)
{
    return r && (r->portable_canvas ? vulkan_presenter.opening != nullptr : r->opening.texture != 0);
}

void
gpu_cancel_open_preview(RenderBackend* r)
{
    if (r && r->portable_canvas) { vulkan_presenter.cancel_opening(); return; }
    if ( gpu_open_preview_active(r) ) {
        glDeleteTextures(1, &r->opening.texture);
        r->opening.texture = 0;
    }
}

void
gpu_begin_open_preview(RenderBackend* r, const CanvasView& view, v2i saved_size, v2i size, const u8* pixels)
{
    if (r && r->portable_canvas) {
        auto& presenter = vulkan_presenter;
        presenter.begin_opening(size,pixels);
        if (presenter.opening && !presenter.logo) {
            int w,h;
            if (auto* mark = open_preview_mark(w,h)) {
                presenter.prepare_logo(w,h,mark);
                stbi_image_free(mark);
            }
        }
        r->opening = {};
        r->opening.replay_pending = !r->portable;
        r->opening.view = view;
        r->opening.saved_size = saved_size;
        return;
    }
    if ( !r || !r->fbo ) { return; }
    gpu_cancel_open_preview(r);
    auto& p = r->opening;
    glActiveTexture(GL_TEXTURE0);
    if ( !p.program ) {
        GLuint shaders[] = {gl::compile_shader(g_simple_v, GL_VERTEX_SHADER),
                            gl::compile_shader(g_open_preview_f, GL_FRAGMENT_SHADER)};
        p.program = glCreateProgram();
        bool linked=gl::link_program(p.program, shaders, array_count(shaders));
        for ( GLuint shader : shaders ) { glDeleteShader(shader); }
        if (!linked) {
            glDeleteProgram(p.program);
            p.program=0;
            return;
        }
        gl::set_uniform_i(p.program, "u_preview", 0);
        gl::set_uniform_i(p.program, "u_icon", 1);
        p.icon = open_preview_icon();
    }
    p.texture = open_preview_texture(size.w, size.h, pixels);
    p.view = view;
    p.saved_size = saved_size;
    p.started_fade = p.visible = p.presented = false;
}

void
gpu_open_preview_presented(RenderBackend* r)
{
    auto& p = r->opening;
    if ( gpu_open_preview_active(r) && p.visible && !p.presented ) {
        // The first swap can spend hundreds of milliseconds initializing
        // the window and shaders. Measure the minimum from visible time.
        if ( r->minimum_open_animation && !p.started_fade ) { p.started = SDL_GetTicks(); }
        p.presented = true;
    }
}

// Overlay only the presentation framebuffer. The live canvas, sampling,
// export and navigation caches remain independent of the saved raster.
static void
gpu_draw_open_preview(RenderBackend* r, u32 now, bool switching=false)
{
    auto& p = r->opening;
    if ( !gpu_open_preview_active(r) ) { return; }
    // The window manager can clamp a restored window before the first
    // presentation. Accept that size without cancelling asynchronous replay.
    // Camera movement, edits and later resizes still invalidate the preview.
    if (!switching && !p.visible && !p.presented) p.view.screen_size=r->tile_view.screen_size;
    if (!switching && ( (r->tile_working && r->tile_working->num_points) || r->preview_background
         || r->liquefy_preview_valid || memcmp(&p.view, &r->tile_view, sizeof(CanvasView))
         || (r->flags & (RenderBackendFlags_HISTORY_CHANGED | RenderBackendFlags_SELECTION_TRANSFORMING
                         | RenderBackendFlags_CANVAS_TRANSFORMING)) )) {
        gpu_cancel_open_preview(r);
        return;
    }
    if ( !p.visible ) { p.started = now; p.visible = true; }
    bool ready = r->canvas_worker ? r->tiles && r->tiles->display_ready
                                  : !r->cook_pending && (!r->tiles || !r->tiles->pending);
    if (r->portable_canvas) ready = !p.replay_pending;
    const u32 elapsed = now - p.started;
    const u32 minimum = r->minimum_open_animation ? 600 : 0;
    if ( !switching && ready && elapsed >= minimum && !p.started_fade ) { p.completed = now; p.started_fade = true; }
    f32 fade = p.started_fade ? (now - p.completed) / 200.0f : 0;
    if ( fade >= 1 ) { gpu_cancel_open_preview(r); return; }
    // Pace the fill across the minimum duration. Reserve the final stretch
    // for slower replays whose completion time isn't known in advance.
    f32 progress = minimum ? 0.95f * min(1.0f, elapsed / (f32)minimum) : 0;
    if ( elapsed >= minimum ) {
        progress = 1 - (1 - progress) / (1 + (elapsed - minimum) / 100.0f);
    }
    progress += (1 - progress) * min(1.0f, fade * 3);
    if (r->portable_canvas) {
        auto& v = vulkan_presenter;
        // Leave visible motion throughout long replays. The normal fade
        // completes the mark once the finished texture has been published.
        v.progress = p.replay_pending ? elapsed/(elapsed+750.f) : progress;
        v.fade = fade*fade*(3-2*fade);
        v.saved_rect = {float(v.width/2-p.saved_size.w/2),float(v.height/2-p.saved_size.h/2),
                        float(p.saved_size.w),float(p.saved_size.h)};
        return;
    }
    gl::use_program(p.program);
    glUniform2f(glGetUniformLocation(p.program, "u_screen"), (f32)r->width, (f32)r->height);
    glUniform2f(glGetUniformLocation(p.program, "u_saved"), (f32)p.saved_size.w, (f32)p.saved_size.h);
    glUniform2f(glGetUniformLocation(p.program, "u_animation"), progress, fade);
    gl::set_uniform_vec3(p.program, "u_background", 1, p.view.background_color.d);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, p.icon);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, p.texture);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    gl::vertex_attrib_v2f(p.program, "a_position", r->vbo_screen_quad);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
}
