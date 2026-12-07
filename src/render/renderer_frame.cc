gpu_render_canvas(RenderBackend* r, i32 view_x, i32 view_y,
                  i32 view_width, i32 view_height, float background_alpha=1.0f,
                  bool navigation_preview = false)
{
    PUSH_GRAPHICS_GROUP("render_canvas");
#if defined(TESTING)
    r->replay_cache_hit = false;
    r->blur_filter_runs = 0;
    r->opacity_stroke_runs = 0;
#endif

    // FLip it. GL is bottom-left.
    i32 x = view_x;
    i32 y = r->height - (view_y+view_height);
    i32 w = view_width;
    i32 h = view_height;
    glScissor(x, y, w, h);

    glClearDepth(0.0f);

    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);

    GLenum texture_target;
    texture_target = GL_TEXTURE_2D;

    GLuint layer_texture = r->helper_texture;

    if ( background_alpha != 0.0f ) {
        // Not sure if this works OK with background_alpha != 1.0f
        glClearColor(r->background_color.r, r->background_color.g,
                     r->background_color.b, background_alpha);
    } else {
        glClearColor(0,0,0,0);
    }

    glBindTexture(texture_target, r->eraser_texture);

    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target,
                              r->eraser_texture, 0);

    glClear(GL_COLOR_BUFFER_BIT);

    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target,
                              r->canvas_texture, 0);

    glClear(GL_COLOR_BUFFER_BIT);

    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target,
                              layer_texture, 0);
    glClearColor(0,0,0,0);

    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthFunc(GL_NOTEQUAL);

    if ( r->tile_underlay_texture ) {
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glBindTexture(GL_TEXTURE_2D, r->tile_underlay_texture);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        gpu_fill_with_texture(r);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->eraser_texture, 0);
        gpu_fill_with_texture(r);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, layer_texture, 0);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
    }

    DArray<RenderElement>* clip_array = &r->clip_array;

    auto stroke_pass = [r](RenderElement* re, GLuint program, const StrokeShaderLocations* loc) {
        if ( re->masked ) {
            if ( re->mask_hidden ) { return; }
            // Even-odd fill of each clip level into its own stencil bit, then draw only where all levels pass.
            GLuint bits = (1u << re->mask_levels) - 1u;
            GLboolean depth_test = glIsEnabled(GL_DEPTH_TEST);
            glEnable(GL_STENCIL_TEST);
            glStencilMask(0xFF);
            glClearStencil(0);
            glClear(GL_STENCIL_BUFFER_BIT);
            if ( re->mask_levels ) {
                glDisable(GL_DEPTH_TEST);
                glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
                glStencilFunc(GL_ALWAYS, 0, 0xFF);
                glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT);
                GLuint mask_program = r->stroke_clear_program;
                gl::use_program(mask_program);
                // Arrays left enabled by stroke programs are shorter than the fans; disable them all.
                for ( GLuint loc = 0; loc < 8; ++loc ) { glDisableVertexAttribArray(loc); }
                if ( r->stroke_clear_locations.a_position >= 0 ) {
                    GLuint attr = (GLuint)r->stroke_clear_locations.a_position;
                    glBindBuffer(GL_ARRAY_BUFFER, re->vbo_mask);
                    glEnableVertexAttribArray(attr);
                    glVertexAttribPointer(attr, 3, GL_FLOAT, GL_FALSE, 0, 0);
                }
                for ( i32 k = 0; k < re->mask_levels; ++k ) {
                    glStencilMask(1u << k);
                    glDrawArrays(GL_TRIANGLE_FAN, re->mask_first[k], re->mask_count[k]);
                }
                glStencilMask(0xFF);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                if ( depth_test ) { glEnable(GL_DEPTH_TEST); }
            }
            glStencilFunc(GL_EQUAL, re->mask_ref, bits);
            glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
        }
        gl::use_program(program);
        if ( loc->u_brush_color >= 0 ) { glUniform4fv(loc->u_brush_color, 1, re->color.d); }
        if ( loc->u_radius >= 0 ) { glUniform1f(loc->u_radius, (f32)re->radius); }
        if ( loc->u_use_bitmap >= 0 ) {
            glUniform1i(loc->u_use_bitmap, re->bitmap != nullptr);
            if ( re->bitmap ) {
                glActiveTexture(GL_TEXTURE3);
                const GLuint texture = gpu_bitmap_texture(r, re->bitmap);
                glBindTexture(GL_TEXTURE_2D, texture);
                glActiveTexture(GL_TEXTURE0);
                glUniform1i(loc->u_bitmap_tip, 3);
                glUniform1f(loc->u_bitmap_spacing, re->bitmap_spacing);
                glUniform2f(loc->u_bitmap_tip_size, (f32)re->bitmap->width, (f32)re->bitmap->height);
            }
        }
        if ( loc->u_shape >= 0 ) { glUniform1i(loc->u_shape, re->shape); }
        if ( loc->u_dynamic_angle >= 0 ) { glUniform1i(loc->u_dynamic_angle, re->dynamic_angle); }
        if ( loc->u_size_pressure >= 0 ) { glUniform1i(loc->u_size_pressure, re->pressure_size); }
        if ( loc->u_size_min >= 0 ) { glUniform1f(loc->u_size_min, re->pressure_size_min); }
        if ( loc->u_shape_axis >= 0 ) { glUniform2f(loc->u_shape_axis, re->shape_axis_x, re->shape_axis_y); }
        if ( loc->u_shape_aspect >= 0 ) { glUniform1f(loc->u_shape_aspect, re->shape_aspect); }
        if ( loc->u_corner_radius >= 0 ) { glUniform1f(loc->u_corner_radius, re->corner_radius); }

        DEBUG_gl_validate_buffer(re->vbo_stroke);
        DEBUG_gl_validate_buffer(re->vbo_pointa);
        DEBUG_gl_validate_buffer(re->vbo_pointb);
        DEBUG_gl_validate_buffer(re->indices);
        if ( loc->a_pointa >= 0 ) {
            GLuint attr = (GLuint)loc->a_pointa;
            glBindBuffer(GL_ARRAY_BUFFER, re->vbo_pointa);
            glEnableVertexAttribArray(attr);
            glVertexAttribPointer(attr, 4, GL_FLOAT, GL_FALSE, 0, 0);
        }
        if ( loc->a_pointb >= 0 ) {
            GLuint attr = (GLuint)loc->a_pointb;
            glBindBuffer(GL_ARRAY_BUFFER, re->vbo_pointb);
            glEnableVertexAttribArray(attr);
            glVertexAttribPointer(attr, 4, GL_FLOAT, GL_FALSE, 0, 0);
        }
        if ( loc->a_position >= 0 ) {
            GLuint attr = (GLuint)loc->a_position;
            glBindBuffer(GL_ARRAY_BUFFER, re->vbo_stroke);
            glEnableVertexAttribArray(attr);
            glVertexAttribPointer(attr, 4, GL_FLOAT, GL_FALSE, 0, 0);
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, re->indices);
        glDrawElements(GL_TRIANGLES, re->count, GL_UNSIGNED_SHORT, 0);
        if ( re->masked ) { glDisable(GL_STENCIL_TEST); }
    };

    auto set_stroke_info = [r](RenderElement* re, f32 master_alpha) {
        const StrokeShaderLocations* loc = &r->stroke_info_locations;
        gl::use_program(r->stroke_info_program);
        if ( loc->u_use_pressure >= 0 ) {
            glUniform1i(loc->u_use_pressure, (re->flags & RenderElementFlags_PRESSURE_TO_OPACITY) != 0);
        }
        if ( loc->u_use_distance >= 0 ) {
            glUniform1i(loc->u_use_distance, (re->flags & RenderElementFlags_DISTANCE_TO_OPACITY) != 0);
        }
        if ( loc->u_master_alpha >= 0 ) { glUniform1f(loc->u_master_alpha, master_alpha); }
        if ( loc->u_opacity_min >= 0 ) { glUniform1f(loc->u_opacity_min, re->min_opacity); }
        if ( loc->u_hardness >= 0 ) { glUniform1f(loc->u_hardness, re->hardness); }
    };
    auto set_eraser_from_info = [r](i32 value) {
        gl::use_program(r->stroke_eraser_program);
        if ( r->stroke_eraser_locations.u_from_info >= 0 ) {
            glUniform1i(r->stroke_eraser_locations.u_from_info, value);
        }
    };
    auto set_stroke_aa_rim = [r](i32 value) {
        gl::use_program(r->stroke_program);
        if ( r->stroke_locations.u_aa_rim >= 0 ) {
            glUniform1i(r->stroke_locations.u_aa_rim, value);
        }
    };

    auto scissor_stroke = [&](RenderElement* re, int padding) {
        int left = max(x, re->raster_bounds.left - padding);
        int right = min(x + w, re->raster_bounds.right + padding);
        int top = max(r->height - y - h, re->raster_bounds.top - padding);
        int bottom = min(r->height - y, re->raster_bounds.bottom + padding);
        glScissor(left, r->height - bottom, max(0, right - left), max(0, bottom - top));
    };
    // Renders one stroke's premultiplied alpha (times color) into opacity_stroke_texture, without self-overlap.
    auto render_opacity_stroke = [&](RenderElement* re, f32 master_alpha, v4f color) {
#if defined(TESTING)
        ++r->opacity_stroke_runs;
#endif
        scissor_stroke(re, 2);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->opacity_stroke_texture, 0);
        glClearColor(0,0,0,0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->stroke_info_texture, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_MAX, GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE);
        set_stroke_info(re, master_alpha);
        stroke_pass(re, r->stroke_info_program, &r->stroke_info_locations);

        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->opacity_stroke_texture, 0);
        glBindTexture(texture_target, r->stroke_info_texture);
        glEnable(GL_DEPTH_TEST);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        RenderElement fill = *re;
        fill.color = color;
        stroke_pass(&fill, r->stroke_fill_program_pressure, &r->stroke_fill_pressure_locations);
    };
    auto apply_preserve_opacity = [&](RenderElement* re, GLuint target) {
        if ( !r->blur_brush_textures[0] ) {
            for ( GLuint& texture : r->blur_brush_textures ) {
                texture = gl::new_color_texture(r->width, r->height, r->color_format);
            }
        }
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        GLuint program = r->blur_brush_program;
        gl::use_program(program);
        gl::vertex_attrib_v2f(program, "a_position", r->vbo_screen_quad);
        scissor_stroke(re, 2);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, r->opacity_stroke_texture);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(texture_target, target);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->blur_brush_textures[0], 0);
        gl::set_uniform_i(program, "u_pass", 3);
        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE0);
        // The shader can't read the layer it writes, so the result is copied back over the stroke's bounds.
        glBindTexture(texture_target, r->blur_brush_textures[0]);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, target, 0);
        gpu_fill_with_texture(r);
        glScissor(x, y, w, h);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    };
    auto apply_blur = [&](RenderElement* re, GLuint target, b32 opacity_smoothing) {
#if defined(TESTING)
        ++r->blur_filter_runs;
#endif
        if ( !r->blur_brush_textures[0] ) {
            for ( GLuint& texture : r->blur_brush_textures ) {
                texture = gl::new_color_texture(r->width, r->height, r->color_format);
            }
        }
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        GLuint program = r->blur_brush_program;
        gl::use_program(program);
        float sigma = (float)re->radius / (6.0f * r->scale);
        int stages = 1;
        float variance = 1.0f;
        while ( variance < sigma * sigma ) {
            variance = 4.0f * variance + 1.0f;
            ++stages;
        }
        float first_step = sigma / sqrtf(variance);
        gl::vertex_attrib_v2f(program, "a_position", r->vbo_screen_quad);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE0);
        // The cascaded filter's support is less than 0.6 brush radii on each axis.
        scissor_stroke(re, (int)ceilf(0.6f * re->radius / r->scale) + 2);
        for ( int pass = 0; pass < 2 * stages; ++pass ) {
            glBindTexture(texture_target, pass == 0 ? target : r->blur_brush_textures[(pass - 1) % 2]);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target,
                                      r->blur_brush_textures[pass % 2], 0);
            gl::set_uniform_i(program, "u_pass", pass / stages);
            gl::set_uniform_f(program, "u_step", ldexpf(first_step, pass % stages));
            glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        }
        scissor_stroke(re, 1);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(texture_target, r->blur_brush_textures[1]);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, r->opacity_stroke_texture);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(texture_target, target);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->blur_brush_textures[0], 0);
        gl::set_uniform_i(program, "u_pass", opacity_smoothing ? 4 : 2);
        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(texture_target, r->blur_brush_textures[0]);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, target, 0);
        gpu_fill_with_texture(r);
        glScissor(x, y, w, h);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    };
    // Keep the checkpoint before the active layer's marker, even between strokes,
    // so pen-down and pen-up can reuse and extend the same completed prefix.
    i64 cache_end = clip_array->count;
    bool cache_has_expensive_strokes = false;
    for ( i64 i = 0; i < clip_array->count; ++i ) {
        const RenderElement& element = clip_array->data[i];
        if ( element.flags & (RenderElementFlags_WORKING | RenderElementFlags_ACTIVE_LAYER) ) {
            cache_end = i;
            break;
        }
        cache_has_expensive_strokes |= (element.count > 0 && element.bitmap)
                                    || (element.flags & (RenderElementFlags_BLUR
                                                        | RenderElementFlags_OPACITY_SMOOTH)) != 0;
    }
    // The prefix cache stores paint and backdrop, not the exact child composite.
    bool exact_group_end = cache_end < clip_array->count
                           && (clip_array->data[cache_end].flags & RenderElementFlags_GROUP_COMPOSITE);
    bool cacheable = !exact_group_end && !r->tile_internal && cache_has_expensive_strokes && !navigation_preview && !r->cook_pending && view_x == 0 && view_y == 0
                     && view_width == r->width && view_height == r->height;
    auto cache_element = [](const RenderElement& element) {
        u64 effects = 0;
        if ( element.flags & RenderElementFlags_LAYER ) {
            for ( LayerEffect* effect = element.effects; effect; effect = effect->next ) { ++effects; }
        }
        return ReplayCacheElement{element.revision, effects, element.flags,
                                  (element.flags & RenderElementFlags_LAYER) ? element.layer_alpha : 0.0f};
    };
    auto cache_effect = [](const LayerEffect& effect) {
        return ReplayCacheEffect{effect.type, effect.enabled, effect.blur.original_scale, effect.blur.kernel_size};
    };
    bool cache_matches = cacheable && r->replay_valid && r->replay_elements.count <= cache_end
                         && r->replay_background_alpha == background_alpha;
    i64 effect_index = 0;
    for ( i64 i = 0; cache_matches && i < r->replay_elements.count; ++i ) {
        const RenderElement& element = clip_array->data[i];
        ReplayCacheElement key = cache_element(element);
        cache_matches = memcmp(&key, &r->replay_elements.data[i], sizeof(key)) == 0;
        if ( element.flags & RenderElementFlags_LAYER ) {
            for ( LayerEffect* effect = element.effects; cache_matches && effect; effect = effect->next ) {
                ReplayCacheEffect key = cache_effect(*effect);
                cache_matches = effect_index < r->replay_effects.count
                                && memcmp(&key, &r->replay_effects.data[effect_index], sizeof(key)) == 0;
                ++effect_index;
            }
        }
    }
    cache_matches = cache_matches && effect_index == r->replay_effects.count;
    bool cache_complete = cache_matches && r->replay_elements.count == cache_end;
    auto copy_texture = [&](GLuint source, GLuint target) {
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(texture_target, source);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, target, 0);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        gpu_fill_with_texture(r);
    };
    auto resume_layer = [&]() {
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, layer_texture, 0);
        glBindTexture(texture_target, r->eraser_texture);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    };
    auto save_cache = [&]() {
        if ( !r->replay_layer_texture ) {
            r->replay_layer_texture = gl::new_color_texture(r->width, r->height, r->color_format);
            r->replay_canvas_texture = gl::new_color_texture(r->width, r->height, r->color_format);
        }
        copy_texture(layer_texture, r->replay_layer_texture);
        copy_texture(r->canvas_texture, r->replay_canvas_texture);
        resume_layer();
        reset(&r->replay_elements);
        reset(&r->replay_effects);
        for ( i64 i = 0; i < cache_end; ++i ) {
            const RenderElement& element = clip_array->data[i];
            push(&r->replay_elements, cache_element(element));
            if ( element.flags & RenderElementFlags_LAYER ) {
                for ( LayerEffect* effect = element.effects; effect; effect = effect->next ) {
                    push(&r->replay_effects, cache_effect(*effect));
                }
            }
        }
        r->replay_background_alpha = background_alpha;
        r->replay_valid = true;
    };
    i64 render_start = 0;
    if ( cache_matches ) {
        copy_texture(r->replay_layer_texture, layer_texture);
        copy_texture(r->replay_canvas_texture, r->canvas_texture);
        copy_texture(r->replay_canvas_texture, r->eraser_texture);
        resume_layer();
        render_start = r->replay_elements.count;
#if defined(TESTING)
        r->replay_cache_hit = true;
#endif
    }

    PUSH_GRAPHICS_GROUP("render elements");
    i64 group_depth = 0;
    GLuint completed_group_canvas = 0;
    for ( i64 i = render_start; i < (i64)clip_array->count; i++ ) {
        if ( cacheable && !cache_complete && i == cache_end ) { save_cache(); }
        RenderElement* re = &clip_array->data[i];

        if ( re->flags & RenderElementFlags_GROUP_BEGIN ) {
            if ( group_depth == r->group_textures.count ) { push(&r->group_textures, GroupRenderTextures{}); }
            GroupRenderTextures& group = r->group_textures[group_depth++];
            if ( !group.canvas ) {
                group.canvas = gl::new_color_texture(r->width, r->height, r->color_format);
                group.paint = gl::new_color_texture(r->width, r->height, r->color_format);
                group.eraser = gl::new_color_texture(r->width, r->height, r->color_format);
            } else if ( group.width != r->width || group.height != r->height ) {
                gl::resize_color_texture(group.canvas, r->width, r->height, r->color_format);
                gl::resize_color_texture(group.paint, r->width, r->height, r->color_format);
                gl::resize_color_texture(group.eraser, r->width, r->height, r->color_format);
            }
            group.width = r->width; group.height = r->height;
            group.saved_canvas = r->canvas_texture;
            group.saved_eraser = r->eraser_texture;
            copy_texture(r->canvas_texture, group.canvas);
            copy_texture(r->canvas_texture, group.eraser);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, group.paint, 0);
            glClearColor(0,0,0,0);
            glClear(GL_COLOR_BUFFER_BIT);
            r->canvas_texture = group.canvas;
            r->eraser_texture = group.eraser;
            resume_layer();
            continue;
        }
        if ( re->flags & RenderElementFlags_GROUP_RESUME ) {
            mlt_assert(group_depth > 0);
            GroupRenderTextures& group = r->group_textures[--group_depth];
            completed_group_canvas = group.canvas;
            copy_texture(group.paint, layer_texture);
            r->canvas_texture = group.saved_canvas;
            r->eraser_texture = group.saved_eraser;
            resume_layer();
            continue;
        }
        if ( re->flags & RenderElementFlags_LAYER ) {
            // Layer render element.
            // The current framebuffer's color attachment is layer_texture.

            // Before we fill canvas_texture with the contents of
            // layer_texture, we apply all layer effects.

            GLuint layer_post_effects = layer_texture;
            {
                // eraser_texture will be rewritten below with the
                // contents of canvas_texture. We use it here for
                // the layer effects.
                GLuint out_texture = r->eraser_texture;
                GLuint in_texture  = layer_texture;
                glDisable(GL_BLEND);
                glDisable(GL_DEPTH_TEST);
                for ( LayerEffect* e = re->effects; e != NULL; e = e->next ) {
                    if ( e->enabled == false ) { continue; }
                    if ( navigation_preview ) { continue; }

                    if ( e->type == LayerEffectType_BLUR ) {
                        glBindTexture(texture_target, in_texture);
                        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                  texture_target, out_texture, 0);

                        i64 kernel_size = layer_blur_kernel_size(e, r->scale);
                        bool large_vertical = kernel_size > 2 * (i64)r->height + 2;
                        bool large_horizontal = kernel_size > 2 * (i64)r->width + 2;
                        // Three box filter iterations approximate a Gaussian blur
                        for (int blur_iter = 0; blur_iter < 3; ++blur_iter) {
                            // Box filter implementation uses the separable property.
                            // Apply horizontal pass and then vertical pass.
                            box_filter_pass(r, kernel_size, BoxFilterPass_VERTICAL, large_vertical);
                            swap(out_texture, in_texture);
                            glBindTexture(texture_target, in_texture);
                            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                      texture_target, out_texture, 0);


                            box_filter_pass(r, kernel_size, BoxFilterPass_HORIZONTAL, large_horizontal);
                            swap(out_texture, in_texture);
                            glBindTexture(texture_target, in_texture);
                            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                      texture_target, out_texture, 0);

                        }
                        swap(out_texture, in_texture);
                        glBindTexture(texture_target, in_texture);
                        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                  texture_target, out_texture, 0);
                        layer_post_effects = out_texture;
                    }
                }
                glEnable(GL_BLEND);
                glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                glEnable(GL_DEPTH_TEST);
            }

            if ( r->tile_paint_texture ) {
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_BLEND);
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->tile_paint_texture, 0);
                glBindTexture(texture_target, layer_post_effects);
                gpu_fill_with_texture(r);
                glEnable(GL_DEPTH_TEST);
                glEnable(GL_BLEND);
            }
            // Blit layer contents to canvas_texture
            {
                if ( group_depth ) {
                    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                              texture_target, r->group_textures[group_depth - 1].paint, 0);
                    glBindTexture(texture_target, layer_post_effects);
                    glDisable(GL_DEPTH_TEST);
                    gpu_fill_with_texture(r, re->layer_alpha);
                }
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                          texture_target, r->canvas_texture, 0);
                glBindTexture(texture_target, layer_post_effects);

                glDisable(GL_DEPTH_TEST);

                if ( re->flags & RenderElementFlags_GROUP_COMPOSITE ) {
                    // Preserve low-alpha texels exactly; regrouping their rounding can alter FXAA.
                    glDisable(GL_BLEND);
                    glBindTexture(texture_target, completed_group_canvas);
                    gpu_fill_with_texture(r);
                    glEnable(GL_BLEND);
                } else {
                    gpu_fill_with_texture(r, re->layer_alpha);
                }

                glEnable(GL_DEPTH_TEST);
            }

            // Copy canvas_texture's contents to the eraser_texture.
            {
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                          texture_target, r->eraser_texture, 0);
                glBindTexture(texture_target, r->canvas_texture);

                glDisable(GL_BLEND);
                glDisable(GL_DEPTH_TEST);

                gpu_fill_with_texture(r);

                // Clear the layer texture.
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                          texture_target, layer_texture, 0);
                glClearColor(0,0,0,0);
                glClear(GL_COLOR_BUFFER_BIT);

                glBindTexture(texture_target, r->eraser_texture);

                glEnable(GL_DEPTH_TEST);
                glEnable(GL_BLEND);
            }
        }
        // If this render element is not a layer, then it is a stroke.
        else {
            if ( navigation_preview
                 && (re->flags & (RenderElementFlags_BLUR | RenderElementFlags_OPACITY_SMOOTH)) ) {
                continue;
            }
            if ( re->count > 0 ) {
                if ( re->flags & (RenderElementFlags_BLUR | RenderElementFlags_OPACITY_SMOOTH
                                  | RenderElementFlags_PRESERVE_OPACITY) ) {
                    if ( !r->opacity_stroke_texture ) {
                        r->opacity_stroke_texture = gl::new_color_texture(r->width, r->height, r->color_format);
                    }
                    if ( re->flags & (RenderElementFlags_BLUR | RenderElementFlags_OPACITY_SMOOTH) ) {
                        render_opacity_stroke(re, re->master_alpha, {1,1,1,1});
                        apply_blur(re, layer_texture,
                                   (re->flags & RenderElementFlags_OPACITY_SMOOTH) != 0);
                    } else {
                        render_opacity_stroke(re, 1.0f, re->color);
                        apply_preserve_opacity(re, layer_texture);
                    }
                    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, layer_texture, 0);
                    continue;
                }
                if (re->flags & RenderElementFlags_ERASER) {
                    if ( re->bitmap
                         || (re->flags & (RenderElementFlags_PRESSURE_TO_OPACITY | RenderElementFlags_DISTANCE_TO_OPACITY))
                         || re->master_alpha < 0.999f ) {
                        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                  texture_target, r->stroke_info_texture, 0);
                        glDisable(GL_DEPTH_TEST);
                        glDisable(GL_BLEND);
                        stroke_pass(re, r->stroke_clear_program, &r->stroke_clear_locations);

                        glEnable(GL_BLEND);
                        glBlendEquationSeparate(GL_MAX, GL_FUNC_ADD);
                        glBlendFunc(GL_ONE, GL_ONE);
                        set_stroke_info(re, re->master_alpha);
                        stroke_pass(re, r->stroke_info_program, &r->stroke_info_locations);

                        glBlendEquation(GL_FUNC_ADD);
                        glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
                        glEnable(GL_DEPTH_TEST);
                        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                  texture_target, layer_texture, 0);
                        glActiveTexture(GL_TEXTURE1);
                        glBindTexture(texture_target, r->stroke_info_texture);
                        glActiveTexture(GL_TEXTURE0);
                        glBindTexture(texture_target, r->eraser_texture);
                        set_eraser_from_info(1);
                        stroke_pass(re, r->stroke_eraser_program, &r->stroke_eraser_locations);
                        set_eraser_from_info(0);
                    } else {
                        glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
                        stroke_pass(re, r->stroke_eraser_program, &r->stroke_eraser_locations);
                    }
                    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                }
                else if ( re->bitmap
                          || (re->flags & (RenderElementFlags_PRESSURE_TO_OPACITY | RenderElementFlags_DISTANCE_TO_OPACITY)) ) {
                    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                              texture_target, r->stroke_info_texture, 0);


                    glDisable(GL_DEPTH_TEST);
                    glDisable(GL_BLEND);
                    stroke_pass(re, r->stroke_clear_program, &r->stroke_clear_locations);

                    glEnable(GL_BLEND);
                    // RGB: min normalized distance. A: max pressure. The shader extrapolates
                    // pressure into the round caps so they don't stamp flat discs (banding).
                    glBlendEquationSeparate(GL_MAX, GL_FUNC_ADD);
                    glBlendFunc(GL_ONE, GL_ONE);
                    set_stroke_info(re, 1.0f);
                    stroke_pass(re, r->stroke_info_program, &r->stroke_info_locations);

                    glBlendEquation(GL_FUNC_ADD);
                    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

                    glEnable(GL_DEPTH_TEST);
                    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                              texture_target, layer_texture, 0);
                    glBindTexture(texture_target, r->stroke_info_texture);

                    stroke_pass(re, r->stroke_fill_program_pressure, &r->stroke_fill_pressure_locations);
                }
                else {
                    // Fast path. Two passes sharing one depth value per stroke: opaque core first,
                    // then the anti-aliased rim (a pixel already drawn by the core is skipped).
                    set_stroke_aa_rim(0);
                    stroke_pass(re, r->stroke_program, &r->stroke_locations);
                    set_stroke_aa_rim(1);
                    stroke_pass(re, r->stroke_program, &r->stroke_locations);
                }
            } else {
                static SDL_atomic_t n = {};
                milton_log("Warning: Render element with count 0 [%d times]\n", SDL_AtomicAdd(&n, 1) + 1);
            }
        }
    }
    mlt_assert(group_depth == 0);
    if ( cacheable && !cache_complete && cache_end == clip_array->count ) { save_cache(); }
    POP_GRAPHICS_GROUP();  // render elements
    glViewport(0, 0, r->width, r->height);
    glScissor(0, 0, r->width, r->height);

    POP_GRAPHICS_GROUP();  // render_canvas
}

static u8*
gpu_read_sampling_pixels(RenderBackend* r, u8* pixels = NULL)
{
    const size_t bytes = (size_t)r->width * r->height * 4;
    if ( !pixels ) { pixels = (u8*)malloc(bytes); }
    if ( !pixels ) {
        milton_log("Cannot allocate completed canvas sampling image.\n");
        return NULL;
    }
    glReadPixels(0, 0, r->width, r->height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    GLenum error = glGetError();
    if ( error != GL_NO_ERROR ) {
        milton_log("Cannot read completed canvas sampling pixels: OpenGL error 0x%x\n", error);
        free(pixels);
        return NULL;
    }
    u32* colors = (u32*)pixels;
    for ( int y = 0; y < r->height / 2; ++y ) {
        for ( int x = 0; x < r->width; ++x ) {
            swap(colors[(size_t)y * r->width + x], colors[(size_t)(r->height - 1 - y) * r->width + x]);
        }
    }
    return pixels;
}

bool
gpu_get_last_rendered_canvas(RenderBackend* r, const u8** pixels, CanvasView* view)
{
    if ( !r->sampling_pixels ) { return false; }
    *pixels = r->sampling_pixels;
    *view = r->sampling_view;
    return true;
}

#include "tile_renderer.cc"
#include "canvas_worker.cc"

void
gpu_queue_liquefy_preview(RenderBackend* r, v2f center, v2f delta, f32 radius)
{
    push(&r->liquefy_preview_dabs, LiquefyPreviewDab{center, delta, radius});
}

void
gpu_clear_liquefy_preview(RenderBackend* r)
{
    r->liquefy_preview_valid = false;
    reset(&r->liquefy_preview_dabs);
}

static void
gpu_update_liquefy_preview(RenderBackend* r)
{
    if ( r->preview_background
         || (r->flags & (RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_HISTORY_CHANGED
                         | RenderBackendFlags_SELECTION_TRANSFORMING))
         || (r->liquefy_preview_valid
             && memcmp(&r->tile_view, &r->liquefy_preview_view, sizeof(CanvasView)) != 0) ) {
        gpu_clear_liquefy_preview(r);
        return;
    }
    if ( !r->liquefy_preview_dabs.count ) { return; }

    if ( !r->liquefy_preview_valid ) {
        GLuint source = 0;
        if ( r->canvas_worker ) {
            const CanvasWorker* worker = r->canvas_worker;
            if ( worker->front
                 && memcmp(&r->tile_view, &worker->front_view, sizeof(CanvasView)) == 0 ) {
                source = worker->front;
            }
        } else if ( r->tiles && r->tiles->display_valid && !r->tiles->display_preview
                    && !r->tiles->display_fading
                    && memcmp(&r->tile_view, &r->tiles->display_view, sizeof(CanvasView)) == 0 ) {
            source = r->tiles->display_history;
        }
        if ( !source ) {
            reset(&r->liquefy_preview_dabs);
            return;
        }
        glActiveTexture(GL_TEXTURE0);
        if ( !r->liquefy_preview_texture ) {
            r->liquefy_preview_texture = gl::new_color_texture(r->width, r->height, r->color_format);
        }
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, source, 0);
        tile_copy_display_texture(r->liquefy_preview_texture, r->width, r->height);
        r->liquefy_preview_view = r->tile_view;
        r->liquefy_preview_valid = true;
    }

    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->helper_texture, 0);
    glViewport(0, 0, r->width, r->height);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, r->liquefy_preview_texture);
    const GLuint program = r->texture_fill_program;
    for ( const LiquefyPreviewDab& dab : r->liquefy_preview_dabs ) {
        const f32 center[] = {dab.center.x, r->height - dab.center.y};
        const f32 delta[] = {dab.delta.x, -dab.delta.y};
        const f32 reach = dab.radius + hypotf(delta[0], delta[1]) + 1;
        const i32 left = (i32)clamp(floorf(center[0] - reach), 0.0f, (f32)r->width);
        const i32 bottom = (i32)clamp(floorf(center[1] - reach), 0.0f, (f32)r->height);
        const i32 right = (i32)clamp(ceilf(center[0] + reach), 0.0f, (f32)r->width);
        const i32 top = (i32)clamp(ceilf(center[1] + reach), 0.0f, (f32)r->height);
        if ( left >= right || bottom >= top ) { continue; }
        glScissor(left, bottom, right - left, top - bottom);
        gl::set_uniform_f(program, "u_liquefy_radius", dab.radius);
        gl::set_uniform_vec2(program, "u_liquefy_center", center[0], center[1]);
        gl::set_uniform_vec2(program, "u_liquefy_delta", delta[0], delta[1]);
        gpu_fill_with_texture(r);
        // Only copy pixels touched by this dab. The next dab samples the updated preview.
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, left, bottom, left, bottom, right - left, top - bottom);
    }
    gl::set_uniform_f(program, "u_liquefy_radius", 0);
    glScissor(0, 0, r->width, r->height);
    reset(&r->liquefy_preview_dabs);
}

bool
gpu_can_update_history_tiles(RenderBackend* r, CanvasState* canvas, const CanvasView& view)
{
    if ( !r->tiles || !r->tiles->display_valid || r->tiles->display_fading
         || r->tiles->display_paused || r->preview_background ) { return false; }
    for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) {
        if ( (layer->flags & LayerFlags_VISIBLE) && layer->groups ) { return false; }
    }
    if ( CanvasWorker* worker = r->canvas_worker ) {
        return worker->front && (r->tiles->display_ready || worker->requested_local_history)
               && memcmp(&view, &worker->front_view, sizeof(view)) == 0;
    }
    return r->tiles->display_ready && !r->tiles->display_preview
           && memcmp(&view, &r->tiles->display_view, sizeof(view)) == 0;
}

void
gpu_render(RenderBackend* r,  i32 view_x, i32 view_y, i32 view_width, i32 view_height)
{
    PUSH_GRAPHICS_GROUP("gpu_render");

    glViewport(0, 0, r->width, r->height);
    glScissor(0, 0, r->width, r->height);
    glEnable(GL_BLEND);

    print_framebuffer_status();

    gpu_update_liquefy_preview(r);
    const bool liquefy_drag = (r->flags & RenderBackendFlags_LIQUEFY_DRAG) != 0;
    const bool show_drag_preview = liquefy_drag && r->liquefy_preview_valid;

    // TODO: Do less work when idling
    bool hold_display = !r->liquefy_preview_valid && (r->flags & RenderBackendFlags_BRUSH_RESIZING)
                        && !(r->flags & (RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_HISTORY_CHANGED))
                        && gpu_hold_tile_display(r, SDL_GetTicks());
    if ( hold_display && r->canvas_worker ) { canvas_worker_cancel(r->canvas_worker); }
    if ( !show_drag_preview && !hold_display && !r->preview_background ) {
        bool tiled = r->canvas_worker ? canvas_worker_render(r)
                                     : gpu_render_tile_cache(r, view_x, view_y, view_width, view_height);
        if ( !tiled ) {
            view_x = view_y = 0;
            view_width = r->width;
            view_height = r->height;
            gpu_clip_strokes_and_update(r->tile_arena, r, &r->tile_view, r->tile_view.scale, r->tile_root,
                                        r->tile_working, view_x, view_y, view_width, view_height,
                                        (r->flags & RenderBackendFlags_NAVIGATION_PREVIEW)
                                            ? ClipFlags_NAVIGATION_PREVIEW : ClipFlags_JUST_CLIP);
            gpu_render_canvas(r, view_x, view_y, view_width, view_height, 1.0f,
                              (r->flags & RenderBackendFlags_NAVIGATION_PREVIEW) != 0);
        }
        bool preview = (r->flags & RenderBackendFlags_NAVIGATION_PREVIEW) != 0
                       || (tiled && !r->tiles->display_ready);
        gpu_present_tile_transition(r, tiled && preview && !r->canvas_worker, preview, SDL_GetTicks());
        if ( !preview && !r->cook_pending ) { r->liquefy_preview_valid = false; }
        if ( !r->canvas_worker && !preview && !r->cook_pending && (!r->tiles || !r->tiles->display_fading) ) {
            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            u8* pixels = gpu_read_sampling_pixels(r);
            if ( !pixels ) { platform_dialog("Cannot cache the completed canvas for color sampling; see the log.", "Rendering error"); }
            else {
                free(r->sampling_pixels);
                r->sampling_pixels = pixels;
                r->sampling_view = r->tile_view;
            }
        }
    }

    GLenum texture_target;
    texture_target = GL_TEXTURE_2D;

    // Use helper_texture as a place to do AA.

    // Blit the canvas to helper_texture

    glDisable(GL_DEPTH_TEST);

    PUSH_GRAPHICS_GROUP("blit to helper texture");
    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target,
                              r->helper_texture, 0);
    glBindTexture(texture_target, r->liquefy_preview_valid ? r->liquefy_preview_texture : r->canvas_texture);

    if ( r->preview_background ) {
        gl::set_uniform_i(r->texture_fill_program, "u_preview_background", 1);
        gl::set_uniform_vec3(r->texture_fill_program, "u_background_from", 1, r->preview_background_from.d);
        gl::set_uniform_vec3(r->texture_fill_program, "u_background_to", 1, r->preview_background_to.d);
    }
    gpu_fill_with_texture(r);
    if ( r->preview_background ) { gl::set_uniform_i(r->texture_fill_program, "u_preview_background", 0); }

    POP_GRAPHICS_GROUP();

    // Post-process the canvas into the backbuffer.

    PUSH_GRAPHICS_GROUP("postproc");
    glBindFramebufferEXT(GL_FRAMEBUFFER, 0);

    // glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, r->helper_texture);

    gl::set_uniform_i(r->postproc_program, "u_canvas", 0);

    gl::use_program(r->postproc_program);

    GLint loc = glGetAttribLocation(r->postproc_program, "a_position");
    if ( loc >= 0 ) {
        DEBUG_gl_validate_buffer(r->vbo_screen_quad);
        glBindBuffer(GL_ARRAY_BUFFER, r->vbo_screen_quad);
        glVertexAttribPointer((GLuint)loc, 2, GL_FLOAT, GL_FALSE, 0, 0);
        glEnableVertexAttribArray((GLuint)loc);
        glVertexAttribPointer(/*attrib location*/ (GLuint)loc,
                              /*size*/ 2, GL_FLOAT, /*normalize*/ GL_FALSE,
                              /*stride*/ 0, /*ptr*/ 0);

        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    }
    POP_GRAPHICS_GROUP();

    // Render outlines after doing AA.

    PUSH_GRAPHICS_GROUP("outlines");
    gpu_draw_brush_outline(r);
    glDisable(GL_BLEND);

    // Exporter rect
    if ( r->imm_flags & ImmediateFlag_RECT ) {
        // Update data if rect is not degenerate.
        // Draw outline.
        gl::use_program(r->exporter_program);
        GLint loc = glGetAttribLocation(r->exporter_program, "a_position");
        if ( loc>=0 && r->vbo_exporter > 0 ) {
            DEBUG_gl_validate_buffer(r->vbo_exporter);
            gl::vertex_attrib_v2f(r->exporter_program, "a_position", r->vbo_exporter);

            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, r->exporter_indices);

            glDrawElements(GL_TRIANGLES, r->exporter_indices_count, GL_UNSIGNED_SHORT, 0);
        }
    }
    POP_GRAPHICS_GROUP();  // outlines

    gl::use_program(0);
    POP_GRAPHICS_GROUP(); // gpu_render
}

bool
gpu_render_to_buffer(Milton* milton, u8* buffer, i32 scale, i32 x, i32 y, i32 w, i32 h, f32 background_alpha)
{
    CanvasView saved_view = *milton->view;
    RenderBackend* r = milton->renderer;
    CanvasView* view = milton->view;

    i32 saved_width = r->width;
    i32 saved_height = r->height;
    GLuint saved_fbo = r->fbo;

    i64 wide_w = (i64)w * scale;
    i64 wide_h = (i64)h * scale;
    if ( !buffer || scale <= 0 || w <= 0 || h <= 0
         || wide_w > INT32_MAX || wide_h > INT32_MAX ) {
        milton_log("Export failed: invalid image dimensions.\n");
        return false;
    }
    i32 buf_w = (i32)wide_w;
    i32 buf_h = (i32)wide_h;

    v2i center = view->screen_size / 2;
    v2l pan_delta = {(i64)x + w / 2 - center.x, (i64)y + h / 2 - center.y};
    v2l anchored, pan;
    f32 cos_angle = cosf(view->angle);
    f32 sin_angle = sinf(view->angle);
    f32 pdx = view->flipped ? -(f32)pan_delta.x : (f32)pan_delta.x;
    f32 pdy = (f32)pan_delta.y;
    double dx = trunc((double)(pdx * cos_angle - pdy * sin_angle)) * (double)view->scale;
    double dy = trunc((double)(pdy * cos_angle + pdx * sin_angle)) * (double)view->scale;
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    if ( !try_raster_to_canvas_with_scale(view, VEC2L(center), view->scale, &anchored)
         || !(fabs(dx) <= limit && fabs(dy) <= limit)
         || !canvas_add_integral_offset(anchored.x, dx, &pan.x)
         || !canvas_add_integral_offset(anchored.y, dy, &pan.y) ) {
        milton_log("Export failed: canvas coordinate limit exceeded.\n");
        return false;
    }
    view->pan_center = pan;

    milton->view->screen_size = v2i{buf_w, buf_h};
    r->width = buf_w;
    r->height = buf_h;

    milton->view->zoom_center = milton->view->screen_size / 2;
    if ( scale > 1 ) {
        milton->view->scale = (i32)ceill(((f32)milton->view->scale / (f32)scale));
    }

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

void
