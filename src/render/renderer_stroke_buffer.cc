// Reverse deltas for the worker's replay_layer_texture. Each patch covers
// one complete document stroke, including all of its visible bristle tips.
static void
stroke_buffer_trim(StrokeBuffer* buffer, u64 budget, int limit = StrokeBuffer::capacity)
{
    int drop = 0;
    while ( buffer->bytes > budget || buffer->count - drop > limit ) {
        StrokePatch& p = buffer->patches[drop++];
        buffer->bytes -= p.bytes;
        glDeleteTextures(1, &p.texture);
    }
    if ( drop ) {
        buffer->count -= drop;
        memmove(buffer->patches, buffer->patches + drop, buffer->count * sizeof(StrokePatch));
    }
}

// Plan backwards to avoid allocating patches that would be evicted during
// this same replay. Never cross a backdrop, group or filter boundary.
static int
stroke_buffer_plan(RenderBackend* r, i64 start, i64 end, StrokePatch* plan)
{
    int count = 0;
    u64 available = r->stroke_budget;
    while ( end > start && count < StrokeBuffer::capacity ) {
        i64 first = end - 1;
        while ( first > start && (r->clip_array[first - 1].flags & RenderElementFlags_MORE_TIPS) ) { --first; }
        const RenderElement& e = r->clip_array[first];
        if ( !e.count || e.group_id || (e.flags & (RenderElementFlags_LAYER | RenderElementFlags_GROUP_BEGIN
             | RenderElementFlags_GROUP_RESUME | RenderElementFlags_BLUR | RenderElementFlags_OPACITY_SMOOTH)) ) { break; }
        Rect bounds = e.raster_bounds;
        // Include the two-pixel composite scissor and a rounding margin.
        int x = max(3, bounds.left) - 3;
        int top = max(3, bounds.top) - 3;
        int right = min(r->width - 3, bounds.right) + 3;
        int bottom = min(r->height - 3, bounds.bottom) + 3;
        if ( right <= x || bottom <= top ) { break; }
        u64 bytes = (u64)(right - x) * (bottom - top) * gl::color_texture_bytes_per_pixel(r->color_format);
        if ( bytes > available ) { break; }
        plan[count++] = {0, x, r->height - bottom, right - x, bottom - top, first, end, bytes};
        available -= bytes;
        end = first;
    }
    return count;
}

static void
stroke_buffer_capture(RenderBackend* r, StrokePatch patch)
{
    StrokeBuffer* buffer = &r->stroke_buffer;
    stroke_buffer_trim(buffer, r->stroke_budget - patch.bytes, StrokeBuffer::capacity - 1);
    glActiveTexture(GL_TEXTURE0);
    patch.texture = gl::new_color_texture(patch.w, patch.h, r->color_format);
    glBindTexture(GL_TEXTURE_2D, patch.texture);
    // At a stroke boundary the worker FBO contains the uncomposited paint.
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, patch.x, patch.y, patch.w, patch.h);
    glBindTexture(GL_TEXTURE_2D, r->eraser_texture);
    buffer->patches[buffer->count++] = patch;
    buffer->bytes += patch.bytes;
}

// Called only after validating every surviving element and effect. Check the
// entire chain before touching the cache, including coalesced undo requests.
static bool
stroke_buffer_rewind(RenderBackend* r, i64 target)
{
    StrokeBuffer& buffer = r->stroke_buffer;
    i64 cursor = r->replay_elements.count;
    if ( cursor <= target ) { return true; }
    int keep = buffer.count;
    while ( cursor > target && keep ) {
        const StrokePatch& p = buffer.patches[--keep];
        if ( p.after != cursor ) { return false; }
        cursor = p.before;
    }
    if ( cursor != target ) { return false; }

    // A small patch cannot share the full-size depth/stencil attachment.
    if ( !buffer.read_fbo ) { glGenFramebuffersEXT(1, &buffer.read_fbo); }
    glBindFramebufferEXT(GL_FRAMEBUFFER, buffer.read_fbo);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, r->replay_layer_texture);
    while ( buffer.count > keep ) {
        StrokePatch& p = buffer.patches[--buffer.count];
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, p.texture, 0);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, p.x, p.y, 0, 0, p.w, p.h);
        glDeleteTextures(1, &p.texture);
        buffer.bytes -= p.bytes;
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
    r->replay_elements.count = target;
    return true;
}
