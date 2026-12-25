static bool gpu_prepare_selection(Milton* m,bool dragging)
{
    auto* r=m->renderer;
    bool was_moving=r->moving!=nullptr;
    r->moving=dragging && m->selection && m->selection->active && m->selection->n ? m->selection : nullptr;
    return r->moving || was_moving;
}

// The worker sees only the cut canvas. Its completed front texture stays
// immutable while we replay the moving strokes on a transparent surface.
static void gpu_render_moving_selection(RenderBackend* r)
{
    bool same=r->moving_texture && !memcmp(&r->moving_view,&r->tile_view,sizeof(CanvasView));
    if (!same && r->moving_texture) {
        glDeleteTextures(1,&r->moving_texture);
        r->moving_texture=0;
        r->moving_visible=false;
    }
    auto pass=[&](ClipFlags flags,float alpha) {
        CanvasView view=r->tile_view;
        gpu_clip_strokes_and_update(r->tile_arena,r,&view,view.scale,r->tile_root,r->tile_working,
                                    0,0,r->width,r->height,flags);
        gpu_render_canvas(r,0,0,r->width,r->height,alpha);
    };
    if (r->canvas_worker && canvas_worker_render(r)) {
        // Keep the previous complete view until the cut has been published.
        if (!r->tiles->display_ready) return;
    } else if (!same || !r->moving_visible) {
        pass(ClipFlags_SELECTION_BASE,1);
    }
    if (!r->moving_texture) r->moving_texture=gl::new_color_texture(r->width,r->height,r->color_format);
    r->moving_view=r->tile_view;
    std::swap(r->canvas_texture,r->moving_texture);
    pass(ClipFlags_SELECTION_ONLY,0);
    std::swap(r->canvas_texture,r->moving_texture);
    r->moving_visible=true;
}
