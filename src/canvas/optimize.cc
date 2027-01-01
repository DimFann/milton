// Included by selection.cc after its shared stroke-editing helpers.

enum OptScope { OptScope_VIEW, OptScope_LAYER, OptScope_CANVAS };

struct OptBounds { double left, top, right, bottom; };
struct OptNeighbor { Layer* layer; Stroke* stroke; i64 index; OptBounds bounds; };

struct OptPiece
{
    i32 old_index;
    u32 source_frame;
    Stroke stroke;
};

struct OptLayer
{
    Layer* layer;
    i64 count;
    u8* dead;
    OptBounds* bounds;
    b32 complex, projected;
    DArray<OptPiece> pieces;
};

struct OptState
{
    i32 phase, stage, scope;
    i32 layer_id;
    f32 min_pct;
    char layer_name[64];
    DArray<OptLayer> layers;
    DArray<OptNeighbor> strokes;
    double complex_alpha;
    Layer* prepare_layer;
    i64 prepare_cursor;
    b32 preparing;
    b32 too_many_strokes;
    bool masks_only, review;
    u64 before_bytes, after_bytes;
    i64 layer_index, cursor;
    i64 removed_strokes, removed_erasers, cut_strokes, skipped_layers, skipped_strokes;
};

static u64 estimated_geometry_bytes(Milton* milton,OptState* plan);

static OptState g_opt;
static i32 g_opt_scope = OptScope_LAYER;
static f32 g_opt_min_pct = 5.0f;

static double
opt_proof_scale(Milton* milton)
{
    // Zooming out can expose antialiased paint outside a hard eraser's footprint.
    return max((double)milton->view->scale, ceil((double)milton_max_scale(milton) * (double)SCALE_FACTOR) + 2.0);
}

static OptBounds
opt_bounds(Stroke* stroke, double scale)
{
    OptBounds b = {1e300, 1e300, -1e300, -1e300};
    double reach = (double)stroke->brush.radius;
    if ( stroke->brush.shape == BrushShape_RECTANGLE ) {
        double aspect = (double)stroke->brush.shape_aspect;
        reach *= sqrt(1.0 + aspect * aspect);
    }
    if ( stroke->brush.pressure_size ) {
        for ( i32 i = 0; i < stroke->num_points; ++i ) {
            reach = max(reach, sel_radius_at(stroke, i, true));
        }
    }
    reach = max(reach, 0.0) + 2.0 * scale;
    for ( i32 i = 0; i < stroke->num_points; ++i ) {
        b.left = min(b.left, (double)stroke->points[i].x - reach);
        b.right = max(b.right, (double)stroke->points[i].x + reach);
        b.top = min(b.top, (double)stroke->points[i].y - reach);
        b.bottom = max(b.bottom, (double)stroke->points[i].y + reach);
    }
    return b;
}

static b32
opt_intersects(OptBounds a, OptBounds b)
{
    return a.left <= b.right && a.right >= b.left && a.top <= b.bottom && a.bottom >= b.top;
}

static b32
opt_invalid_layer(Layer* layer)
{
    const i64 coordinate_limit = (i64)1 << 50;
    for ( i64 i = 0; i < layer->strokes.count; ++i ) {
        Stroke* s = get(&layer->strokes, i);
        // Optimization compares coverage across strokes. Never combine cels.
        if (s->cel != layer->strokes[0]->cel) return true;
        if ( s->brush.radius < 0 || !(s->brush.alpha >= 0.0f && s->brush.alpha <= 1.0f)
             || !(s->brush.color.a >= 0.0f && s->brush.color.a <= 1.0f)
             || !(s->brush.color.r >= 0.0f && s->brush.color.r <= s->brush.color.a + 0.00001f)
             || !(s->brush.color.g >= 0.0f && s->brush.color.g <= s->brush.color.a + 0.00001f)
             || !(s->brush.color.b >= 0.0f && s->brush.color.b <= s->brush.color.a + 0.00001f)
             || (s->brush.shape != BrushShape_ROUND && s->brush.shape != BrushShape_RECTANGLE
                 && !(s->brush.shape == BrushShape_BRISTLE && s->bristles && speckle_map_valid(*s->bristles)))
             || (s->brush.shape == BrushShape_RECTANGLE
                 && !(s->brush.shape_aspect > 0.0f && s->brush.shape_aspect <= 1.0f)) ) { return true; }
        for ( i32 j = 0; j < s->num_points; ++j ) {
            if ( s->points[j].x < -coordinate_limit || s->points[j].x > coordinate_limit
                 || s->points[j].y < -coordinate_limit || s->points[j].y > coordinate_limit
                 || !(s->pressures[j] >= 0.0f && s->pressures[j] <= 1.0f)
                 || (s->angles && !(s->angles[j] >= -1.0e6f && s->angles[j] <= 1.0e6f)) ) { return true; }
        }
    }
    return false;
}

static OptBounds
opt_footprint_bounds(Stroke* stroke, double scale)
{
    OptBounds bounds = opt_bounds(stroke, scale);
    if ( stroke->flags & StrokeFlag_DISTANCE_TO_OPACITY ) {
        // The feather profile reaches zero at the geometric edge; keep a rounding margin.
        double padding = 2.0 * scale - max(1.0, scale / 32.0);
        bounds.left += padding; bounds.right -= padding;
        bounds.top += padding; bounds.bottom -= padding;
    }
    return bounds;
}

static b32
opt_paths_overlap(Stroke* a, Stroke* b, double scale, u32 start, b32* timed_out)
{
    double ra = (double)a->brush.radius;
    double rb = (double)b->brush.radius;
    if ( a->brush.shape == BrushShape_RECTANGLE ) { ra *= sqrt(1.0 + (double)a->brush.shape_aspect * a->brush.shape_aspect); }
    if ( b->brush.shape == BrushShape_RECTANGLE ) { rb *= sqrt(1.0 + (double)b->brush.shape_aspect * b->brush.shape_aspect); }
    ra += (a->flags & StrokeFlag_DISTANCE_TO_OPACITY) ? max(1.0, scale / 32.0) : 2.0 * scale;
    rb += (b->flags & StrokeFlag_DISTANCE_TO_OPACITY) ? max(1.0, scale / 32.0) : 2.0 * scale;
    double reach = ra + rb;
    i32 pairs_a = max(a->num_points - 1, 1), pairs_b = max(b->num_points - 1, 1);
    i64 checks = 0;
    for ( i32 i = 0; i < pairs_a; ++i ) {
        v2l a0 = a->points[i], a1 = a->points[min(i + 1, a->num_points - 1)];
        for ( i32 j = 0; j < pairs_b; ++j ) {
            if ( (++checks & 511) == 0 && SDL_GetTicks() - start > 100 ) { *timed_out = true; return true; }
            v2l b0 = b->points[j], b1 = b->points[min(j + 1, b->num_points - 1)];
            if ( max((double)a0.x, (double)a1.x) + reach < min((double)b0.x, (double)b1.x)
                 || max((double)b0.x, (double)b1.x) + reach < min((double)a0.x, (double)a1.x)
                 || max((double)a0.y, (double)a1.y) + reach < min((double)b0.y, (double)b1.y)
                 || max((double)b0.y, (double)b1.y) + reach < min((double)a0.y, (double)a1.y) ) { continue; }
            double ac = ((double)a1.x - a0.x) * ((double)b0.y - a0.y) - ((double)a1.y - a0.y) * ((double)b0.x - a0.x);
            double ad = ((double)a1.x - a0.x) * ((double)b1.y - a0.y) - ((double)a1.y - a0.y) * ((double)b1.x - a0.x);
            double ba = ((double)b1.x - b0.x) * ((double)a0.y - b0.y) - ((double)b1.y - b0.y) * ((double)a0.x - b0.x);
            double bb = ((double)b1.x - b0.x) * ((double)a1.y - b0.y) - ((double)b1.y - b0.y) * ((double)a1.x - b0.x);
            if ( ((ac <= 0 && ad >= 0) || (ac >= 0 && ad <= 0))
                 && ((ba <= 0 && bb >= 0) || (ba >= 0 && bb <= 0)) ) { return true; }
            double d = min(min(sel_dist_to_seg((double)a0.x, (double)a0.y, (double)b0.x, (double)b0.y, (double)b1.x, (double)b1.y),
                               sel_dist_to_seg((double)a1.x, (double)a1.y, (double)b0.x, (double)b0.y, (double)b1.x, (double)b1.y)),
                           min(sel_dist_to_seg((double)b0.x, (double)b0.y, (double)a0.x, (double)a0.y, (double)a1.x, (double)a1.y),
                               sel_dist_to_seg((double)b1.x, (double)b1.y, (double)a0.x, (double)a0.y, (double)a1.x, (double)a1.y)));
            if ( d <= reach ) { return true; }
        }
    }
    return false;
}

static void
opt_free(OptState* o)
{
    for ( i64 i = 0; i < o->layers.count; ++i ) {
        OptLayer* plan = &o->layers[i];
        free(plan->dead);
        free(plan->bounds);
        for ( i64 j = 0; j < plan->pieces.count; ++j ) {
            Stroke* s = &plan->pieces[j].stroke;
            free(s->points);
            free(s->pressures);
            free(s->angles);
        }
        release(&plan->pieces);
    }
    release(&o->layers);
    release(&o->strokes);
    *o = {};
}

b32
optimize_active()
{
    return g_opt.phase != 0;
}

void
optimize_request(Milton* milton)
{
    if ( g_opt.phase != 0 || !milton->canvas->working_layer ) { return; }
    selection_finish(milton);
    g_opt.phase = 1;
    g_opt.scope = g_opt_scope;
    g_opt.min_pct = g_opt_min_pct;
    g_opt.layer_id = milton->canvas->working_layer->id;
    snprintf(g_opt.layer_name, sizeof(g_opt.layer_name), "%s", milton->canvas->working_layer->name);
}

static b32
opt_in_view(CanvasView* view, OptBounds b)
{
    v2l corners[] = {
        {(i64)floor(b.left), (i64)floor(b.top)}, {(i64)ceil(b.right), (i64)floor(b.top)},
        {(i64)floor(b.left), (i64)ceil(b.bottom)}, {(i64)ceil(b.right), (i64)ceil(b.bottom)},
    };
    for ( int i = 0; i < 4; ++i ) {
        v2l p = canvas_to_raster(view, corners[i]);
        if ( p.x < 2 || p.y < 2 || p.x >= view->screen_size.w - 2 || p.y >= view->screen_size.h - 2 ) {
            return false;
        }
    }
    return true;
}

static double
opt_eraser_lower(Stroke* candidate, Stroke* eraser, double scale)
{
    if ( !(eraser->flags & StrokeFlag_ERASER) || eraser->mask
         || (eraser->flags & (StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY))
         || eraser->brush.shape != BrushShape_ROUND || eraser->num_points <= 0 ) { return 0.0; }
    if ( !sel_stroke_covered_by(candidate, eraser, 2.0 * scale) ) { return 0.0; }
    double alpha = clamp((double)eraser->brush.alpha, 0.0, 1.0);
    if ( alpha >= 0.999 ) { return 1.0; }
    return max(0.0, alpha - 1.0 / 255.0);
}

static b32
opt_discard_piece(Milton* milton, OptLayer* target, i64 index, Stroke* candidate,
                  DArray<OptNeighbor>* neighbors, double complex_alpha, u32 start, b32* timed_out)
{
    OptState* o = &g_opt;
    double scale = opt_proof_scale(milton);
    OptBounds bounds = opt_bounds(candidate, scale);
    if ( o->scope == OptScope_VIEW && !opt_in_view(milton->view, opt_bounds(candidate, (double)milton->view->scale)) ) { return false; }

    // A later opaque eraser or paint stroke removes this contribution independently of other layers.
    for ( i64 i = 0; i < neighbors->count; ++i ) {
        if ( (i & 63) == 0 && SDL_GetTicks() - start > 100 ) { *timed_out = true; return false; }
        OptNeighbor* n = &(*neighbors)[i];
        if ( n->layer != target->layer || n->index <= index || !opt_intersects(bounds, n->bounds) ) { continue; }
        Stroke* s = n->stroke;
        if ( opt_eraser_lower(candidate, s, scale) == 1.0 ) { return true; }
        if ( !(s->flags & (StrokeFlag_ERASER | StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH
                           | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY))
             && !s->mask && s->brush.shape == BrushShape_ROUND && s->brush.color.a >= 1.0f
             && sel_stroke_covered_by(candidate, s, 2.0 * scale) ) { return true; }
    }

    double combined = complex_alpha;
    double layer_alpha = 0.0;
    Layer* current = NULL;
    auto finish_layer = [&]() {
        if ( current ) {
            double a = layer_alpha * clamp((double)current->alpha, 0.0, 1.0);
            combined += (1.0 - combined) * a;
            if ( a > 0.0 ) { combined = min(1.0, combined + 1.0 / 255.0); }
        }
    };
    for ( i64 i = 0; i < neighbors->count; ++i ) {
        if ( (i & 63) == 0 && SDL_GetTicks() - start > 100 ) { *timed_out = true; return false; }
        OptNeighbor* n = &(*neighbors)[i];
        if ( n->layer != current ) {
            finish_layer();
            current = n->layer;
            layer_alpha = 0.0;
        }
        if ( !opt_intersects(bounds, n->bounds) ) { continue; }
        Stroke* s = n->stroke;
        if ( s->flags & StrokeFlag_ERASER ) {
            double erased = opt_eraser_lower(candidate, s, scale);
            layer_alpha = min(1.0, layer_alpha * (1.0 - erased) + (erased > 0.0 && erased < 1.0 ? 1.0 / 255.0 : 0.0));
        } else {
            double alpha = clamp((double)s->brush.color.a, 0.0, 1.0);
            if ( s->bristles ) { alpha = 1.0; }
            if ( alpha > 0.0 ) { alpha = min(1.0, alpha + 1.0 / 255.0); }
            layer_alpha += (1.0 - layer_alpha) * alpha;
            if ( alpha > 0.0 ) { layer_alpha = min(1.0, layer_alpha + 1.0 / 255.0); }
        }
    }
    finish_layer();
    return combined <= 0.0 || combined < (double)o->min_pct / 100.0;
}

static void
opt_store_piece(OptLayer* plan, i32 index, Stroke* original, CutPoints* points)
{
    if ( !points->n ) { return; }
    OptPiece piece = {};
    piece.old_index = index;
    piece.stroke = *original;
    piece.stroke.num_points = points->n;
    piece.stroke.points = (v2l*)mlt_calloc((size_t)points->n, sizeof(v2l), "Optimize points");
    piece.stroke.pressures = (f32*)mlt_calloc((size_t)points->n, sizeof(f32), "Optimize pressures");
    memcpy(piece.stroke.points, points->p, sizeof(v2l) * (size_t)points->n);
    memcpy(piece.stroke.pressures, points->q, sizeof(f32) * (size_t)points->n);
    if ( original->angles ) {
        piece.stroke.angles = (f32*)mlt_calloc((size_t)points->n, sizeof(f32), "Optimize angles");
        memcpy(piece.stroke.angles, points->angle, sizeof(f32) * (size_t)points->n);
    }
    piece.stroke.render_handle = 0;
    piece.stroke.bounding_rect = bounding_box_for_stroke(&piece.stroke);
    push(&plan->pieces, piece);
    points->n = 0;
}

// Interior runs may only be split when the two remaining swept paths
// have disjoint footprints. Otherwise a translucent self-intersection
// would be composited twice. Include filter and antialias margins.
static void
opt_projected_paint(Milton* m,OptLayer* plan,i64 index)
{
    auto& world=*m->canvas->infinite;
    Stroke* paint=get(&plan->layer->strokes,index);
    if (paint->flags & StrokeFlag_ERASER || paint->num_points<=0) return;
    if (g_opt.scope==OptScope_VIEW && !opt_in_view(m->view,opt_bounds(paint,m->view->scale))) return;
    std::vector<u8> hidden;
    i64 margin=i64(ceil(2*opt_proof_scale(m)));
    auto start=SDL_GetTicks();
    for (i64 i=index+1;i<plan->count;++i) {
        if (SDL_GetTicks()-start>50) break;
        Stroke* eraser=get(&plan->layer->strokes,i);
        if (sel_frame_covered(world,paint,eraser,margin,&hidden)) {
            plan->dead[index]=1;
            ++g_opt.removed_strokes;
            return;
        }
    }
    if (hidden.empty() || paint->num_points<3 || paint->num_points>STROKE_EDIT_POINTS) return;
    int first=0,last=paint->num_points-1;
    while (first<last && hidden[first]) ++first;
    while (last>first && hidden[last-1]) --last;
    if (first==last || std::find(hidden.begin(),hidden.end(),u8(1))==hidden.end()) return;
    auto* src=world.lookup(paint->points,paint->num_points,paint->brush.radius);
    const auto* samples=src ? src->original.data() : paint->points;
    u32 frame=src ? src->frame : world.current;
    i64 radius=src ? src->radius : paint->brush.radius;
    auto store=[&](int begin,int end) {
        CutPoints keep{};
        for (int i=begin;i<=end;++i)
            cut_points_push(&keep,samples[i],paint->pressures[i],paint->angles ? paint->angles[i] : 0);
        opt_store_piece(plan,i32(index),paint,&keep);
        free(keep.p); free(keep.q); free(keep.angle);
        auto& piece=plan->pieces[plan->pieces.count-1];
        piece.source_frame=frame;
        piece.stroke.large_dab=nullptr;
        piece.stroke.brush.radius=radius;
    };
    const double padding=2.*radius+2.*margin*InfiniteCanvas::factor(
        world.frames[world.current].level,world.frames[frame].level);
    auto disjoint=[&](Rect a,Rect b) {
        auto separated=[&](i64 l,i64 r) { return canvas_coordinate_difference(l,r)>padding+8192.; };
        return separated(a.left,b.right) || separated(b.left,a.right) ||
               separated(a.top,b.bottom) || separated(b.top,a.bottom);
    };
    auto extend=[](Rect& bounds,v2l p) {
        bounds.left=min(bounds.left,p.x); bounds.right=max(bounds.right,p.x);
        bounds.top=min(bounds.top,p.y); bounds.bottom=max(bounds.bottom,p.y);
    };
    std::vector<Rect> suffix(last+1);
    Rect box=rect_without_size();
    for (int i=last;i>=first;--i) { extend(box,samples[i]); suffix[i]=box; }
    int begin=first;
    box=rect_without_size();
    for (int i=first;i<last;++i) {
        extend(box,samples[i]);
        if (!hidden[i]) continue;
        int next=i+1;
        while (next<last && hidden[next]) ++next;
        if (disjoint(box,suffix[next])) {
            store(begin,i);
            begin=next;
            box=rect_without_size();
        } else {
            for (int k=i+1;k<next;++k) extend(box,samples[k]);
        }
        i=next-1;
    }
    if (!begin && last==paint->num_points-1) return;
    store(begin,last);
    plan->dead[index]=2;
    ++g_opt.cut_strokes;
}

static void
opt_append_point(CutPoints* points, v2l p, f32 pressure, f32 angle)
{
    if ( points->n ) {
        i32 last = points->n - 1;
        if ( points->p[last].x == p.x && points->p[last].y == p.y
             && points->q[last] == pressure && points->angle[last] == angle ) { return; }
    }
    cut_points_push(points, p, pressure, angle);
}

static void
opt_evaluate(Milton* milton, OptLayer* plan, i64 index)
{
    OptState* o = &g_opt;
    Stroke* source = get(&plan->layer->strokes, index);
    if ( source->num_points <= 0 || source->bristles
         || (source->flags & StrokeFlag_ERASER) ) { return; }
    u32 start = SDL_GetTicks();
    b32 timed_out = false;
    double scale = (double)milton->view->scale;
    OptBounds source_bounds = plan->bounds[index];
    DArray<OptNeighbor> neighbors = {};
    for ( i64 i = 0; i < o->strokes.count; ++i ) {
        if ( (i & 255) == 0 && SDL_GetTicks() - start > 100 ) { timed_out = true; break; }
        OptNeighbor* n = &o->strokes[i];
        if (n->layer != plan->layer && (n->layer->animated() || plan->layer->animated())) continue;
        if ( opt_intersects(source_bounds, n->bounds) ) { push(&neighbors, *n); }
    }

    CutPoints keep = {};
    b32 removed = false;
    i64 first_piece = plan->pieces.count;
    i32 pairs = max(source->num_points - 1, 1);
    for ( i32 i = 0; i < pairs && !timed_out; ++i ) {
        i32 j = min(i + 1, source->num_points - 1);
        double dx = (double)source->points[j].x - (double)source->points[i].x;
        double dy = (double)source->points[j].y - (double)source->points[i].y;
        double length = sqrt(dx * dx + dy * dy);
        double step = max(2.0 * (double)source->brush.radius, 8.0 * scale);
        i32 parts = (i32)min(max(ceil(length / max(step, 1.0)), 1.0), 16.0);
        for ( i32 p = 0; p < parts && !timed_out; ++p ) {
            f32 t0 = (f32)p / parts, t1 = (f32)(p + 1) / parts;
            v2l pts[2] = {
                {(i64)llround((double)source->points[i].x + dx * t0), (i64)llround((double)source->points[i].y + dy * t0)},
                {(i64)llround((double)source->points[i].x + dx * t1), (i64)llround((double)source->points[i].y + dy * t1)},
            };
            f32 pressures[2] = {
                source->pressures[i] + (source->pressures[j] - source->pressures[i]) * t0,
                source->pressures[i] + (source->pressures[j] - source->pressures[i]) * t1,
            };
            f32 angles[2] = {sel_angle_at(source, i, t0), sel_angle_at(source, i, t1)};
            Stroke candidate = *source;
            candidate.points = pts;
            candidate.pressures = pressures;
            candidate.angles = source->angles ? angles : NULL;
            candidate.num_points = source->num_points == 1 ? 1 : 2;
            candidate.bounding_rect = bounding_box_for_stroke(&candidate);
            b32 drop = opt_discard_piece(milton, plan, index, &candidate, &neighbors, o->complex_alpha, start, &timed_out);
            if ( timed_out ) { break; }
            if ( drop ) {
                removed = true;
                if ( keep.n ) {
                    opt_append_point(&keep, pts[0], pressures[0], angles[0]);
                    opt_store_piece(plan, (i32)index, source, &keep);
                }
            } else {
                if ( !keep.n ) { opt_append_point(&keep, pts[0], pressures[0], angles[0]); }
                if ( p == parts - 1 && source->num_points > 1 ) {
                    opt_append_point(&keep, pts[1], pressures[1], angles[1]);
                }
            }
        }
    }
    if ( timed_out ) {
        while ( plan->pieces.count > first_piece ) {
            OptPiece piece = pop(&plan->pieces);
            free(piece.stroke.points); free(piece.stroke.pressures); free(piece.stroke.angles);
        }
        ++o->skipped_strokes;
    } else if ( removed ) {
        opt_store_piece(plan, (i32)index, source, &keep);
        b32 valid = true;
        for ( i64 i = first_piece; i < plan->pieces.count; ++i ) {
            if ( plan->pieces[i].stroke.num_points > STROKE_EDIT_POINTS ) { valid = false; }
        }
        if ( valid ) {
            plan->dead[index] = plan->pieces.count == first_piece ? 1 : 2;
            if ( plan->dead[index] == 1 ) { ++o->removed_strokes; }
            else { ++o->cut_strokes; }
        } else {
            while ( plan->pieces.count > first_piece ) {
                OptPiece piece = pop(&plan->pieces);
                free(piece.stroke.points); free(piece.stroke.pressures); free(piece.stroke.angles);
            }
            ++o->skipped_strokes;
        }
    }
    free(keep.p); free(keep.q); free(keep.angle);
    release(&neighbors);
}

static void
opt_prune_complex_eraser(Milton* milton, OptLayer* plan, i64 index)
{
    Stroke* eraser = get(&plan->layer->strokes, index);
    if ( !(eraser->flags & StrokeFlag_ERASER) || eraser->num_points <= 0 ) { return; }
    if ( g_opt.scope == OptScope_VIEW
         && !opt_in_view(milton->view, opt_bounds(eraser, (double)milton->view->scale)) ) { return; }
    // Only results consumed by this operation can be erased here.
    auto* operations = plan->layer->groups;
    auto* op = eraser->group_id ? layer::find_group(operations, eraser->group_id) : nullptr;
    if (eraser->group_id && !op) return;
    int first = op ? op->id - op->span : 1;
    for (auto* g = operations; g != op; g = g->next)
        if (g->id >= first && g->effects) return;

    double scale = opt_proof_scale(milton);
    OptBounds eb = plan->bounds[index];
    u32 start = SDL_GetTicks();
    for ( i64 i = 0; i < plan->count; ++i ) {
        if ( (i & 255) == 0 && SDL_GetTicks() - start > 100 ) { ++g_opt.skipped_strokes; return; }
        Stroke* earlier = get(&plan->layer->strokes, i);
        if ( earlier->num_points <= 0 || (earlier->flags & StrokeFlag_ERASER) ) { continue; }
        b32 in_scope = earlier->group_id == eraser->group_id
                       ? i < index : (earlier->group_id >= first && (!op || earlier->group_id < op->id));
        if ( !in_scope || !opt_intersects(eb, plan->bounds[i]) ) { continue; }
        b32 timed_out = false;
        if ( opt_paths_overlap(eraser, earlier, scale, start, &timed_out) ) {
            if ( timed_out ) { ++g_opt.skipped_strokes; }
            return;
        }
    }
    plan->dead[index] = 1;
    ++g_opt.removed_erasers;
}

static void
opt_prune_eraser(Milton* milton, OptLayer* plan, i64 index)
{
    if ( plan->complex ) { opt_prune_complex_eraser(milton, plan, index); return; }
    Stroke* eraser = get(&plan->layer->strokes, index);
    if ( !(eraser->flags & StrokeFlag_ERASER) || eraser->num_points <= 0 ) { return; }
    double scale = opt_proof_scale(milton);
    OptBounds eb = plan->bounds[index];
    if ( g_opt.scope == OptScope_VIEW && !opt_in_view(milton->view, opt_bounds(eraser, (double)milton->view->scale)) ) { return; }
    u32 start = SDL_GetTicks();
    for ( i64 i = 0; i < index; ++i ) {
        if ( (i & 255) == 0 && SDL_GetTicks() - start > 100 ) { ++g_opt.skipped_strokes; return; }
        Stroke* s = get(&plan->layer->strokes, i);
        if ( s->flags & StrokeFlag_ERASER || s->num_points <= 0 || plan->dead[i] == 1 ) { continue; }
        if ( plan->dead[i] == 2 ) {
            for ( i64 j = 0; j < plan->pieces.count; ++j ) {
                if ( (j & 255) == 0 && SDL_GetTicks() - start > 100 ) { ++g_opt.skipped_strokes; return; }
                if ( plan->pieces[j].old_index == i && opt_intersects(eb, opt_bounds(&plan->pieces[j].stroke, scale)) ) { return; }
            }
        } else if ( opt_intersects(eb, plan->bounds[i]) ) { return; }
    }
    plan->dead[index] = 1;
    ++g_opt.removed_erasers;
}

static void
opt_apply(Milton* milton)
{
    OptState* o = &g_opt;
    for ( i64 k = 0; k < o->layers.count; ++k ) {
        OptLayer* p = &o->layers[k];
        i32 n = 0;
        for ( i64 i = 0; i < p->count; ++i ) { if ( p->dead[i] ) { ++n; } }
        if ( n ) {
            SelOpItem* items = (SelOpItem*)mlt_calloc((size_t)n, sizeof(SelOpItem), "Optimize removals");
            i32 j = 0;
            for ( i64 i = 0; i < p->count; ++i ) { if ( p->dead[i] ) { items[j++].index = (i32)i; } }
            list_remove(milton, p->layer, items, n);
            free(items);
        }
        if ( p->pieces.count ) {
            SelOpItem* items = (SelOpItem*)mlt_calloc((size_t)p->pieces.count, sizeof(SelOpItem), "Optimize insertions");
            i64 next_index = 0, j = 0;
            for ( i64 i = 0; i < p->count; ++i ) {
                if ( !p->dead[i] ) { ++next_index; }
                else if ( p->dead[i] == 2 ) {
                    while ( j < p->pieces.count && p->pieces[j].old_index == i ) {
                        Stroke piece = p->pieces[j].stroke;
                        piece.points = arena_alloc_array(&milton->canvas->arena, piece.num_points, v2l);
                        piece.pressures = arena_alloc_array(&milton->canvas->arena, piece.num_points, f32);
                        memcpy(piece.points, p->pieces[j].stroke.points, sizeof(v2l) * (size_t)piece.num_points);
                        memcpy(piece.pressures, p->pieces[j].stroke.pressures, sizeof(f32) * (size_t)piece.num_points);
                        if ( piece.angles ) {
                            piece.angles = arena_alloc_array(&milton->canvas->arena, piece.num_points, f32);
                            memcpy(piece.angles, p->pieces[j].stroke.angles, sizeof(f32) * (size_t)piece.num_points);
                        }
                        if (p->projected) {
                            auto* world=milton->canvas->infinite;
                            world->stroke(piece,p->pieces[j].source_frame,world->current);
                        }
                        piece.id = milton->canvas->stroke_id_count++;
                        items[j].index = (i32)next_index++;
                        items[j++].stroke = piece;
                    }
                }
            }
            list_insert(p->layer, items, (i32)p->pieces.count);
            free(items);
        }
    }
    CanvasState* canvas = milton->canvas;
    reset(&canvas->history);
    reset(&canvas->redo_stack);
    reset(&canvas->background_changes);
    reset(&canvas->stroke_graveyard);
    selection_reset(milton);
    milton->selection->dirty = true;
    milton->flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
    milton->render_settings.do_full_redraw = true;
    gpu_clear_tile_cache(milton->renderer);
}

static void
opt_step(Milton* milton)
{
    OptState* o = &g_opt;
    if ( o->stage == 0 ) {
        if ( !o->preparing ) {
            o->prepare_layer = milton->canvas->root_layer;
            o->prepare_cursor = -1;
            o->preparing = true;
        }
        u32 start = SDL_GetTicks();
        while ( o->prepare_layer && SDL_GetTicks() - start < 25 ) {
            Layer* l = o->prepare_layer;
            if ( o->prepare_cursor < 0 ) {
                if ( o->scope != OptScope_CANVAS && l->id != o->layer_id ) {
                    o->prepare_layer = l->next;
                    continue;
                }
                if ( (!o->masks_only && !(l->flags & LayerFlags_VISIBLE)) || opt_invalid_layer(l) || l->strokes.count > INT_MAX ) {
                    ++o->skipped_layers;
                    if ( l->flags & LayerFlags_VISIBLE ) {
                        double a = clamp((double)l->alpha, 0.0, 1.0);
                        o->complex_alpha += (1.0 - o->complex_alpha) * a;
                        if ( a > 0.0 ) { o->complex_alpha = min(1.0, o->complex_alpha + 1.0 / 255.0); }
                    }
                    o->prepare_layer = l->next;
                    continue;
                }
                OptLayer p = {};
                p.layer = l;
                p.count = l->strokes.count;
                p.complex = layer_has_replay_dependencies(l) || l->effects != NULL;
                p.projected = milton->canvas->infinite && milton->canvas->infinite->projected(l);
                if (o->masks_only && p.projected) ++o->skipped_layers;
                if (!o->masks_only && (p.complex || p.projected)) {
                    if (p.complex) ++o->skipped_layers;
                    double a = clamp((double)l->alpha, 0.0, 1.0);
                    o->complex_alpha += (1.0 - o->complex_alpha) * a;
                    if ( a > 0.0 ) { o->complex_alpha = min(1.0, o->complex_alpha + 1.0 / 255.0); }
                }
                p.dead = (u8*)mlt_calloc((size_t)max(p.count, (i64)1), 1, "Optimize state");
                if (!o->masks_only) p.bounds = (OptBounds*)mlt_calloc((size_t)max(p.count, (i64)1), sizeof(OptBounds), "Optimize bounds");
                push(&o->layers, p);
                o->prepare_cursor = 0;
            }
            OptLayer* plan = &o->layers[o->layers.count - 1];
            if ( o->prepare_cursor >= plan->count ) {
                o->prepare_layer = l->next;
                o->prepare_cursor = -1;
                continue;
            }
            i64 i = o->prepare_cursor++;
            Stroke* s = get(&l->strokes, i);
            double scale = opt_proof_scale(milton);
            if (plan->projected) continue;
            // Disjoint positive clips cannot paint at any zoom. Check the
            // masks alone, independent of the current tip or screen bounds.
            Rect clip=mask_unbounded_rect();
            if (s->mask && !clip_mask_bounds(clip,s->mask)
                && (o->scope!=OptScope_VIEW || opt_in_view(milton->view,opt_bounds(s,milton->view->scale)))) {
                plan->dead[i]=1;
                if (s->flags & StrokeFlag_ERASER) ++o->removed_erasers;
                else ++o->removed_strokes;
                continue;
            }
            if (o->masks_only) continue;
            plan->bounds[i] = plan->complex ? opt_footprint_bounds(s, scale) : opt_bounds(s, scale);
            if ( !plan->complex && s->num_points > 0 ) { push(&o->strokes, OptNeighbor{l, s, i, plan->bounds[i]}); }
        }
        if ( !o->prepare_layer ) { o->stage = o->masks_only ? 3 : 1; }
        return;
    }
    if ( o->stage == 1 || o->stage == 2 ) {
        u32 start = SDL_GetTicks();
        while ( o->layer_index < o->layers.count && SDL_GetTicks() - start < 25 ) {
            OptLayer* p = &o->layers[o->layer_index];
            if ( o->cursor >= p->count ) { ++o->layer_index; o->cursor = 0; continue; }
            if (p->projected && !p->complex && o->stage==1) opt_projected_paint(milton,p,o->cursor);
            if (p->projected || p->dead[o->cursor]==1) { ++o->cursor; continue; }
            if ( o->stage == 1 ) {
                if ( !p->complex ) { opt_evaluate(milton, p, o->cursor); }
            } else {
                opt_prune_eraser(milton, p, o->cursor);
            }
            ++o->cursor;
        }
        if ( o->layer_index >= o->layers.count ) {
            ++o->stage;
            o->layer_index = 0;
            o->cursor = 0;
        }
        return;
    }
    i64 new_ids = 0;
    for ( i64 k = 0; k < o->layers.count; ++k ) {
        OptLayer* p = &o->layers[k];
        i64 removed = 0;
        for ( i64 i = 0; i < p->count; ++i ) { if ( p->dead[i] ) { ++removed; } }
        if ( p->pieces.count > INT_MAX || p->count - removed + p->pieces.count > INT_MAX ) {
            o->too_many_strokes = true;
            o->phase = 3;
            return;
        }
        new_ids += p->pieces.count;
        if ( new_ids > INT_MAX || (i64)milton->canvas->stroke_id_count + new_ids > INT_MAX ) {
            o->too_many_strokes = true;
            o->phase = 3;
            return;
        }
    }
    if (o->review) {
        o->before_bytes=estimated_geometry_bytes(milton,nullptr);
        o->after_bytes=estimated_geometry_bytes(milton,o);
        o->phase=4;
        return;
    }
    opt_apply(milton);
    o->phase = 3;
}

void
optimize_draw(Milton* milton)
{
    OptState* o = &g_opt;
    if ( !o->phase ) { return; }
    f32 ui = milton->gui->scale;
    const char* title = loc_window(TXT_ui_optimize_label);
    if ( !ImGui::IsPopupOpen(title) ) { ImGui::OpenPopup(title); }
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if ( !ImGui::BeginPopupModal(title, NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove) ) { return; }
    if ( o->phase == 1 ) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ui * 420);
        ImGui::Text(loc(TXT_opt_layer), o->layer_name);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.35f, 0.3f, 1.0f));
        ImGui::TextWrapped("%s", loc(TXT_opt_warn));
        ImGui::TextWrapped("%s", loc(TXT_opt_save));
        ImGui::PopStyleColor();
        ImGui::TextWrapped("%s", loc(TXT_opt_help));
        ImGui::TextWrapped("%s", loc(TXT_opt_scope));
        ImGui::PopTextWrapPos();
        if ( ImGui::RadioButton(loc(TXT_opt_view), o->scope == OptScope_VIEW) ) { o->scope = g_opt_scope = OptScope_VIEW; }
        if ( ImGui::RadioButton(loc(TXT_opt_entire), o->scope == OptScope_LAYER) ) { o->scope = g_opt_scope = OptScope_LAYER; }
        if ( ImGui::RadioButton(loc(TXT_opt_canvas), o->scope == OptScope_CANVAS) ) { o->scope = g_opt_scope = OptScope_CANVAS; }
        ImGui::Checkbox(loc(TXT_opt_masks_only),&o->masks_only);
        ImGui::BeginDisabled(o->masks_only);
        ImGui::PushItemWidth(ui * 200);
        if ( ImGui::SliderFloat(loc(TXT_opt_opacity), &o->min_pct, 0.0f, 50.0f, "%.0f%%") ) { g_opt_min_pct = o->min_pct; }
        ImGui::PopItemWidth();
        ImGui::EndDisabled();
        if ( ImGui::Button(loc(TXT_opt_analyze), ImVec2(ui * 240, 0)) ) {
            o->review=true;
            o->phase=2;
            o->stage=0;
        }
        ImGui::SameLine();
        if ( ImGui::Button(loc(TXT_cancel), ImVec2(ui * 100, 0)) ) { ImGui::CloseCurrentPopup(); opt_free(o); }
    } else if ( o->phase == 2 ) {
        ImGui::Text("%s", o->stage == 0 ? loc(TXT_opt_prepare) : o->stage == 1 ? loc(TXT_opt_strokes) : o->stage == 2 ? loc(TXT_opt_erasers) : loc(TXT_opt_applying));
        ImGui::Text(loc(TXT_opt_progress), (long long)min(o->layer_index + 1, o->layers.count), (long long)o->layers.count);
        f32 fraction = 0.0f;
        if ( o->layers.count > 0 && o->stage > 0 ) {
            double within = o->layer_index < o->layers.count && o->layers[o->layer_index].count
                ? (double)o->cursor / o->layers[o->layer_index].count : 0.0;
            fraction = (f32)((o->stage - 1 + (o->layer_index + within) / o->layers.count) / 2.0);
            fraction = clamp(fraction, 0.0f, 1.0f);
        }
        ImGui::ProgressBar(fraction, ImVec2(ui * 360, ui * 22));
        if ( ImGui::Button(loc(TXT_cancel), ImVec2(ui * 100, 0)) ) {
            ImGui::CloseCurrentPopup();
            opt_free(o);
            ImGui::EndPopup();
            return;
        }
        opt_step(milton);
        if ( milton->platform ) { milton->platform->force_next_frame = true; }
    } else if (o->phase==4) {
        ImGui::Text(loc(TXT_opt_estimate),o->before_bytes/1024.,o->after_bytes/1024.);
        ImGui::Text(loc(TXT_opt_planned),(long long)o->removed_strokes,
                    (long long)o->removed_erasers,(long long)o->cut_strokes);
        ImGui::Text("%s",loc(TXT_opt_warn));
        ImGui::Text("%s",loc(TXT_opt_save));
        ImGui::BeginDisabled(!(o->removed_strokes || o->removed_erasers || o->cut_strokes));
        if (ImGui::Button(loc(TXT_opt_apply))) {
            opt_apply(milton);
            o->phase=3;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(loc(TXT_cancel))) { ImGui::CloseCurrentPopup(); opt_free(o); }
    } else if ( o->too_many_strokes ) {
        ImGui::TextWrapped("%s", loc(TXT_opt_limit));
        if ( ImGui::Button(loc(TXT_ok), ImVec2(ui * 100, 0)) ) { ImGui::CloseCurrentPopup(); opt_free(o); }
    } else {
        ImGui::Text(loc(TXT_opt_removed),
                    (long long)o->removed_strokes, (long long)o->removed_erasers, (long long)o->cut_strokes);
        ImGui::Text(loc(TXT_opt_hidden), (long long)o->skipped_layers);
        if ( o->skipped_strokes ) { ImGui::Text(loc(TXT_opt_complex), (long long)o->skipped_strokes); }
        ImGui::Text("%s", loc(TXT_opt_done));
        if ( ImGui::Button(loc(TXT_ok), ImVec2(ui * 100, 0)) ) { ImGui::CloseCurrentPopup(); opt_free(o); }
    }
    ImGui::EndPopup();
}
