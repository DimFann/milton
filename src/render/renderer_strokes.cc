// Portions from upstream src/renderer.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

gpu_update_canvas(RenderBackend* r, CanvasState* canvas, CanvasView* view)
{
    if (r->portable_canvas) return;
    r->replay_valid = false;
    i64 chunk = gpu_render_chunk_size(view->scale);
    v2l center = {(view->pan_center.x / chunk) * chunk, (view->pan_center.y / chunk) * chunk};
    if ( center != r->render_center ) {
        r->render_center = center;
        gpu_free_strokes(r, canvas, false);
    }
    gpu_update_view(r, view);
}

static i64
gpu_stroke_padding_scale(i32 scale)
{
    mlt_assert(scale > 0);
    i64 result = 1;
    while ( result < scale ) { result *= 2; }
    return result;
}

struct ClippedSegment
{
    v2f a, b;
    f32 pressure_a, pressure_b;
    f32 angle_a, angle_b;
    double start_fraction;
};

static bool
gpu_clip_segment(RenderBackend* r, Stroke* stroke, i64 index, ClippedSegment* clipped)
{
    if ( !r->precision_view_extent || index < 0 || index >= stroke->num_points - 1
         || !(stroke->pressures[index] >= 0.0f && stroke->pressures[index] <= 1.0f)
         || !(stroke->pressures[index + 1] >= 0.0f && stroke->pressures[index + 1] <= 1.0f)
         || stroke->brush.radius < 0 || stroke->brush.radius > (i64)r->scale * 1024 ) {
        return false;
    }
    f32 angle_a = stroke->angles ? stroke->angles[index] : 0.0f;
    f32 angle_b = stroke->angles ? stroke->angles[index + 1] : 0.0f;
    bool varying_rectangle_angle = false;
    f32 angle_delta = 0.0f;
    int angle_pieces = 1;
    if ( stroke->brush.shape == BrushShape_RECTANGLE || stroke->brush.shape == BrushShape_ELLIPSE ) {
        if ( !(stroke->brush.shape_aspect >= 0.05f && stroke->brush.shape_aspect <= 1.0f) ) {
            return false;
        }
        if ( stroke->angles ) {
            if ( !(angle_a >= -1000000.0f && angle_a <= 1000000.0f)
                 || !(angle_b >= -1000000.0f && angle_b <= 1000000.0f) ) { return false; }
            if ( angle_a != angle_b ) {
                if ( !(angle_a >= -4.0f && angle_a <= 4.0f
                       && angle_b >= -4.0f && angle_b <= 4.0f) ) { return false; }
                varying_rectangle_angle = true;
            }
        } else {
            double x = stroke->brush.shape_axis_x, y = stroke->brush.shape_axis_y;
            double length_squared = x * x + y * y;
            if ( !(length_squared >= 0.99999 && length_squared <= 1.00001) ) { return false; }
        }
    } else if ( stroke->brush.shape != BrushShape_ROUND ) {
        return false;
    }
    double ax = canvas_coordinate_difference(stroke->points[index].x, r->render_center.x);
    double ay = canvas_coordinate_difference(stroke->points[index].y, r->render_center.y);
    double bx = canvas_coordinate_difference(stroke->points[index + 1].x, r->render_center.x);
    double by = canvas_coordinate_difference(stroke->points[index + 1].y, r->render_center.y);
    double largest = max(max(fabs(ax), fabs(ay)), max(fabs(bx), fabs(by)));
    double limit = (double)r->precision_view_extent + 2.0 * stroke->brush.radius;
    // Outside this range, double-precision interpolation itself can lose pixel accuracy.
    if ( largest <= limit * 8.0 || largest > (double)r->scale * GPU_PRECISION_ENDPOINT_PIXELS ) {
        return false;
    }
    double dx = canvas_coordinate_difference(stroke->points[index + 1].x, stroke->points[index].x);
    double dy = canvas_coordinate_difference(stroke->points[index + 1].y, stroke->points[index].y);
    double t0 = 0.0, t1 = 1.0;
    auto clip_axis = [&](double start, double delta) {
        if ( delta == 0.0 ) { return start >= -limit && start <= limit; }
        double a = (-limit - start) / delta;
        double b = (limit - start) / delta;
        if ( a > b ) { double tmp = a; a = b; b = tmp; }
        t0 = max(t0, a);
        t1 = min(t1, b);
        return t0 <= t1;
    };
    if ( !clip_axis(ax, dx) || !clip_axis(ay, dy) || t0 >= t1 || (t0 == 0.0 && t1 == 1.0) ) {
        return false;
    }
    if ( varying_rectangle_angle ) {
        const f32 pi = 3.141592654f, half_pi = 1.570796327f;
        f32 wrapped = angle_b - angle_a + half_pi;
        angle_delta = wrapped - pi * floorf(wrapped / pi) - half_pi;
        f32 magnitude = fabsf(angle_delta);
        f32 subdivisions = magnitude / 0.196349541f;
        // Avoid CPU/GPU rounding disagreements at the shader's branch boundaries.
        if ( magnitude < 0.00002f
             || fabsf(magnitude - half_pi) < 0.0001f
             || fabsf(subdivisions - roundf(subdivisions)) < 0.0001f ) { return false; }
        angle_pieces = min(max((int)ceilf(subdivisions), 1), 8);
        // The shader chooses the closest original orientation band and also stamps real caps.
        // Only substitute a band when both real caps and all other bands are outside the clip.
        double start = t0 * angle_pieces, end = t1 * angle_pieces;
        int piece = (int)floor(start);
        if ( t0 == 0.0 || t1 == 1.0 || piece != (int)floor(end)
             || start - piece < 0.000001 || piece + 1 - end < 0.000001 ) { return false; }
        f32 piece_start = (f32)piece / angle_pieces;
        f32 piece_end = (f32)(piece + 1) / angle_pieces;
        angle_a = angle_b = angle_a + angle_delta * (piece_start + piece_end) * 0.5f;
    }
    if ( stroke->brush.bitmap && stroke->angles ) {
        const f32 delta = bitmap_angle_delta(angle_a, angle_b);
        angle_b = angle_a + delta * (f32)t1;
        angle_a += delta * (f32)t0;
    }
    // The info pass weights segments by min(length, radius); preserve its saturated weight.
    double clipped_length = sqrt(dx * dx + dy * dy) * (t1 - t0);
    if ( clipped_length < 2.0 * stroke->brush.radius ) { return false; }
    clipped->a = {(f32)(ax + dx * t0), (f32)(ay + dy * t0)};
    clipped->b = {(f32)(ax + dx * t1), (f32)(ay + dy * t1)};
    double pressure_a = stroke->pressures[index];
    double pressure_delta = (double)stroke->pressures[index + 1] - pressure_a;
    clipped->pressure_a = (f32)(pressure_a + pressure_delta * t0);
    clipped->pressure_b = (f32)(pressure_a + pressure_delta * t1);
    clipped->angle_a = angle_a;
    clipped->angle_b = angle_b;
    clipped->start_fraction = t0;
    return true;
}

static bool
gpu_stroke_needs_cook(RenderElement* element, RenderBackend* r, Stroke* stroke)
{
    if ( stroke->bristles ) {
        if ( !element || element->bristle_count != stroke->bristles->count ) { return true; }
        if ( element->bristle_count && element->bristle_elements[0].tip.w ) {
            const RenderElement& first = element->bristle_elements[0];
            return !first.vbo_stroke || first.padding_scale < r->scale
                   || first.precision_uncut_max_distance > gpu_master_limit(r)
                   || stroke->brush.radius > (i64)r->scale * 1024;
        }
        std::vector<v2l> points;
        std::vector<f32> angles;
        for ( i32 i = 0; i < element->bristle_count; ++i ) {
            RenderElement& child = element->bristle_elements[i];
            const Speckle& tip = stroke->bristles->tips[i];
            const i64 radius = max((i64)1, (i64)round(stroke->brush.radius * (tip.radius / 1000.0)));
            // CPU-expanded tips bake the rim into the vertices. Rebuild
            // after a large zoom-in to bound overdraw on this fallback too.
            if ( !child.vbo_stroke || child.padding_scale < r->scale || child.padding_scale > 4LL * r->scale
                 || (child.precision_clip_extent
                     && (!r->precision_view_extent || child.precision_clip_extent < r->precision_view_extent
                         || (i64)r->scale * 2 < child.precision_tested_scale
                         || radius > (i64)r->scale * 1024)) ) { return true; }
            if ( r->precision_view_extent
                 && (child.precision_tested_extent != r->precision_view_extent
                     || child.precision_tested_scale != r->scale)
                 && child.precision_uncut_max_distance
                     > 8.0 * ((double)r->precision_view_extent + 2.0 * radius) ) {
                if ( child.precision_clip_extent ) { return true; }
                if ( points.empty() ) {
                    points.resize(stroke->num_points);
                    angles.resize(stroke->num_points);
                }
                Stroke strand = {};
                if ( !bristle_strand(*stroke, tip, points.data(), angles.data(), &strand)
                     || gpu_stroke_needs_cook(&child, r, &strand) ) { return true; }
            }
        }
        return false;
    }
    if ( !element || !element->vbo_stroke || element->padding_scale < r->scale
         || (stroke->brush.bitmap && element->bitmap_spacing
             != (f32)bitmap_dab_spacing(stroke->brush.radius, stroke->brush.bitmap_spacing, stroke->brush.bitmap_draw_scale))
         || (element->precision_clip_extent
             && (!r->precision_view_extent || element->precision_clip_extent < r->precision_view_extent
                 || (i64)r->scale * 2 < element->precision_tested_scale
                 || stroke->brush.radius > (i64)r->scale * 1024)) ) {
        return true;
    }
    if ( r->precision_view_extent
         && (element->precision_tested_extent != r->precision_view_extent
             || element->precision_tested_scale != r->scale)
         && element->precision_uncut_max_distance
             > 8.0 * ((double)r->precision_view_extent + 2.0 * stroke->brush.radius) ) {
        // A previously uncut segment may now need clipping, even if another was already clipped.
        // The maximum is a cheap conservative filter; a mixed stroke may recook unnecessarily.
        if ( element->precision_clip_extent ) { return true; }
        for ( i64 i = 0; i + 1 < stroke->num_points; ++i ) {
            ClippedSegment clipped;
            if ( gpu_clip_segment(r, stroke, i, &clipped) ) { return true; }
        }
        element->precision_tested_extent = r->precision_view_extent;
        element->precision_tested_scale = r->scale;
    }
    return false;
}

// Clips a mask polygon to the window [lo, hi] (relative to render_center). Returns the vertex count; *out is malloc'd.
static i64
gpu_clip_mask_polygon(RenderBackend* r, const StrokeMask* mask, double lo_x, double hi_x, double lo_y, double hi_y,
                      double** out_points)
{
    i64 n = mask->count;
    double* in = (double*)malloc((size_t)n * 2 * sizeof(double));
    if ( !in ) { milton_die_gracefully(loc(TXT_fatal_mask_geometry)); }
    for ( i64 i = 0; i < n; ++i ) {
        in[2*i] = canvas_coordinate_difference(mask->points[i].x, r->render_center.x);
        in[2*i + 1] = canvas_coordinate_difference(mask->points[i].y, r->render_center.y);
    }
    // Sutherland-Hodgman against a convex window preserves the even-odd fill inside the window.
    for ( int edge = 0; edge < 4 && n > 0; ++edge ) {
        int axis = edge / 2;
        double bound = edge == 0 ? lo_x : edge == 1 ? hi_x : edge == 2 ? lo_y : hi_y;
        double sign = (edge % 2 == 0) ? 1.0 : -1.0;
        double* out = (double*)malloc((size_t)n * 4 * sizeof(double));  // At most two outputs per input.
        if ( !out ) { milton_die_gracefully(loc(TXT_fatal_mask_geometry)); }
        i64 m = 0;
        for ( i64 i = 0; i < n; ++i ) {
            double* a = &in[2*i];
            double* b = &in[2*((i + 1) % n)];
            double da = (a[axis] - bound) * sign;
            double db = (b[axis] - bound) * sign;
            if ( da >= 0 ) { out[2*m] = a[0]; out[2*m + 1] = a[1]; ++m; }
            if ( (da >= 0) != (db >= 0) ) {
                double t = da / (da - db);
                out[2*m] = a[0] + (b[0] - a[0]) * t;
                out[2*m + 1] = a[1] + (b[1] - a[1]) * t;
                ++m;
            }
        }
        free(in);
        in = out;
        n = m;
    }
    *out_points = in;
    return n;
}

static void
gpu_cook_stroke_mask(RenderBackend* r, Stroke* stroke, RenderMask* re, GLenum hint)
{
    StrokeMask* mask = stroke->mask;
    re->enabled = mask != NULL;
    re->hidden = false;
    re->levels = 0;
    re->ref = 0;
    if ( !mask ) {
        if ( re->vbo ) { glDeleteBuffers(1, &re->vbo); re->vbo = 0; }
        return;
    }
    // Clip to the stroke footprint (and the precise view window) so the f32 fans stay accurate.
    double pad = 2.0 * (double)stroke->brush.radius + (double)max(r->scale, 1);
    double lo_x = canvas_coordinate_difference(stroke->bounding_rect.left, r->render_center.x) - pad;
    double hi_x = canvas_coordinate_difference(stroke->bounding_rect.right, r->render_center.x) + pad;
    double lo_y = canvas_coordinate_difference(stroke->bounding_rect.top, r->render_center.y) - pad;
    double hi_y = canvas_coordinate_difference(stroke->bounding_rect.bottom, r->render_center.y) + pad;
    if ( r->precision_view_extent ) {
        double limit = (double)r->precision_view_extent + pad;
        lo_x = max(lo_x, -limit); hi_x = min(hi_x, limit);
        lo_y = max(lo_y, -limit); hi_y = min(hi_y, limit);
    }
    DArray<v3f> fan = {};
    for ( StrokeMask* level = mask; level && !re->hidden; level = level->parent ) {
        double* points = NULL;
        i64 n = gpu_clip_mask_polygon(r, level, lo_x, hi_x, lo_y, hi_y, &points);
        if ( n < 3 ) {
            // The window misses the polygon: an inverted level passes everything, a normal one nothing.
            if ( !level->inverted ) { re->hidden = true; }
        } else if ( re->levels < STROKE_MASK_MAX_DEPTH ) {
            i32 k = re->levels++;
            re->first[k] = (i32)fan.count;
            re->count[k] = (i32)n;
            if ( !level->inverted ) { re->ref |= 1 << k; }
            for ( i64 i = 0; i < n; ++i ) { push(&fan, v3f{ (f32)points[2*i], (f32)points[2*i + 1], 0.0f }); }
        }
        free(points);
    }
    if ( !re->hidden && fan.count ) {
        if ( !re->vbo ) { glGenBuffers(1, &re->vbo); }
        glBindBuffer(GL_ARRAY_BUFFER, re->vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(fan.count * sizeof(v3f)), fan.data, hint);
    }
    release(&fan);
}

// Tip paths have identical topology. Keep their independent draws and depth values,
// but stream consecutive attributes together and share the local u16 indices.
struct BristleBatch
{
    RenderElement* first;
    v4f* attributes;
    i32 index, count;
};

static void
gpu_cook_geometry(Arena* arena, RenderBackend* r, Stroke* stroke, CookStrokeOpt cook_option,
                  BristleBatch* batch, bool compact = false)
{

    RenderElement** p_render_element = reinterpret_cast<RenderElement**>(&stroke->render_handle);
    RenderElement* render_element = *p_render_element;
    if (render_element == NULL) {
        render_element = arena_alloc_elem(arena, RenderElement);
        *render_element = {};
        *p_render_element = render_element;
    }

    if ( stroke->bristles ) {
        if ( cook_option == CookStroke_NEW && !gpu_stroke_needs_cook(render_element, r, stroke) ) { return; }
        if ( render_element->bristle_count != stroke->bristles->count ) {
            gpu_free_strokes(stroke, 1, r, false);
            render_element->bristle_count = stroke->bristles->count;
            render_element->bristle_elements = arena_alloc_array(arena, render_element->bristle_count, RenderElement);
            memset(render_element->bristle_elements, 0, render_element->bristle_count * sizeof(RenderElement));
        }
        if ( !render_element->bristle_count ) { return; }
        double extent = 0;
        const bool use_master = gpu_can_expand_bristles(r, stroke, &extent);
        RenderElement* first = render_element->bristle_elements;
        if ( first->vbo_stroke && use_master != (first->tip.w != 0) ) {
            gpu_free_strokes(stroke, 1, r, false);
        }
        if ( use_master ) {
            Stroke master = *stroke;
            master.bristles = nullptr;
            master.mask = nullptr;
            master.render_handle = reinterpret_cast<RenderHandle>(first);
            gpu_cook_geometry(arena, r, &master, CookStroke_UPDATE_WORKING_STROKE, nullptr, true);
            if ( gpu_render_cancelled(r) ) {
                gpu_free_strokes(stroke, 1, r, false);
                return;
            }
            first->precision_uncut_max_distance = extent;
            gpu_set_bristle_tips(r, stroke, render_element);
            gpu_cook_stroke_mask(r, stroke, &render_element->mask, GL_DYNAMIC_DRAW);
            render_element->revision = ++r->stroke_revision;
            return;
        }
        std::vector<v2l> points(stroke->num_points);
        std::vector<f32> angles(stroke->num_points);
        // Bound temporary storage even for very long paths. Fixed groups keep buffer
        // ownership stable as the working stroke grows.
        constexpr i32 batch_size = STROKE_DEBUG_VIZ ? 1 : 16;
        size_t vertices = 4 * (size_t)max(1, stroke->num_points - 1);
        std::vector<v4f> attributes(3 * vertices * min(batch_size, render_element->bristle_count));
        for ( i32 i = 0; i < render_element->bristle_count; ++i ) {
            if ( gpu_render_cancelled(r) ) {
                gpu_free_strokes(stroke, 1, r, false);
                return;
            }
            Stroke strand = {};
            if ( !bristle_strand(*stroke, stroke->bristles->tips[i], points.data(), angles.data(), &strand) ) {
                milton_die_gracefully(loc(TXT_fatal_bristle_bounds));
            }
            strand.mask = nullptr;
            strand.render_handle = reinterpret_cast<RenderHandle>(&render_element->bristle_elements[i]);
            i32 start = i - i % batch_size;
            BristleBatch group = {render_element->bristle_elements + start, attributes.data(),
                                  i - start, min(batch_size, render_element->bristle_count - start)};
            gpu_cook_geometry(arena, r, &strand, CookStroke_UPDATE_WORKING_STROKE, &group);
        }
        if ( gpu_render_cancelled(r) ) {
            gpu_free_strokes(stroke, 1, r, false);
            return;
        }
        // The selection clips the whole stroke. All tips use the same stencil fans.
        gpu_cook_stroke_mask(r, stroke, &render_element->mask, GL_DYNAMIC_DRAW);
        render_element->revision = ++r->stroke_revision;
        return;
    }
    r->stroke_z = (r->stroke_z + 1) % (MAX_DEPTH_VALUE-1);
    const i32 stroke_z = r->stroke_z + 1;

    if ( cook_option == CookStroke_NEW && !gpu_stroke_needs_cook(render_element, r, stroke) ) {
        // We already have our data cooked
        mlt_assert(render_element->vbo_pointa != 0);
        mlt_assert(render_element->vbo_pointb != 0);
    } else {
        auto npoints = stroke->num_points;
        if ( npoints == 1 ) {
            // Create a 2-point stroke and recurse
            Stroke duplicate = *stroke;
            duplicate.num_points = 2;
            v2l points[] = {stroke->points[0], stroke->points[0]};
            f32 pressures[] = {stroke->pressures[0], stroke->pressures[0]};
            f32 angles[2] = {};
            duplicate.points = points;
            duplicate.pressures = pressures;
            if ( stroke->angles ) {
                angles[0] = angles[1] = stroke->angles[0];
                duplicate.angles = angles;
            }

            gpu_cook_geometry(arena, r, &duplicate, cook_option, batch, compact);
            stroke->render_handle = duplicate.render_handle;
        }
        else if ( npoints > 1 ) {
            // 3 (triangle) *
            // 2 (two per segment) *
            // N-1 (segments per stroke)
            // Reduced to 4 by using indices
            const size_t count_attribs = 4*((size_t)npoints-1);

            // 6 (3 * 2 from count_attribs)
            // N-1 (num segments)
            const size_t count_indices = 6*((size_t)npoints-1);

            size_t count_debug = 0;
            v4f* bounds;
            v4f* apoints;
            v4f* bpoints;
            v3f* debug = NULL;
            u16* indices;
            size_t attribute_count = count_attribs * (batch ? batch->count : 1);
            size_t offset = batch ? count_attribs * batch->index : 0;
            Arena scratch_arena = arena_push(arena, (batch ? 0 : 3 * count_attribs * sizeof(v4f))
                                             + count_debug * sizeof(v3f) + count_indices * sizeof(u16));
            v4f* attributes = batch ? batch->attributes : arena_alloc_array(&scratch_arena, 3 * count_attribs, v4f);
            bounds = attributes + offset;
            apoints = bounds + attribute_count;
            bpoints = apoints + attribute_count;
            indices = arena_alloc_array(&scratch_arena, count_indices, u16);
#if STROKE_DEBUG_VIZ
            debug = arena_alloc_array(&scratch_arena, count_debug, v3f);
#endif

            mlt_assert(r->scale > 0);

            size_t bounds_i = 0;
            size_t apoints_i = 0;
            size_t bpoints_i = 0;
            size_t indices_i = 0;
            size_t debug_i = 0;
            i64 padding_scale = gpu_stroke_padding_scale(r->scale);
            i64 precision_clip_extent = 0;
            double precision_uncut_max_distance = 0.0;
            const double bitmap_spacing = stroke->brush.bitmap
                ? bitmap_dab_spacing(stroke->brush.radius, stroke->brush.bitmap_spacing, stroke->brush.bitmap_draw_scale) : 0.0;
            double bitmap_phase = stroke->brush.bitmap_phase;
            for ( i64 i=0; i < npoints-1; ++i ) {
                v2l source_i = stroke->points[i];
                v2l source_j = stroke->points[i+1];
                v2f point_i = {(f32)canvas_coordinate_difference(source_i.x, r->render_center.x),
                               (f32)canvas_coordinate_difference(source_i.y, r->render_center.y)};
                v2f point_j = {(f32)canvas_coordinate_difference(source_j.x, r->render_center.x),
                               (f32)canvas_coordinate_difference(source_j.y, r->render_center.y)};
                f32 pressure_a = stroke->pressures[i], pressure_b = stroke->pressures[i + 1];
                f32 angle_a = stroke->angles ? stroke->angles[i] : 0.0f;
                f32 angle_b = stroke->angles ? stroke->angles[i+1] : 0.0f;
                ClippedSegment clipped;
                const bool was_clipped = !compact && gpu_clip_segment(r, stroke, i, &clipped);
                if ( was_clipped ) {
                    point_i = clipped.a;
                    point_j = clipped.b;
                    pressure_a = clipped.pressure_a;
                    pressure_b = clipped.pressure_b;
                    angle_a = clipped.angle_a;
                    angle_b = clipped.angle_b;
                    precision_clip_extent = r->precision_view_extent;
                }
                else if ( stroke->brush.shape == BrushShape_ROUND || stroke->brush.shape == BrushShape_RECTANGLE
                          || stroke->brush.shape == BrushShape_ELLIPSE ) {
                    double ax = fabs(canvas_coordinate_difference(source_i.x, r->render_center.x));
                    double ay = fabs(canvas_coordinate_difference(source_i.y, r->render_center.y));
                    double bx = fabs(canvas_coordinate_difference(source_j.x, r->render_center.x));
                    double by = fabs(canvas_coordinate_difference(source_j.y, r->render_center.y));
                    precision_uncut_max_distance = max(precision_uncut_max_distance, max(max(ax, ay), max(bx, by)));
                }

                Brush brush = stroke->brush;
                f32 dab_phase = 0.0f;
                if ( brush.bitmap ) {
                    const double dx = canvas_coordinate_difference(source_j.x, source_i.x);
                    const double dy = canvas_coordinate_difference(source_j.y, source_i.y);
                    const double length = sqrt(dx * dx + dy * dy);
                    const double offset = was_clipped ? length * clipped.start_fraction : 0.0;
                    dab_phase = (f32)bitmap_dab_phase(bitmap_phase, offset, bitmap_spacing);
                    if ( !was_clipped && stroke->angles ) { angle_b = angle_a + bitmap_angle_delta(angle_a, angle_b); }
                    bitmap_phase = bitmap_dab_phase(bitmap_phase, length, bitmap_spacing);
                }
                // A half turn describes the same symmetric tip. Keep identical
                // endpoints bitwise equal before interpolation on different GPUs.
                if (!brush.bitmap && (brush.shape == BrushShape_RECTANGLE || brush.shape == BrushShape_ELLIPSE)
                    && angle_a != angle_b && fabsf(remainderf(angle_b-angle_a,3.14159265f)) < 0.000001f) {
                    angle_a = angle_b = remainderf(angle_a,3.14159265f);
                }
                // Pad by one pixel so the anti-aliased rim is inside the geometry.
                float pad = (float)padding_scale;
                // A rectangle's corners reach past its long half-extent.
                float reach = 1.0f;
                if ( brush.shape == BrushShape_RECTANGLE ) {
                    reach = sqrtf(1.0f + brush.shape_aspect*brush.shape_aspect);
                }
                float size_p_i = mlt::pressure_factor(pressure_a, brush.pressure_size_min, brush.pressure_size);
                float size_p_j = mlt::pressure_factor(pressure_b, brush.pressure_size_min, brush.pressure_size);
                float radius_i = size_p_i*brush.radius*reach + pad;
                float radius_j = size_p_j*brush.radius*reach + pad;

                u16 idx = (u16)bounds_i;
                if ( compact ) {
                    gpu_pack_master_segment(r, source_i, source_j, &point_i, &point_j, bounds + bounds_i);
                    bounds_i += 4;
                } else if ( source_i == source_j ) {
                    f32 min_x = min(point_i.x - radius_i, point_j.x - radius_j);
                    f32 min_y = min(point_i.y - radius_i, point_j.y - radius_j);
                    f32 max_x = max(point_i.x + radius_i, point_j.x + radius_j);
                    f32 max_y = max(point_i.y + radius_i, point_j.y + radius_j);

                    // Bounding geometry and attributes

                    mlt_assert (bounds_i < ((1<<16)-4));

                    bounds[bounds_i++] = { (float)min_x, (float)min_y, (float)stroke_z, dab_phase };
                    bounds[bounds_i++] = { (float)min_x, (float)max_y, (float)stroke_z, dab_phase };
                    bounds[bounds_i++] = { (float)max_x, (float)max_y, (float)stroke_z, dab_phase };
                    bounds[bounds_i++] = { (float)max_x, (float)min_y, (float)stroke_z, dab_phase };
                } else {
                    // Points are different. Do a coordinate change for a tighter box.
                    double dx = canvas_coordinate_difference(source_j.x, source_i.x);
                    double dy = canvas_coordinate_difference(source_j.y, source_i.y);
                    double length = sqrt(dx * dx + dy * dy);
                    v2f d = {(f32)(dx / length), (f32)(dy / length)};
                    auto basis_change = [&d](v2f v) {
                        v2f res = {
                            v.x * d.x + v.y * d.y,
                            v.x * d.y - v.y * d.x,
                        };

                        return res;
                    };
                    v2f a = basis_change(point_i);
                    v2f b = basis_change(point_j);

                    f32 rad = max(radius_i, radius_j);

                    f32 min_x = min(a.x, b.x) - rad;
                    f32 min_y = min(a.y, b.y) - rad;
                    f32 max_x = max(a.x, b.x) + rad;
                    f32 max_y = max(a.y, b.y) + rad;

                    v2f A = basis_change(v2f{ min_x, min_y });
                    v2f B = basis_change(v2f{ min_x, max_y });
                    v2f C = basis_change(v2f{ max_x, max_y });
                    v2f D = basis_change(v2f{ max_x, min_y });

                    mlt_assert (bounds_i < ((1<<16)-4));

                    bounds[bounds_i++] = { A.x, A.y, (float)stroke_z, dab_phase };
                    bounds[bounds_i++] = { B.x, B.y, (float)stroke_z, dab_phase };
                    bounds[bounds_i++] = { C.x, C.y, (float)stroke_z, dab_phase };
                    bounds[bounds_i++] = { D.x, D.y, (float)stroke_z, dab_phase };
                }

                indices[indices_i++] = (u16)(idx + 0);
                indices[indices_i++] = (u16)(idx + 1);
                indices[indices_i++] = (u16)(idx + 2);

                indices[indices_i++] = (u16)(idx + 2);
                indices[indices_i++] = (u16)(idx + 0);
                indices[indices_i++] = (u16)(idx + 3);

                // Add attributes for each new vertex.
                for ( int repeat = 0; repeat < 4; ++repeat ) {
                    apoints[apoints_i++] = { (float)point_i.x, (float)point_i.y, pressure_a, angle_a };
                    bpoints[bpoints_i++] = { (float)point_j.x, (float)point_j.y, pressure_b, angle_b };
                    #if STROKE_DEBUG_VIZ
                        v3f debug_color;

                        if ( stroke->debug_flags[i] & Stroke::INTERPOLATED ) {
                            debug_color = { 1.0f, 0.0f, 0.0f };
                        }
                        else {
                            debug_color = { 0.0f, 1.0f, 0.0f };
                        }
                        debug[debug_i++] = debug_color;
                    #endif
                }
            }

            mlt_assert(bounds_i == count_attribs);
            mlt_assert(apoints_i == bpoints_i);
            mlt_assert(apoints_i == bounds_i);

            // TODO: check for GL_OUT_OF_MEMORY

            RenderElement* re = render_element;
            RenderElement* owner = batch ? batch->first : re;
            GLenum hint = cook_option == CookStroke_UPDATE_WORKING_STROKE ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW;
            if ( !owner->vbo_stroke ) {
                glGenBuffers(1, &owner->vbo_stroke);
                glGenBuffers(1, &owner->vbo_pointa);
                glGenBuffers(1, &owner->vbo_pointb);
                glGenBuffers(1, &owner->indices);
                DEBUG_gl_mark_buffer(owner->vbo_stroke);
                DEBUG_gl_mark_buffer(owner->vbo_pointa);
                DEBUG_gl_mark_buffer(owner->vbo_pointb);
                DEBUG_gl_mark_buffer(owner->indices);
#if STROKE_DEBUG_VIZ
                glGenBuffers(1, &owner->vbo_debug);
#endif
            }
            re->attribute_offset = offset * sizeof(v4f);
            re->borrows_buffers = owner != re;
            re->vbo_stroke = owner->vbo_stroke;
            re->vbo_pointa = owner->vbo_pointa;
            re->vbo_pointb = owner->vbo_pointb;
            re->indices = owner->indices;
            if ( !batch || batch->index + 1 == batch->count ) {
                auto upload = [hint](GLuint vbo, size_t size, const void* data) {
                    glBindBuffer(GL_ARRAY_BUFFER, vbo);
                    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)size, data, hint);
                };
                size_t bytes = attribute_count * sizeof(v4f);
                upload(re->vbo_stroke, bytes, attributes);
                upload(re->vbo_pointa, bytes, attributes + attribute_count);
                upload(re->vbo_pointb, bytes, attributes + 2 * attribute_count);
                upload(re->indices, indices_i * sizeof(u16), indices);
#if STROKE_DEBUG_VIZ
                upload(re->vbo_debug, debug_i * sizeof(v3f), debug);
#endif
            }
            re->count = (i64)(indices_i);
            gpu_cook_stroke_mask(r, stroke, &re->mask, hint);
            re->padding_scale = padding_scale;
            re->precision_clip_extent = precision_clip_extent;
            re->precision_tested_extent = r->precision_view_extent;
            re->precision_tested_scale = r->scale;
            re->precision_uncut_max_distance = precision_uncut_max_distance;
            re->color = { stroke->brush.color.r, stroke->brush.color.g, stroke->brush.color.b, stroke->brush.color.a };
            re->radius = stroke->brush.radius;
            re->bitmap = stroke->brush.bitmap;
            re->bitmap_spacing = (f32)bitmap_spacing;
            re->min_opacity = stroke->brush.pressure_opacity_min;
            re->hardness = stroke->brush.hardness;
            re->shape = stroke->brush.shape;
            re->dynamic_angle = stroke->angles != NULL;
            re->pressure_size = stroke->brush.pressure_size;
            re->pressure_size_min = clamp(stroke->brush.pressure_size_min, 0.0f, 1.0f);
            re->shape_aspect = stroke->brush.shape_aspect;
            re->corner_radius = stroke->brush.corner_radius;
            re->shape_axis_x = stroke->brush.shape_axis_x;
            re->shape_axis_y = stroke->brush.shape_axis_y;
            re->master_alpha = clamp(stroke->brush.alpha, 0.0f, 1.0f);
            re->revision = ++r->stroke_revision;
            if ( !re->content_revision ) { re->content_revision = 1; }

            re->flags = 0;
            if (stroke->flags & StrokeFlag_ERASER) {
                re->flags |= RenderElementFlags_ERASER;
            }
            if (stroke->flags & StrokeFlag_PRESSURE_TO_OPACITY) {
                re->flags |= RenderElementFlags_PRESSURE_TO_OPACITY;
            }
            if (stroke->flags & StrokeFlag_DISTANCE_TO_OPACITY) {
                re->flags |= RenderElementFlags_DISTANCE_TO_OPACITY;
            }
            if (stroke->flags & StrokeFlag_BLUR) {
                re->flags |= RenderElementFlags_BLUR;
                if ( stroke->flags & StrokeFlag_SPECTRAL_BLUR ) {
                    re->flags |= RenderElementFlags_SPECTRAL_BLUR;
                }
            }
            if (stroke->flags & StrokeFlag_OPACITY_SMOOTH) {
                re->flags |= RenderElementFlags_OPACITY_SMOOTH;
            }
            if ( (stroke->flags & StrokeFlag_PRESERVE_OPACITY)
                 && !(stroke->flags & (StrokeFlag_ERASER | StrokeFlag_BLUR
                                       | StrokeFlag_OPACITY_SMOOTH)) ) {
                re->flags |= RenderElementFlags_PRESERVE_OPACITY;
            }

            mlt_assert(re->count > 1);

            arena_pop(&scratch_arena);
        }
    }
}

void
gpu_cook_stroke(Arena* arena, RenderBackend* r, Stroke* stroke, CookStrokeOpt cook_option)
{
    gpu_cook_geometry(arena, r, stroke, cook_option, nullptr);
}

void
gpu_free_strokes(Stroke* strokes, i64 count, RenderBackend* r, bool content_changed)
{
    for ( i64 i = 0; i < count; ++i ) {
        Stroke* s = &strokes[i];
        if ( content_changed ) { ++s->content_revision; }
        RenderElement* re = get_render_element(s->render_handle);
        if ( re && re->bristle_elements ) {
            for ( i32 tip = 0; tip < re->bristle_count; ++tip ) {
                Stroke strand = {};
                strand.render_handle = reinterpret_cast<RenderHandle>(&re->bristle_elements[tip]);
                gpu_free_strokes(&strand, 1, r, content_changed);
            }
        }
        u64 content_revision = re ? re->content_revision + (content_changed ? 1 : 0) : 0;
        if ( re && re->mask.vbo ) {
            glDeleteBuffers(1, &re->mask.vbo);
            re->mask = {};
        }
        if ( re && re->vbo_stroke && !re->borrows_buffers ) {
            mlt_assert(re->vbo_pointa != 0);
            mlt_assert(re->vbo_pointb != 0);
            mlt_assert(re->indices != 0);

            DEBUG_gl_validate_buffer(re->vbo_stroke);
            DEBUG_gl_validate_buffer(re->vbo_pointa);
            DEBUG_gl_validate_buffer(re->vbo_pointb);
            DEBUG_gl_validate_buffer(re->indices);

            DEBUG_gl_unmark_buffer(re->vbo_stroke);
            DEBUG_gl_unmark_buffer(re->vbo_pointa);
            DEBUG_gl_unmark_buffer(re->vbo_pointb);
            DEBUG_gl_unmark_buffer(re->indices);

            glDeleteBuffers(1, &re->vbo_stroke);
            glDeleteBuffers(1, &re->vbo_pointa);
            glDeleteBuffers(1, &re->vbo_pointb);
            glDeleteBuffers(1, &re->indices);
        }
        if ( re && re->vbo_stroke ) { *re = {}; }
        if ( re ) { re->content_revision = content_revision; }
    }
}

void
gpu_free_strokes(RenderBackend* r, CanvasState* canvas, bool content_changed)
{
    if ( content_changed ) {
        portable_invalidate(r);
        free(r->sampling_pixels);
        r->sampling_pixels = NULL;
        gpu_clear_tile_cache(r);
    }
    if ( canvas->root_layer != NULL ) {
        for ( Layer* l = canvas->root_layer;
              l != NULL;
              l = l->next ) {
            StrokeList* sl = &l->strokes;
            StrokeBucket* bucket = &sl->root;
            i64 count = sl->count;
            while ( bucket ) {
                if ( count >= STROKELIST_BUCKET_COUNT ) {
                    count -= STROKELIST_BUCKET_COUNT;
                    gpu_free_strokes(bucket->data, STROKELIST_BUCKET_COUNT, r, content_changed);
                } else {
                    gpu_free_strokes(bucket->data, count, r, content_changed);
                }
                bucket = bucket->next;
            }
        }
    }
}

void
gpu_set_cook_budget(RenderBackend* r, float seconds)
{
    r->cook_deadline = seconds > 0 ? perf_counter() + (u64)(seconds / perf_count_to_sec(1000000) * 1000000.0f) : 0;
}

void
gpu_get_cook_progress(RenderBackend* r, i64* pending, i64* done)
{
    *pending = r->cook_pending;
    *done = r->cook_burst_done;
}
