#if defined(TESTING)
static bool gpu_bristle_cull_subpixel = true;
#endif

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
        if ( stroke->bristles
#if defined(TESTING)
             && gpu_bristle_cull_subpixel
#endif
             && 2.0 * element.radius < (double)view->scale ) {
            continue;
        }
        element.group_id = stroke->group_id;
        if ( stroke->bristles ) {
            if ( r->clip_array.count > first ) {
                r->clip_array.data[r->clip_array.count - 1].flags |= RenderElementFlags_MORE_TIPS;
            }
            element.flags |= RenderElementFlags_BRISTLE;
            element.mask = root->mask;
        }
        if ( working ) { element.flags |= RenderElementFlags_WORKING; }
        element.raster_bounds = bounds;
        push(&r->clip_array, element);
    }
}
