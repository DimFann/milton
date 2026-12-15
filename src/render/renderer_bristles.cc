// Subdivide the existing stroke-info texture into equal scissors. Only
// GPU-expanded tips of the same master share geometry and brush settings.
struct BristleDrawBatch
{
    int count;
    v4f grid; // Canvas origin and size of one tile, in pixels.
};

static BristleDrawBatch
gpu_prepare_bristle_batch(RenderBackend* r, RenderElement* first, i64 available,
                          int left, int bottom, int width, int height)
{
    BristleDrawBatch batch = {};
    if ( !r->batch_program || !first->tip.w || first->mask.hidden || width <= 0 || height <= 0 ) {
        return batch;
    }
    // Small projections are dominated by submission cost. For larger
    // strokes keep the shorter composite loop and smaller texture clears.
    int capacity = (i64)width * height <= 128 * 128 ? r->batch_capacity : 16;
    int cols = min(r->width / width, capacity);
    int rows = min(r->height / height, capacity);
    int limit = min(cols * rows, capacity);
    int n = 1;
    while ( n < limit && n < available && (first[n-1].flags & RenderElementFlags_MORE_TIPS) ) { ++n; }
    if ( n < 2 ) { return batch; }

    batch.count = n;
    v4f tips[MAX_BRISTLES], shapes[MAX_BRISTLES];
    for ( int j = 0; j < n; ++j ) {
        const RenderElement& tip = first[j];
        tips[j] = tip.tip;
        shapes[j] = {tip.shape_axis_x, tip.shape_axis_y,
                     tip.shape == BrushShape_ELLIPSE ? tip.shape_aspect : 0.0f, (f32)tip.radius};
    }
    glScissor(0, 0, min(cols, n) * width, ((n + cols - 1) / cols) * height);
    gl::use_program(r->batch_program);
    batch.grid = {(f32)left, (f32)bottom, (f32)width, (f32)height};
    glUniform4fv(r->batch_grid, 1, batch.grid.d);
    glUniform4fv(r->batch_tips, n, tips[0].d);
    glUniform4fv(r->batch_shapes, n, shapes[0].d);
    return batch;
}

// Append independent GPU tip geometry while retaining one document stroke and render handle.
static void
gpu_append_stroke(RenderBackend* r, CanvasView* view, Stroke* stroke, bool working = false)
{
    RenderElement* root = get_render_element(stroke->render_handle);
    const i32 count = stroke->bristles ? root->bristle_count : 1;
    const Rect bounds = canvas_to_raster_bounding_rect(view, stroke->bounding_rect);
    const i64 first = r->clip_array.count;
    for ( i32 i = 0; i < count; ++i ) {
        RenderElement element = stroke->bristles ? root->bristle_elements[i] : *root;
        // Even a subpixel tip contributes fractional coverage. Only the
        // comparison benchmark reproduces the former one-pixel cutoff.
#if defined(TESTING)
        if ( r->legacy_bristle_cutoff && stroke->bristles && 2.0 * element.radius < view->scale ) {
            continue;
        }
#endif
        element.group_id = stroke->group_id;
        if ( stroke->bristles ) {
            if ( r->clip_array.count > first ) {
                r->clip_array.data[r->clip_array.count - 1].flags |= RenderElementFlags_MORE_TIPS;
            }
            element.flags |= RenderElementFlags_BRISTLE;
            if ( (stroke->flags & StrokeFlag_BRISTLE_ISOLATED)
                 && !(stroke->flags & (StrokeFlag_PRESERVE_OPACITY | StrokeFlag_ERASER | StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH)) ) {
                element.flags |= RenderElementFlags_BRISTLE_ISOLATED;
            }
            element.mask = root->mask;
        }
        if ( working ) { element.flags |= RenderElementFlags_WORKING; }
        element.raster_bounds = bounds;
        push(&r->clip_array, element);
    }
}
