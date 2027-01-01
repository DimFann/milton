// Portions from upstream src/renderer.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

static void
gpu_finish_ranges(DArray<RenderElement>* clip, i64 start, Layer* l, RenderElement marker)
{
    if (!l->groups) {
        push(clip,marker);
        return;
    }
    auto steps = merge_schedule(l->groups);
    std::vector<std::vector<RenderElement>> ranges(steps.size());
    for (i64 i=start; i<clip->count; ++i) {
        const auto& e = (*clip)[i];
        ranges[e.group_id].push_back(e);
    }
    // Empty ranges and their effects cannot contribute to this tile.
    // Keep operations with painted inputs even if they have no own ink.
    std::vector<int> painted(steps.size());
    for (size_t i=1; i<steps.size(); ++i)
        painted[i] = painted[i-1] + int(!ranges[i].empty());
    clip->count = start;
    unsigned depth = 0;
    bool seeded = false;
    for (auto step : steps) {
        auto* op = step.op;
        if (op && painted[op->id] == painted[op->id-op->span-1]) continue;
        bool resumed = depth > step.depth;
        while (depth < step.depth) {
            RenderElement begin = {};
            begin.flags = RenderElementFlags_GROUP_BEGIN;
            if (seeded) begin.flags |= RenderElementFlags_KEEP;
            seeded = false;
            push(clip,begin);
            ++depth;
        }
        if (resumed) {
            RenderElement resume = {};
            resume.flags = RenderElementFlags_GROUP_RESUME;
            push(clip,resume);
            --depth;
        }
        auto& strokes = ranges[op ? op->id : 0];
        for (const auto& stroke : strokes) push(clip,stroke);
        auto finish = marker;
        if (op) {
            finish.layer_alpha = op->alpha;
            finish.effects = op->effects;
        }
        if (step.keep) finish.flags |= RenderElementFlags_KEEP;
        if (step.under) finish.flags |= RenderElementFlags_UNDER;
        if (resumed && strokes.empty() && finish.layer_alpha == 1 && !finish.effects && !step.keep && !step.under)
            finish.flags |= RenderElementFlags_GROUP_COMPOSITE;
        push(clip,finish);
        seeded = step.keep;
    }
}

bool
gpu_needs_navigation_preview(RenderBackend* r)
{
    for ( const RenderElement& element : r->clip_array ) {
        if ( element.flags & (RenderElementFlags_BLUR | RenderElementFlags_OPACITY_SMOOTH) ) {
            return true;
        }
        if ( element.flags & RenderElementFlags_LAYER ) {
            for ( LayerEffect* effect = element.effects; effect; effect = effect->next ) {
                if ( effect->enabled && effect->type == LayerEffectType_BLUR ) { return true; }
            }
        }
    }
    return false;
}

static bool
gpu_stroke_far_from_view(Rect bounds, Rect screen_bounds)
{
    double width = canvas_coordinate_difference(screen_bounds.right, screen_bounds.left);
    double height = canvas_coordinate_difference(screen_bounds.bottom, screen_bounds.top);
    return canvas_coordinate_difference(screen_bounds.left, bounds.right) > 4.0 * width
           || canvas_coordinate_difference(bounds.left, screen_bounds.right) > 4.0 * width
           || canvas_coordinate_difference(screen_bounds.top, bounds.bottom) > 4.0 * height
           || canvas_coordinate_difference(bounds.top, screen_bounds.bottom) > 4.0 * height;
}

void
gpu_clip_strokes_and_update(Arena* arena,
                            RenderBackend* r,
                            CanvasView* view,
                            i64 scale,
                            Layer* root_layer, Stroke* working_stroke,
                            i32 x, i32 y, i32 w, i32 h, ClipFlags flags)
{
    r->tile_arena = arena;
    r->tile_root = root_layer;
    r->tile_working = working_stroke;
    r->tile_view = *view;
    r->tile_view.scale = scale;
    if ( r->preview_background && (flags & ClipFlags_TILE_SCENE) ) { return; }
    DArray<RenderElement>* clip_array = &r->clip_array;

    RenderElement layer_element = {};
    layer_element.flags |= RenderElementFlags_LAYER;

    Rect screen_bounds = raster_to_canvas_bounding_rect(view, x, y, w, h, scale);
    CanvasView render_view = *view;
    render_view.scale = scale;

    reset(clip_array);
    r->cook_pending = 0;
    const bool liquefy_preview = r->liquefy_preview_valid
                                 && (r->flags & RenderBackendFlags_LIQUEFY_DRAG)
                                 && !(r->flags & (RenderBackendFlags_NAVIGATION_PREVIEW
                                                  | RenderBackendFlags_HISTORY_CHANGED
                                                  | RenderBackendFlags_SELECTION_TRANSFORMING))
                                 && memcmp(&r->tile_view, &r->liquefy_preview_view, sizeof(CanvasView)) == 0;
    if ( (r->canvas_worker || r->moving || liquefy_preview) && (flags & ClipFlags_TILE_SCENE) ) {
        // These presentation paths only need the scene references above.
        r->cook_burst_done = 0;
        return;
    }
    i64 cooked_this_pass = 0;
    i64 new_master_tips = 0;
    // Shared paths can upload an entire canvas inside the CPU time budget.
    // Bound the pending tip draws too, so the worker still publishes early ink.
    constexpr i64 tips_per_preview = 1024;

    if (screen_bounds.left != screen_bounds.right &&
        screen_bounds.top != screen_bounds.bottom) {
        #if MILTON_ENABLE_PROFILING
        {
            r->clipped_count = 0;
        }
        #endif
        for ( Layer* l = onion_layer(r,nullptr,root_layer);
              l != NULL;
              l = onion_layer(r,l,l->next) ) {
            if ( !(l->flags & LayerFlags_VISIBLE) ) {
                // Skip invisible layers.
                continue;
            }
            if ((flags & ClipFlags_SELECTION_ONLY) && l->id!=r->moving->layer_id) continue;
            int selected=0;
            i64 layer_start = clip_array->count;

            StrokeBucket* bucket = &l->strokes.root;
            i64 bucket_i = 0;

            while ( bucket ) {
                i64 count = 0;
                if ( l->strokes.count < bucket_i * STROKELIST_BUCKET_COUNT ) {
                    // There is an allocated bucket but we have already iterated
                    // through all the actual strokes.
                    break;
                }
                if ( l->strokes.count - bucket_i*STROKELIST_BUCKET_COUNT >= STROKELIST_BUCKET_COUNT ) {
                    count = STROKELIST_BUCKET_COUNT;
                } else {
                    count = l->strokes.count % STROKELIST_BUCKET_COUNT;
                }

                Rect bbox = bucket->bounding_rect;

                b32 bucket_outside =   screen_bounds.left   > bbox.right
                                    || screen_bounds.top    > bbox.bottom
                                    || screen_bounds.right  < bbox.left
                                    || screen_bounds.bottom < bbox.top;

                if ( !bucket_outside ) {
                    for ( i64 i = 0; i < count; ++i ) {
                        if ( gpu_render_cancelled(r) ) { return; }
                        if (flags & (ClipFlags_SELECTION_ONLY | ClipFlags_SELECTION_BASE)) {
                            i64 index=bucket_i*STROKELIST_BUCKET_COUNT+i;
                            if (moving_stroke(r->moving,l,index,selected)!=bool(flags & ClipFlags_SELECTION_ONLY)) continue;
                        }
                        Stroke* s = &bucket->data[i];
                        if (!l->shows(*s)) continue;

                        if ( s != NULL ) {
                            Rect bounds = s->bounding_rect;

                            if (s->mask && !masked_render_bounds(s,bounds)) continue;
                            b32 stroke_outside =   screen_bounds.left   > bounds.right
                                                || screen_bounds.top    > bounds.bottom
                                                || screen_bounds.right  < bounds.left
                                                || screen_bounds.bottom < bounds.top;

                            if ( !stroke_outside && bounds.left != bounds.right && bounds.top != bounds.bottom ) {
                                if ( flags & ClipFlags_TILE_SCENE ) {
                                    RenderElement element = {};
                                    if ( s->flags & StrokeFlag_BLUR ) { element.flags |= RenderElementFlags_BLUR; }
                                    if ( s->flags & StrokeFlag_OPACITY_SMOOTH ) {
                                        element.flags |= RenderElementFlags_OPACITY_SMOOTH;
                                    }
                                    element.group_id = s->group_id;
                                    push(clip_array, element);
                                    continue;
                                }
                                if ( (flags & ClipFlags_NAVIGATION_PREVIEW)
                                     && (s->flags & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH)) ) {
                                    // Retain visibility metadata without preparing invisible blur geometry.
                                    RenderElement element = {};
                                    element.flags = RenderElementFlags_BLUR;
                                    if ( s->flags & StrokeFlag_OPACITY_SMOOTH ) {
                                        element.flags |= RenderElementFlags_OPACITY_SMOOTH;
                                    }
                                    element.group_id = s->group_id;
                                    push(clip_array, element);
                                    continue;
                                }
                                Stroke local{};
                                Stroke* master = s;
                                if ((s->large_dab || (s->mask && s->mask->render_clip)) && &local_dab_geometry(*s,local)==&local) s=&local;
                                RenderElement* existing = (RenderElement*)s->render_handle;
                                b32 needs_cook = gpu_stroke_needs_cook(existing, r, s);
                                if ( needs_cook && r->cook_deadline && cooked_this_pass > 0
                                     && (new_master_tips >= tips_per_preview || perf_counter() > r->cook_deadline) ) {
                                    r->cook_pending++;
                                    continue;
                                }
                                if ( needs_cook ) { cooked_this_pass++; r->cook_burst_done++; }
                                gpu_cook_stroke(arena, r, s);
                                master->render_handle = s->render_handle;
                                if ( gpu_render_cancelled(r) ) { return; }
                                i64 start = clip_array->count;
                                gpu_append_stroke(r, &render_view, s);
                                if ( needs_cook && s->bristles && clip_array->count > start
                                     && clip_array->data[start].tip.w ) {
                                    new_master_tips += clip_array->count - start;
                                }
                            }
                            else if ( stroke_outside && ( flags & ClipFlags_UPDATE_GPU_DATA ) ) {
                                if ( gpu_stroke_far_from_view(bounds, screen_bounds) ) {
                                    gpu_free_strokes(s, 1, r, false);
                                }
                            }
                        }
                    }
                }
                else {
                    if ( flags & ClipFlags_UPDATE_GPU_DATA ) { gpu_free_strokes(bucket->data, count, r, false); }
                }
                #if MILTON_ENABLE_PROFILING
                {
                    for ( i64 i = 0; i < count; ++i ) {
                        Stroke* s = &bucket->data[i];
                        RenderElement* re = get_render_element(s->render_handle);
                        if ( re && re->vbo_stroke != 0 ) {
                            r->clipped_count++;
                        }
                    }
                }
                #endif
                bucket = bucket->next;
                bucket_i += 1;
            }

            // Add the working stroke on the current layer.
            if ( working_stroke->layer_id == l->id ) {
                if ( working_stroke->num_points > 0 && !(working_stroke->flags & StrokeFlag_CUT) ) {
                    RenderElement element = {};
                    if ( flags & ClipFlags_TILE_SCENE ) {
                        if ( working_stroke->flags & StrokeFlag_BLUR ) { element.flags |= RenderElementFlags_BLUR; }
                        if ( working_stroke->flags & StrokeFlag_OPACITY_SMOOTH ) {
                            element.flags |= RenderElementFlags_OPACITY_SMOOTH;
                        }
                    } else if ( (flags & ClipFlags_NAVIGATION_PREVIEW)
                                && (working_stroke->flags
                                    & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH)) ) {
                        element.flags = RenderElementFlags_BLUR;
                        if ( working_stroke->flags & StrokeFlag_OPACITY_SMOOTH ) {
                            element.flags |= RenderElementFlags_OPACITY_SMOOTH;
                        }
                    } else {
                        gpu_cook_stroke(arena, r, working_stroke, CookStroke_UPDATE_WORKING_STROKE);
                        if ( gpu_render_cancelled(r) ) { return; }
                        gpu_append_stroke(r, &render_view, working_stroke, true);
                    }
                    if ( (flags & ClipFlags_TILE_SCENE) || element.flags ) {
                        element.flags |= RenderElementFlags_WORKING;
                        element.raster_bounds = canvas_to_raster_bounding_rect(&render_view, bounding_box_for_stroke(working_stroke));
                        push(clip_array, element);
                    }
                }
            }

            layer_element.layer_alpha = l->alpha;
            layer_element.effects = l->effects;
            gpu_finish_ranges(clip_array,layer_start,l,layer_element);
            auto* p = &(*clip_array)[clip_array->count - 1];
            p->layer_alpha = l->alpha;
            p->effects = l->effects;
            if ( l->id == view->working_layer_id ) { p->flags |= RenderElementFlags_ACTIVE_LAYER; }
        }
    }
    if ( r->cook_pending == 0 ) { r->cook_burst_done = 0; }
}

static void
gpu_fill_with_texture(RenderBackend* r, float alpha = 1.0f)
{
    // Assumes that texture object is already bound.
    gl::use_program(r->texture_fill_program);
    gl::set_uniform_f(r->texture_fill_program, "u_alpha", alpha);
    {
        GLint t_loc = glGetAttribLocation(r->texture_fill_program, "a_position");
        if ( t_loc >= 0 ) {
            glBindBuffer(GL_ARRAY_BUFFER, r->vbo_screen_quad);
            glEnableVertexAttribArray((GLuint)t_loc);
            glVertexAttribPointer(/*attrib location*/ (GLuint)t_loc,
                                  /*size*/ 2, GL_FLOAT, /*normalize*/ GL_FALSE,
                                  /*stride*/ 0, /*ptr*/ 0);
            glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        }
    }
}

enum BoxFilterPass
{
    BoxFilterPass_VERTICAL = 0,
    BoxFilterPass_HORIZONTAL = 1,
};

static i64
layer_blur_kernel_size(const LayerEffect* effect, i32 scale)
{
    return (i64)effect->blur.kernel_size * effect->blur.original_scale / scale;
}

static void
box_filter_pass(RenderBackend* r, i64 kernel_size, int direction, bool large_kernel)
{
    gl::use_program(r->blur_program);
    gl::set_uniform_i(r->blur_program, "u_kernel_size", large_kernel || kernel_size <= 1 ? 0 : (i32)kernel_size);
    gl::set_uniform_i(r->blur_program, "u_large_kernel", large_kernel);
    if ( large_kernel ) {
        gl::set_uniform_i(r->blur_program, "u_large_odd", (i32)(kernel_size % 2));
        gl::set_uniform_f(r->blur_program, "u_large_inverse", (f32)(1.0 / (double)kernel_size));
        gl::set_uniform_f(r->blur_program, "u_large_half_weight", (f32)((double)(kernel_size / 2) / (double)kernel_size));
    }
    GLint t_loc = glGetAttribLocation(r->blur_program, "a_position");
    if ( t_loc >= 0 ) {
        gl::set_uniform_i(r->blur_program, "u_direction", direction);
        {
            glBindBuffer(GL_ARRAY_BUFFER, r->vbo_screen_quad);
            glEnableVertexAttribArray((GLuint)t_loc);
            glVertexAttribPointer(/*attrib location*/ (GLuint)t_loc,
                                  /*size*/ 2, GL_FLOAT, /*normalize*/ GL_FALSE,
                                  /*stride*/ 0, /*ptr*/ 0);
            glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        }
    }
}
