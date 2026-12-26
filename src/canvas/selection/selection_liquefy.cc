struct LiquefyDab
{
    v2l center;
    double dx, dy;
};

struct LiquefySample
{
    v2l point;
    f32 pressure;
    f32 angle;
};

static void
liquefy_swap_geometry(Milton* milton, SelOp* op)
{
#if MILTON_SAVE_ASYNC
    if ( milton->save_mutex ) { SDL_LockMutex(milton->save_mutex); }
#endif
    for ( Layer* layer = milton->canvas->root_layer; layer; layer = layer->next ) {
        if ( op->layer_id != -1 && layer->id != op->layer_id ) { continue; }
        bool changed = false;
        for ( i32 i = 0; i < op->n; ++i ) {
            SelOpItem& item = op->items[i];
            if ( item.stroke.layer_id != layer->id || item.index >= layer->strokes.count ) { continue; }
            Stroke* stroke = get(&layer->strokes, item.index);
            if ( stroke->id != item.stroke.id ) { continue; }
            std::swap(stroke->points, item.stroke.points);
            std::swap(stroke->pressures, item.stroke.pressures);
            std::swap(stroke->angles, item.stroke.angles);
            std::swap(stroke->num_points, item.stroke.num_points);
            std::swap(stroke->mask, item.stroke.mask);
            std::swap(stroke->brush.radius, item.stroke.brush.radius);
#if STROKE_DEBUG_VIZ
            std::swap(stroke->debug_flags, item.stroke.debug_flags);
#endif
            std::swap(stroke->bounding_rect, item.stroke.bounding_rect);
            gpu_free_strokes(stroke, 1, milton->renderer);
            changed = true;
        }
        if ( changed ) { list_refresh_bounds(layer); }
    }
#if MILTON_SAVE_ASYNC
    if ( milton->save_mutex ) { SDL_UnlockMutex(milton->save_mutex); }
#endif
}

bool
liquefy_active(const Milton* milton)
{
    return milton->selection->liquefy_dragging;
}

bool
liquefy_target_valid(const Milton* milton)
{
    const Layer* layer = milton->canvas->working_layer;
    if ( milton->liquefy_all_layers ) {
        return !liquefy_active(milton) || milton->selection->liquefy_layer_id == -1;
    }
    return layer && (layer->flags & LayerFlags_VISIBLE)
           && (!liquefy_active(milton) || layer->id == milton->selection->liquefy_layer_id);
}

static void
liquefy_adopt_masks(Milton* milton)
{
    auto* masks = &milton->selection->liquefy_masks;
    for ( i64 i = 0; i < masks->count; ++i ) { push(&milton->canvas->masks, masks->data[i]); }
    reset(masks);
}

bool
liquefy_finish(Milton* milton)
{
    Selection* state = milton->selection;
    state->liquefy_dragging = false;
    liquefy_adopt_masks(milton);
    if ( state->liquefy_edits.count == 0 ) { return false; }

    SelOp op = {};
    op.kind = SelOp_LIQUEFY;
    op.layer_id = state->liquefy_layer_id;
    op.n = (i32)state->liquefy_edits.count;
    op.items = (SelOpItem*)calloc((size_t)op.n, sizeof(SelOpItem));
    if ( !op.items ) { milton_die_gracefully(loc(TXT_fatal_liquefy_history)); }
    for ( i32 i = 0; i < op.n; ++i ) { op.items[i] = state->liquefy_edits.data[i].item; }
    reset(&state->liquefy_edits);
    sel_push_op(milton, op);
    return true;
}

// Sample the part of each segment that crosses the brush. This lets the tool bend
// a two-point line without adding points along its entire length.
static bool
liquefy_deform(const Stroke& stroke, v2l center, double radius, double dx, double dy,
               std::vector<LiquefySample>& samples, bool closed = false)
{
    samples.clear();
    if ( radius <= 0 || (dx == 0 && dy == 0) ) { return false; }
    const double radius_sq = radius * radius;
    // Refine large displacements more finely. The smooth falloff's
    // interpolation error scales with displacement times spacing squared.
    const double spacing = max(1.0, radius * min(0.25,sqrt(0.01*radius/hypot(dx,dy))));
    i32 available = (closed ? MAX_STROKE_MASK_POINTS : STROKE_EDIT_POINTS) - stroke.num_points;
    bool moved = false;

    auto add_sample = [&](i32 index, i32 next, double t, double x, double y) {
        v2l point = stroke.points[index];
        f32 pressure = stroke.pressures ? stroke.pressures[index] : 0.0f;
        f32 angle = stroke.angles ? stroke.angles[index] : 0.0f;
        if ( t > 0 ) {
            if ( !sel_add_local_coordinate(center.x, x, &point.x)
                 || !sel_add_local_coordinate(center.y, y, &point.y)
                 || point == stroke.points[index] || point == stroke.points[next] ) { return; }
            if ( stroke.pressures ) { pressure += (f32)(t * (stroke.pressures[next] - pressure)); }
            if ( stroke.angles ) {
                const double angle_delta = remainder((double)stroke.angles[next] - angle,
                                                     6.283185307179586);
                angle += (f32)(t * angle_delta);
            }
        }
        const double distance_sq = x*x + y*y;
        if ( distance_sq < radius_sq ) {
            const double u = 1.0 - sqrt(distance_sq) / radius;
            const double weight = u*u*(3.0 - 2.0*u);
            v2l displaced;
            if ( sel_add_local_coordinate(point.x, dx * weight, &displaced.x)
                 && sel_add_local_coordinate(point.y, dy * weight, &displaced.y) ) {
                moved = moved || !(point == displaced);
                point = displaced;
            }
        }
        samples.push_back({point, pressure, angle});
    };

    for ( i32 i = 0; i < stroke.num_points; ++i ) {
        const v2l a = stroke.points[i];
        const double x = canvas_coordinate_difference(a.x, center.x);
        const double y = canvas_coordinate_difference(a.y, center.y);
        const i32 next = i + 1 == stroke.num_points ? 0 : i + 1;
        add_sample(i, next, 0, x, y);
        if ( (!closed && next == 0) || available <= 0 ) { continue; }

        const v2l b = stroke.points[next];
        const double vx = canvas_coordinate_difference(b.x, a.x);
        const double vy = canvas_coordinate_difference(b.y, a.y);
        const double length = hypot(vx, vy);
        if ( length <= spacing ) { continue; }
        const double ux = vx / length, uy = vy / length;
        const double projection = -(x*ux + y*uy);
        const double perpendicular = x*uy - y*ux;
        if ( fabs(perpendicular) >= radius ) { continue; }
        const double half_chord = sqrt(radius_sq - perpendicular*perpendicular);
        const double first = max(0.0, projection - half_chord);
        const double last = min(length, projection + half_chord);
        if ( first >= last ) { continue; }

        const i32 intervals = (i32)ceil((last - first) / spacing);
        // Include stationary samples at the brush edge to keep the rest of a long line straight.
        const i32 count = min(available, intervals + (first > 0 && last < length ? 1 : 0));
        for ( i32 j = 0; j < count; ++j ) {
            const double fraction = count == 1 ? 0.5 : (double)j / (count - 1);
            const double offset = first + (last - first) * fraction;
            if ( offset <= 0 || offset >= length ) { continue; }
            const double along = offset - projection;
            add_sample(i, next, offset / length, along*ux + perpendicular*uy, along*uy - perpendicular*ux);
            --available;
        }
    }
    return moved;
}

static bool
liquefy_intersects(Rect bounds, v2l center, double radius)
{
    return canvas_coordinate_difference(bounds.left, center.x) <= radius
           && canvas_coordinate_difference(center.x, bounds.right) <= radius
           && canvas_coordinate_difference(bounds.top, center.y) <= radius
           && canvas_coordinate_difference(center.y, bounds.bottom) <= radius;
}

static LiquefyEdit*
liquefy_record_edit(Milton* milton, Layer* layer, i64 index, const Stroke& stroke)
{
    auto* edits = &milton->selection->liquefy_edits;
    for ( i64 j = 0; j < edits->count; ++j ) {
        LiquefyEdit& candidate = edits->data[j];
        if ( candidate.item.index == index && candidate.item.stroke.layer_id == layer->id
             && candidate.item.stroke.id == stroke.id ) { return &candidate; }
    }
    LiquefyEdit edit = {};
    edit.item.index = (i32)index;
    edit.item.stroke = stroke;
    edit.item.stroke.layer_id = layer->id;
    push(edits, edit);
    return &edits->data[edits->count - 1];
}

static bool
liquefy_dab(Milton* milton, Layer* layer, v2l center, double radius, double dx, double dy,
            std::vector<LiquefySample>& samples)
{
    bool changed = false;
    Arena* arena = &milton->canvas->arena;
    for ( i64 i = 0; i < layer->strokes.count; ++i ) {
        Stroke* stroke = get(&layer->strokes, i);
        // Fill geometry is regenerated from the deformed mask.
        if ( (stroke->flags & StrokeFlag_FILL) || stroke->num_points <= 0
             || !liquefy_intersects(stroke->bounding_rect, center, radius)
             || !liquefy_deform(*stroke, center, radius, dx, dy, samples) ) { continue; }

        LiquefyEdit* edit = liquefy_record_edit(milton, layer, i, *stroke);
        const i32 count = (i32)samples.size();
        if ( count > edit->capacity ) {
            edit->capacity = min(STROKE_EDIT_POINTS, max(count, edit->capacity * 2));
            stroke->points = arena_alloc_array(arena, edit->capacity, v2l);
            stroke->pressures = arena_alloc_array(arena, edit->capacity, f32);
            if ( stroke->angles ) { stroke->angles = arena_alloc_array(arena, edit->capacity, f32); }
#if STROKE_DEBUG_VIZ
            stroke->debug_flags = arena_alloc_array(arena, edit->capacity, int);
#endif
        }
        stroke->num_points = count;
        for ( i32 p = 0; p < count; ++p ) {
            stroke->points[p] = samples[p].point;
            stroke->pressures[p] = samples[p].pressure;
            if ( stroke->angles ) { stroke->angles[p] = samples[p].angle; }
#if STROKE_DEBUG_VIZ
            stroke->debug_flags[p] = Stroke::NONE;
#endif
        }
        stroke->bounding_rect = bounding_box_for_stroke(stroke);
        gpu_free_strokes(stroke, 1, milton->renderer);
        changed = true;
    }
    return changed;
}

struct LiquefyMaskFrame
{
    std::unordered_map<StrokeMask*, StrokeMask*> replacements;
    std::unordered_map<u64, u64> shapes;
    std::vector<v2l> points;
    std::vector<LiquefySample> samples;
    bool created = false;
};

static StrokeMask*
liquefy_deform_mask(Milton* milton, StrokeMask* mask, double radius,
                    const std::vector<LiquefyDab>& dabs, LiquefyMaskFrame& frame)
{
    if ( !mask ) { return nullptr; }
    auto existing = frame.replacements.find(mask);
    if ( existing != frame.replacements.end() ) { return existing->second; }
    StrokeMask* parent = liquefy_deform_mask(milton, mask->parent, radius, dabs, frame);

    Stroke outline = {};
    outline.points = mask->points;
    outline.num_points = mask->count;
    Rect bounds = mask->bounds;
    bool moved = false;
    for ( const LiquefyDab& dab : dabs ) {
        if ( !liquefy_intersects(bounds, dab.center, radius)
             || !liquefy_deform(outline, dab.center, radius, dab.dx, dab.dy, frame.samples, true) ) {
            continue;
        }
        frame.points.resize(frame.samples.size());
        for ( size_t i = 0; i < frame.samples.size(); ++i ) { frame.points[i] = frame.samples[i].point; }
        outline.points = frame.points.data();
        outline.num_points = (i32)frame.points.size();
        bounds = bounding_rect_for_points(outline.points, outline.num_points);
        moved = true;
    }

    StrokeMask* result = mask;
    if ( moved || parent != mask->parent ) {
        result = stroke_mask_create(outline.points, outline.num_points);
        result->inverted = mask->inverted;
        result->parent = parent;
        result->depth = mask->depth;
        // Preserve shared polygon identity for a clip and its inverse.
        result->shape = moved ? frame.shapes.emplace(mask->shape, result->shape).first->second : mask->shape;
        push(&milton->selection->liquefy_masks, result);
        frame.created = true;
    }
    frame.replacements.emplace(mask, result);
    return result;
}

static const StrokeMask*
liquefy_fill_mask(const StrokeMask* mask)
{
    const StrokeMask* boundary = nullptr;
    for ( ; mask; mask = mask->parent ) {
        if ( !mask->inverted ) { boundary = mask; }
    }
    return boundary;
}

static bool
liquefy_update_layer_masks(Milton* milton, Layer* layer, double radius,
                           const std::vector<LiquefyDab>& dabs, LiquefyMaskFrame& frame)
{
    bool changed = false;
    for ( i64 i = 0; i < layer->strokes.count; ++i ) {
        Stroke* stroke = get(&layer->strokes, i);
        if ( !stroke->mask ) { continue; }
        StrokeMask* mask = liquefy_deform_mask(milton, stroke->mask, radius, dabs, frame);
        if ( mask == stroke->mask ) { continue; }

        const StrokeMask* boundary = (stroke->flags & StrokeFlag_FILL) && stroke->num_points == 2
                                     ? liquefy_fill_mask(mask) : nullptr;
        const bool rebuild_fill = boundary && boundary != liquefy_fill_mask(stroke->mask);
        v2l points[2];
        i64 fill_radius;
        if ( rebuild_fill && !sel_fill_geometry(milton, boundary->bounds, points, &fill_radius) ) { continue; }

        LiquefyEdit* edit = liquefy_record_edit(milton, layer, i, *stroke);
        if ( rebuild_fill ) {
            if ( edit->capacity == 0 ) {
                stroke->points = arena_alloc_array(&milton->canvas->arena, 2, v2l);
                edit->capacity = 2;
            }
            stroke->points[0] = points[0];
            stroke->points[1] = points[1];
            stroke->brush.radius = fill_radius;
            stroke->bounding_rect = bounding_box_for_stroke(stroke);
        }
        stroke->mask = mask;
        gpu_free_strokes(stroke, 1, milton->renderer);
        changed = true;
    }
    return changed;
}

// The renderer snapshots masks independently. Keep only preview versions still
// referenced by the canvas or the original geometry recorded for this drag.
static void
liquefy_prune_masks(Milton* milton)
{
    auto* state = milton->selection;
    std::unordered_set<StrokeMask*> live;
    auto mark = [&](StrokeMask* mask) {
        while ( mask && live.insert(mask).second ) { mask = mask->parent; }
    };
    for ( Layer* layer = milton->canvas->root_layer; layer; layer = layer->next ) {
        for ( i64 i = 0; i < layer->strokes.count; ++i ) { mark(get(&layer->strokes, i)->mask); }
    }
    for ( i64 i = 0; i < state->liquefy_edits.count; ++i ) {
        mark(state->liquefy_edits.data[i].item.stroke.mask);
    }
    i64 kept = 0;
    for ( i64 i = 0; i < state->liquefy_masks.count; ++i ) {
        StrokeMask* mask = state->liquefy_masks.data[i];
        if ( live.count(mask) ) { state->liquefy_masks.data[kept++] = mask; }
        else { stroke_mask_free(mask); }
    }
    state->liquefy_masks.count = kept;
}

void
liquefy_input(Milton* milton, const MiltonInput* input)
{
    if ( !liquefy_target_valid(milton) ) { return; }

    Selection* state = milton->selection;
    const i64 scale = milton_render_scale(milton);
    const double radius = (double)milton_get_brush_radius(milton) * scale;
    const double strength = milton->liquefy_strength / 100.0;
    std::vector<LiquefyDab> dabs;
    std::vector<LiquefyPreviewDab> preview_dabs;
    for ( i32 i = 0; i < input->input_count; ++i ) {
        v2l point;
        if ( !try_raster_to_canvas_with_scale(milton->view, input->points[i], scale, &point) ) { continue; }
        if ( !state->liquefy_dragging ) {
            state->liquefy_dragging = true;
            state->liquefy_layer_id = milton->liquefy_all_layers ? -1 : milton->canvas->working_layer->id;
            state->liquefy_previous = point;
            continue;
        }
        const v2l previous = state->liquefy_previous;
        state->liquefy_previous = point;
        const double dx = canvas_coordinate_difference(point.x, previous.x);
        const double dy = canvas_coordinate_difference(point.y, previous.y);
        const double distance = hypot(dx, dy);
        if ( distance == 0 || strength == 0 ) { continue; }
        // Preserve quarter-radius spacing across fast drags, including
        // sparsely sampled pen packets. Bound anomalous coordinate jumps.
        const i32 steps = (i32)min(16384.0, ceil(distance / max(1.0, radius * 0.25)));
        v2l raster_previous = {};
        const bool preview = milton->renderer && milton->settings->liquefy_fast_preview
                             && try_canvas_to_raster_with_scale(milton->view, previous, scale, &raster_previous);
        const double raster_dx = preview ? canvas_coordinate_difference(input->points[i].x, raster_previous.x) : 0;
        const double raster_dy = preview ? canvas_coordinate_difference(input->points[i].y, raster_previous.y) : 0;
        for ( i32 step = 0; step < steps; ++step ) {
            const double t = (double)step / steps;
            v2l center;
            if ( sel_add_local_coordinate(previous.x, t * dx, &center.x)
                 && sel_add_local_coordinate(previous.y, t * dy, &center.y) ) {
                dabs.push_back({center, strength * dx / steps, strength * dy / steps});
                if ( preview ) {
                    preview_dabs.push_back({{(f32)(raster_previous.x + t * raster_dx),
                                             (f32)(raster_previous.y + t * raster_dy)},
                                            {(f32)(strength * raster_dx / steps), (f32)(strength * raster_dy / steps)},
                                            (f32)(radius / scale)});
                }
            }
        }
    }
    if ( dabs.empty() ) { return; }

    const bool all_layers = state->liquefy_layer_id == -1;
    std::vector<LiquefySample> samples;
    LiquefyMaskFrame mask_frame;
    bool canvas_changed = false;
    // The async writer reads both stroke geometry and its mask chain directly.
#if MILTON_SAVE_ASYNC
    if ( milton->save_mutex ) { SDL_LockMutex(milton->save_mutex); }
#endif
    for ( Layer* layer = all_layers ? milton->canvas->root_layer : milton->canvas->working_layer;
          layer; layer = all_layers ? layer->next : nullptr ) {
        if ( !(layer->flags & LayerFlags_VISIBLE) ) { continue; }
        bool changed = false;
        for ( const LiquefyDab& dab : dabs ) {
            changed |= liquefy_dab(milton, layer, dab.center, radius, dab.dx, dab.dy, samples);
        }
        changed |= liquefy_update_layer_masks(milton, layer, radius, dabs, mask_frame);
        if ( changed ) {
            list_refresh_bounds(layer);
            milton->render_settings.do_full_redraw = true;
            canvas_changed = true;
        }
    }
    if ( mask_frame.created ) { liquefy_prune_masks(milton); }
#if MILTON_SAVE_ASYNC
    if ( milton->save_mutex ) { SDL_UnlockMutex(milton->save_mutex); }
#endif
    if ( canvas_changed ) {
        for ( const LiquefyPreviewDab& dab : preview_dabs ) {
            gpu_queue_liquefy_preview(milton->renderer, dab.center, dab.delta, dab.radius);
        }
    }
}
