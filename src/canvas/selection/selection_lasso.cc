// ---- Lasso picking

struct SelEdgeKey { v2l p, q; };

static int
sel_compare_v2l(v2l a, v2l b)
{
    if ( a.x != b.x ) { return a.x < b.x ? -1 : 1; }
    if ( a.y != b.y ) { return a.y < b.y ? -1 : 1; }
    return 0;
}

static int
sel_compare_v2l_qsort(const void* l, const void* r)
{
    return sel_compare_v2l(*(const v2l*)l, *(const v2l*)r);
}

static int
sel_compare_edge_keys(const void* l, const void* r)
{
    const SelEdgeKey* a = (const SelEdgeKey*)l;
    const SelEdgeKey* b = (const SelEdgeKey*)r;
    int c = sel_compare_v2l(a->p, b->p);
    return c ? c : sel_compare_v2l(a->q, b->q);
}

// Combined areas join their separate outlines with bridge edges that are traversed once in each direction.
// They cancel out of the even-odd fill, so outline drawing and edge tests skip them. NULL when there are none.
static u8*
sel_polygon_bridges(const v2l* points, i64 n)
{
    if ( n < 3 ) { return NULL; }
    SelEdgeKey* keys = (SelEdgeKey*)malloc(sizeof(SelEdgeKey) * (size_t)n);
    if ( !keys ) { milton_die_gracefully(loc(TXT_fatal_selection_outline)); }
    for ( i64 i = 0; i < n; ++i ) { keys[i] = SelEdgeKey{ points[i], points[(i + 1) % n] }; }
    qsort(keys, (size_t)n, sizeof(SelEdgeKey), sel_compare_edge_keys);
    u8* flags = NULL;
    for ( i64 i = 0; i < n; ++i ) {
        SelEdgeKey reverse = { points[(i + 1) % n], points[i] };
        if ( reverse.p == reverse.q ) { continue; }
        if ( bsearch(&reverse, keys, (size_t)n, sizeof(SelEdgeKey), sel_compare_edge_keys) ) {
            if ( !flags ) {
                flags = (u8*)calloc((size_t)n, 1);
                if ( !flags ) { milton_die_gracefully(loc(TXT_fatal_selection_outline)); }
            }
            flags[i] = 1;
        }
    }
    free(keys);
    return flags;
}

static const u8*
sel_region_bridges(Selection* s, StrokeMask* mask)
{
    if ( !mask ) { return NULL; }
    if ( s->bridges_serial != mask->serial ) {
        free(s->bridges);
        s->bridges = sel_polygon_bridges(mask->points, mask->count);
        s->bridges_serial = mask->serial;
    }
    return s->bridges;
}

struct LassoGeometry
{
    v2l origin;
    Rect bounds;
    double minx, miny, maxx, maxy;
    const u8* bridges;  // Edges to ignore in boundary tests, or NULL.
};

static LassoGeometry
sel_lasso_geometry(DArray<v2l>* poly)
{
    LassoGeometry g = {};
    g.origin = poly->data[0];
    g.bounds.left = g.bounds.right = g.origin.x;
    g.bounds.top = g.bounds.bottom = g.origin.y;
    for ( i64 i = 1; i < poly->count; ++i ) {
        v2l p = poly->data[i];
        g.bounds.left = min(g.bounds.left, p.x);
        g.bounds.right = max(g.bounds.right, p.x);
        g.bounds.top = min(g.bounds.top, p.y);
        g.bounds.bottom = max(g.bounds.bottom, p.y);
    }
    g.minx = canvas_coordinate_difference(g.bounds.left, g.origin.x);
    g.miny = canvas_coordinate_difference(g.bounds.top, g.origin.y);
    g.maxx = canvas_coordinate_difference(g.bounds.right, g.origin.x);
    g.maxy = canvas_coordinate_difference(g.bounds.bottom, g.origin.y);
    return g;
}

static b32
sel_lasso_near_bounds(Rect bounds, Rect lasso)
{
    return !(bounds.right < lasso.left || bounds.left > lasso.right
             || bounds.bottom < lasso.top || bounds.top > lasso.bottom);
}

static b32
sel_lasso_local_point_safe(v2l point, v2l origin)
{
    // Keep interpolation well below double's unit-resolution limit.
    const double limit = (double)((i64)1 << 40);
    return fabs(canvas_coordinate_difference(point.x, origin.x)) <= limit
           && fabs(canvas_coordinate_difference(point.y, origin.y)) <= limit;
}

static b32
sel_lasso_precision_safe(Layer* layer, DArray<v2l>* poly, const LassoGeometry& g)
{
    for ( i64 i = 0; i < poly->count; ++i ) {
        if ( !sel_lasso_local_point_safe(poly->data[i], g.origin) ) { return false; }
    }
    for ( i64 i = 0; i < layer->strokes.count; ++i ) {
        Stroke* st = get(&layer->strokes, i);
        if ( !layer->shows(*st) || st->num_points <= 0 || !sel_lasso_near_bounds(st->bounding_rect, g.bounds) ) { continue; }
        if ( st->num_points == 1 ) {
            v2l p = st->points[0];
            if ( p.x >= g.bounds.left && p.x <= g.bounds.right
                 && p.y >= g.bounds.top && p.y <= g.bounds.bottom
                 && !sel_lasso_local_point_safe(p, g.origin) ) { return false; }
            continue;
        }
        for ( i32 p = 0; p + 1 < st->num_points; ++p ) {
            v2l a = st->points[p], b = st->points[p + 1];
            if ( max(a.x, b.x) < g.bounds.left || min(a.x, b.x) > g.bounds.right
                 || max(a.y, b.y) < g.bounds.top || min(a.y, b.y) > g.bounds.bottom ) { continue; }
            if ( !sel_lasso_local_point_safe(a, g.origin) || !sel_lasso_local_point_safe(b, g.origin) ) {
                return false;
            }
        }
    }
    return true;
}

static b32
point_in_poly(DArray<v2l>* poly, v2l origin, double x, double y)
{
    b32 inside = false;
    i64 n = poly->count;
    for ( i64 i = 0, j = n - 1; i < n; j = i++ ) {
        double xi = canvas_coordinate_difference(poly->data[i].x, origin.x);
        double yi = canvas_coordinate_difference(poly->data[i].y, origin.y);
        double xj = canvas_coordinate_difference(poly->data[j].x, origin.x);
        double yj = canvas_coordinate_difference(poly->data[j].y, origin.y);
        if ( ((yi > y) != (yj > y)) && (x < (xj - xi) * (y - yi) / (yj - yi) + xi) ) {
            inside = !inside;
        }
    }
    return inside;
}

static b32
sel_lasso_round_coordinate(i64 origin, double offset, i64* result)
{
    if ( !sel_add_local_coordinate(origin, offset, result) ) { return false; }
    if ( offset - floor(offset) == 0.5 && *result <= 0 ) {
        if ( *result == INT64_MIN ) { return false; }
        --*result;
    }
    return true;
}

static b32
segments_cross(double ax, double ay, double bx, double by,
               double cx, double cy, double dx, double dy)
{
    double d1 = (bx-ax)*(cy-ay) - (by-ay)*(cx-ax);
    double d2 = (bx-ax)*(dy-ay) - (by-ay)*(dx-ax);
    double d3 = (dx-cx)*(ay-cy) - (dy-cy)*(ax-cx);
    double d4 = (dx-cx)*(by-cy) - (dy-cy)*(bx-cx);
    return ((d1 > 0) != (d2 > 0)) && ((d3 > 0) != (d4 > 0));
}

// +1 when the stroke's pixels are already clipped inside region, -1 when clipped outside it, 0 when unknown.
static i32
sel_mask_side(StrokeMask* mask, StrokeMask* region)
{
    if ( !region ) { return 0; }
    for ( ; mask; mask = mask->parent ) {
        if ( sel_same_outline(mask,region) ) { return mask->inverted ? -1 : 1; }
    }
    return 0;
}

// +1 when the stroke's whole footprint (brush reach plus margin) is inside the polygon, -1 when it is
// entirely outside, 0 when it touches the edge.
static i32
sel_lasso_footprint_side(Stroke* st, DArray<v2l>* poly, const LassoGeometry& g, double margin)
{
    double reach = margin;
    for ( i32 i = 0; i < st->num_points; ++i ) { reach = max(reach, sel_radius_at(st, i, true) + margin); }
    double px = canvas_coordinate_difference(st->points[0].x, g.origin.x);
    double py = canvas_coordinate_difference(st->points[0].y, g.origin.y);
    b32 inside = point_in_poly(poly, g.origin, px, py);
    i32 nseg = st->num_points > 1 ? st->num_points - 1 : 1;
    for ( i32 i = 0; i < nseg; ++i ) {
        v2l pa = st->points[i], pb = st->points[st->num_points > 1 ? i + 1 : i];
        double ax = canvas_coordinate_difference(pa.x, g.origin.x), ay = canvas_coordinate_difference(pa.y, g.origin.y);
        double bx = canvas_coordinate_difference(pb.x, g.origin.x), by = canvas_coordinate_difference(pb.y, g.origin.y);
        double lox = min(ax, bx) - reach, hix = max(ax, bx) + reach;
        double loy = min(ay, by) - reach, hiy = max(ay, by) + reach;
        if ( hix < g.minx || lox > g.maxx || hiy < g.miny || loy > g.maxy ) { continue; }
        for ( i64 e = 0; e < poly->count; ++e ) {
            if ( g.bridges && g.bridges[e] ) { continue; }
            v2l c = poly->data[e], d = poly->data[(e + 1) % poly->count];
            double cx = canvas_coordinate_difference(c.x, g.origin.x), cy = canvas_coordinate_difference(c.y, g.origin.y);
            double dx = canvas_coordinate_difference(d.x, g.origin.x), dy = canvas_coordinate_difference(d.y, g.origin.y);
            if ( max(cx, dx) < lox || min(cx, dx) > hix || max(cy, dy) < loy || min(cy, dy) > hiy ) { continue; }
            if ( segments_cross(ax, ay, bx, by, cx, cy, dx, dy)
                 || sel_dist_to_seg(ax, ay, cx, cy, dx, dy) < reach
                 || sel_dist_to_seg(bx, by, cx, cy, dx, dy) < reach
                 || sel_dist_to_seg(cx, cy, ax, ay, bx, by) < reach
                 || sel_dist_to_seg(dx, dy, ax, ay, bx, by) < reach ) {
                return 0;
            }
        }
    }
    // No part of the centerline comes within reach of the edge, so the whole stroke is on one side.
    return inside ? 1 : -1;
}

// Splits every stroke of the layer at the lasso boundary and returns the new indices of the pieces inside.
// With a selection region, a stroke whose footprint crosses the edge becomes two copies clipped exactly to
// the inside and the outside of the region. Without one, or when a clip chain is too deep, the centerline is
// split instead. The split is recorded as one undoable CUT op. Caller frees the result.
static i32*
sel_lasso_split(Milton* milton, Layer* l, i32* out_n, const LassoGeometry& g, bool preview=false)
{
    Selection* s = milton->selection;
    DArray<v2l>* poly = &s->lasso;
    i64 count = l->strokes.count;
    i32* picked = (i32*)malloc(sizeof(i32) * (size_t)(count > 0 ? count : 1));
    i32 npicked = 0, cap_picked = (i32)(count > 0 ? count : 1);
    // Antialiasing reaches about a pixel beyond the brush radius.
    double margin = 2.0 * (double)max(milton->view ? milton->view->scale : (i64)1, (i64)1);
    // At the depth limit the legacy centerline split can produce more
    // than two pieces, so use its ordinary eager path for that selection.
    if (preview) for (i64 i=0;i<count;++i) {
        auto* mask=get(&l->strokes,i)->mask;
        if (mask && mask->depth>=STROKE_MASK_MAX_DEPTH) { preview=false; break; }
    }
    struct ChainKey { StrokeMask* parent; b32 inverted; StrokeMask* mask; };
    DArray<ChainKey> chains = {};
    auto chained = [&](StrokeMask* parent, b32 inverted) -> StrokeMask* {
        if ( !parent && !inverted ) { return s->region; }
        for ( i64 c = 0; c < chains.count; ++c ) {
            if ( chains.data[c].parent == parent && chains.data[c].inverted == inverted ) { return chains.data[c].mask; }
        }
        StrokeMask* mask = stroke_mask_chain(s->region, inverted, parent);
        if ( mask ) {
            push(preview ? &s->pending_masks : &milton->canvas->masks, mask);
            push(&chains, ChainKey{ parent, inverted, mask });
        }
        return mask;
    };
    SelOpItem* old_items = NULL; i32 n_old = 0, cap_old = 0;
    SelOpItem* new_items = NULL; i32 n_new = 0, cap_new = 0;
    CutPoints cur = {};
    CutPiece* pieces = NULL; b32* piece_in = NULL; i32 n_pieces = 0, cap_pieces = 0;
    double* ts = NULL; i32 ts_cap = 0;
    i64 new_index = 0;
    i32 original_stroke_id_count = milton->canvas->stroke_id_count;
    b32 invalid = false;

    for ( i64 si = 0; si < count; ++si ) {
        Stroke* st = get(&l->strokes, si);
        n_pieces = 0;
        cur.n = 0;
        // Pad by the antialiasing margin and a rectangle tip's corners, which the bounding box omits.
        if ( !l->shows(*st) || st->num_points <= 0 ) { ++new_index; continue; }
        const Brush& bb = st->brush;
        double tip = bb.shape == BrushShape_RECTANGLE ? sqrt(1.0 + (double)bb.shape_aspect * (double)bb.shape_aspect) : 1.0;
        i64 pad = (i64)ceil(margin + (double)bb.radius * (tip - 1.0)) + 1;
        b32 in_bounds = sel_lasso_near_bounds(rect_enlarge(st->bounding_rect, pad), g.bounds);
        if ( !in_bounds ) { ++new_index; continue; }
        i32 side = sel_mask_side(st->mask, s->region);
        if ( side == 0 ) { side = sel_lasso_footprint_side(st, poly, g, margin); }
        if (side>=0 && s->region && (st->mask || side==0)
            && !sel_fine_mask(milton->canvas->infinite,st->mask)) {
            Rect inside=sel_paint_box(st);
            if (!sel_clip_area(inside,st->mask,s->region)) side=-1;
            else if (!side && st->mask) {
                // Only skip a cut if the existing masks alone guarantee
                // containment, including antialiasing at other zooms.
                Rect outside=mask_unbounded_rect();
                if (!sel_clip_area(outside,st->mask,s->region,true)) side=1;
            }
        }
        if ( side != 0 ) {
            if ( side > 0 ) {
                if ( npicked == cap_picked ) { cap_picked *= 2; picked = (i32*)realloc(picked, sizeof(i32) * (size_t)cap_picked); }
                picked[npicked++] = (i32)new_index;
            }
            ++new_index;
            continue;
        }
        StrokeMask* inside_mask = s->region ? chained(st->mask, false) : NULL;
        StrokeMask* outside_mask = s->region ? chained(st->mask, true) : NULL;
        if ( inside_mask && outside_mask ) {
            if ( n_old == cap_old ) {
                cap_old = cap_old ? cap_old * 2 : 16;
                old_items = (SelOpItem*)realloc(old_items, sizeof(SelOpItem) * (size_t)cap_old);
            }
            old_items[n_old] = {};
            old_items[n_old].index = (i32)si;
            ++n_old;
            for ( i32 half = 0; half < 2; ++half ) {
                if ( n_new == cap_new ) {
                    cap_new = cap_new ? cap_new * 2 : 16;
                    new_items = (SelOpItem*)realloc(new_items, sizeof(SelOpItem) * (size_t)cap_new);
                }
                new_items[n_new] = {};
                new_items[n_new].index = (i32)new_index;
                auto* mask=half ? inside_mask : outside_mask;
                if (preview) new_items[n_new].stroke.mask=mask;
                else new_items[n_new].stroke=sel_copy_clipped(milton,st,mask);
                ++n_new;
                if ( half ) {
                    if ( npicked == cap_picked ) { cap_picked *= 2; picked = (i32*)realloc(picked, sizeof(i32) * (size_t)cap_picked); }
                    picked[npicked++] = (i32)new_index;
                }
                ++new_index;
            }
            continue;
        }

        b32 cur_in = false;
        b32 touched = false;
        b32 any_in = false;
        auto break_piece = [&]() {
            if ( cur.n == 0 ) { return; }
            if ( cur.n >= 2 || st->num_points == 1 ) {
                if ( n_pieces == cap_pieces ) {
                    cap_pieces = cap_pieces ? cap_pieces * 2 : 8;
                    pieces = (CutPiece*)realloc(pieces, sizeof(CutPiece) * (size_t)cap_pieces);
                    piece_in = (b32*)realloc(piece_in, sizeof(b32) * (size_t)cap_pieces);
                }
                CutPiece pc;
                pc.n = cur.n;
                pc.p = (v2l*)malloc(sizeof(v2l) * (size_t)cur.n);
                pc.q = (f32*)malloc(sizeof(f32) * (size_t)cur.n);
                pc.angle = NULL;
                memcpy(pc.p, cur.p, sizeof(v2l) * (size_t)cur.n);
                memcpy(pc.q, cur.q, sizeof(f32) * (size_t)cur.n);
                if ( st->angles ) {
                    pc.angle = (f32*)malloc(sizeof(f32) * (size_t)cur.n);
                    if ( !pc.angle ) { milton_die_gracefully(loc(TXT_fatal_lasso_angles)); }
                    memcpy(pc.angle, cur.angle, sizeof(f32) * (size_t)cur.n);
                }
                piece_in[n_pieces] = cur_in;
                pieces[n_pieces++] = pc;
            }
            cur.n = 0;
        };

        if ( st->num_points == 1 ) {
            b32 in = point_in_poly(poly, g.origin,
                                   canvas_coordinate_difference(st->points[0].x, g.origin.x),
                                   canvas_coordinate_difference(st->points[0].y, g.origin.y));
            if ( in ) {
                if ( npicked == cap_picked ) { cap_picked *= 2; picked = (i32*)realloc(picked, sizeof(i32) * (size_t)cap_picked); }
                picked[npicked++] = (i32)new_index;
            }
            ++new_index;
            continue;
        }

        for ( i32 i = 0; i + 1 < st->num_points; ++i ) {
            double Ax = canvas_coordinate_difference(st->points[i].x, g.origin.x);
            double Ay = canvas_coordinate_difference(st->points[i].y, g.origin.y);
            double Bx = canvas_coordinate_difference(st->points[i + 1].x, g.origin.x);
            double By = canvas_coordinate_difference(st->points[i + 1].y, g.origin.y);
            double Dx = Bx - Ax, Dy = By - Ay;
            double segment_extent = max(fabs(Dx), fabs(Dy));
            // A fixed parameter tolerance would discard small pieces of long segments.
            double t_epsilon = segment_extent > 0 ? min(1e-9, 0.25 / segment_extent) : 1e-9;
            f32 qa = st->pressures[i], qb = st->pressures[i + 1];

            i32 nts = 0;
            b32 seg_near = !(max(Ax, Bx) < g.minx || min(Ax, Bx) > g.maxx || max(Ay, By) < g.miny || min(Ay, By) > g.maxy);
            if ( (nts + 2) > ts_cap ) { ts_cap = ts_cap ? ts_cap * 2 : 64; ts = (double*)realloc(ts, sizeof(double) * (size_t)ts_cap); }
            ts[nts++] = 0.0;
            if ( seg_near ) {
                for ( i64 e = 0; e < poly->count; ++e ) {
                    if ( g.bridges && g.bridges[e] ) { continue; }
                    v2l c = poly->data[e];
                    v2l dd = poly->data[(e + 1) % poly->count];
                    double Cx = canvas_coordinate_difference(c.x, g.origin.x);
                    double Cy = canvas_coordinate_difference(c.y, g.origin.y);
                    double Sx = canvas_coordinate_difference(dd.x, c.x);
                    double Sy = canvas_coordinate_difference(dd.y, c.y);
                    double denom = Dx * Sy - Dy * Sx;
                    if ( fabs(denom) < 1e-12 ) { continue; }
                    double t = ((Cx - Ax) * Sy - (Cy - Ay) * Sx) / denom;
                    double u = ((Cx - Ax) * Dy - (Cy - Ay) * Dx) / denom;
                    if ( t > t_epsilon && t < 1.0 - t_epsilon && u >= 0.0 && u <= 1.0 ) {
                        if ( (nts + 2) > ts_cap ) { ts_cap *= 2; ts = (double*)realloc(ts, sizeof(double) * (size_t)ts_cap); }
                        ts[nts++] = t;
                    }
                }
            }
            ts[nts++] = 1.0;
            for ( i32 a = 1; a < nts; ++a ) {  // Insertion sort.
                double v = ts[a]; i32 b = a - 1;
                while ( b >= 0 && ts[b] > v ) { ts[b + 1] = ts[b]; --b; }
                ts[b + 1] = v;
            }

            for ( i32 a = 0; a + 1 < nts; ++a ) {
                double t0 = ts[a], t1 = ts[a + 1];
                if ( t1 - t0 < t_epsilon ) { continue; }
                b32 in = false;
                if ( seg_near ) {
                    double tm = (t0 + t1) * 0.5;
                    in = point_in_poly(poly, g.origin, Ax + Dx * tm, Ay + Dy * tm);
                }
                v2l p0 = st->points[i], p1 = st->points[i + 1];
                if ( (t0 > 0.0 && (!sel_lasso_round_coordinate(g.origin.x, Ax + Dx * t0, &p0.x)
                                   || !sel_lasso_round_coordinate(g.origin.y, Ay + Dy * t0, &p0.y)))
                     || (t1 < 1.0 && (!sel_lasso_round_coordinate(g.origin.x, Ax + Dx * t1, &p1.x)
                                      || !sel_lasso_round_coordinate(g.origin.y, Ay + Dy * t1, &p1.y))) ) {
                    invalid = true;
                    break;
                }
                f32 q0 = qa + (qb - qa) * (f32)t0, q1 = qa + (qb - qa) * (f32)t1;
                if ( cur.n > 0 && in != cur_in ) { break_piece(); touched = true; }
                if ( cur.n == 0 ) {
                    cur_in = in;
                    cut_points_push(&cur, p0, q0, sel_angle_at(st, i, (f32)t0));
                }
                cut_points_push(&cur, p1, q1, sel_angle_at(st, i, (f32)t1));
                if ( in ) { any_in = true; }
            }
            if ( invalid ) { break; }
        }
        if ( invalid ) {
            for ( i32 pi = 0; pi < n_pieces; ++pi ) { free(pieces[pi].p); free(pieces[pi].q); free(pieces[pi].angle); }
            break;
        }
        break_piece();

        if ( n_pieces <= 1 && !touched ) {
            if ( any_in ) {
                if ( npicked == cap_picked ) { cap_picked *= 2; picked = (i32*)realloc(picked, sizeof(i32) * (size_t)cap_picked); }
                picked[npicked++] = (i32)new_index;
            }
            for ( i32 pi = 0; pi < n_pieces; ++pi ) { free(pieces[pi].p); free(pieces[pi].q); free(pieces[pi].angle); }
            ++new_index;
            continue;
        }

        if ( n_old == cap_old ) {
            cap_old = cap_old ? cap_old * 2 : 16;
            old_items = (SelOpItem*)realloc(old_items, sizeof(SelOpItem) * (size_t)cap_old);
        }
        old_items[n_old] = {};
        old_items[n_old].index = (i32)si;
        ++n_old;

        for ( i32 pi = 0; pi < n_pieces; ++pi ) {
            Stroke ns_ = *st;
            ns_.num_points = pieces[pi].n;
            ns_.points = arena_alloc_array(&milton->canvas->arena, pieces[pi].n, v2l);
            ns_.pressures = arena_alloc_array(&milton->canvas->arena, pieces[pi].n, f32);
            memcpy(ns_.points, pieces[pi].p, sizeof(v2l) * (size_t)pieces[pi].n);
            memcpy(ns_.pressures, pieces[pi].q, sizeof(f32) * (size_t)pieces[pi].n);
            if ( st->angles ) {
                ns_.angles = arena_alloc_array(&milton->canvas->arena, pieces[pi].n, f32);
                memcpy(ns_.angles, pieces[pi].angle, sizeof(f32) * (size_t)pieces[pi].n);
            }
            ns_.render_handle = 0;
            ns_.id = milton->canvas->stroke_id_count++;
            ns_.bounding_rect = bounding_box_for_stroke(&ns_);
            free(pieces[pi].p);
            free(pieces[pi].q);
            free(pieces[pi].angle);

            if ( n_new == cap_new ) {
                cap_new = cap_new ? cap_new * 2 : 16;
                new_items = (SelOpItem*)realloc(new_items, sizeof(SelOpItem) * (size_t)cap_new);
            }
            new_items[n_new] = {};
            new_items[n_new].index = (i32)new_index;
            new_items[n_new].stroke = ns_;
            ++n_new;
            if ( piece_in[pi] ) {
                if ( npicked == cap_picked ) { cap_picked *= 2; picked = (i32*)realloc(picked, sizeof(i32) * (size_t)cap_picked); }
                picked[npicked++] = (i32)new_index;
            }
            ++new_index;
        }
    }

    free(cur.p);
    free(cur.q);
    free(cur.angle);
    free(pieces);
    free(piece_in);
    free(ts);
    release(&chains);

    if ( invalid ) {
        milton->canvas->stroke_id_count = original_stroke_id_count;
        free(old_items);
        free(new_items);
        free(picked);
        *out_n = -1;
        return NULL;
    } else if ( n_old == 0 ) {
        free(old_items);
        free(new_items);
    } else {
        SelOp op = {};
        op.kind = SelOp_CUT;
        op.layer_id = l->id;
        op.n = n_old;
        op.items = old_items;
        op.n2 = n_new;
        op.items2 = new_items;
        if (preview) {
            s->pending_cut=op;
            // The selection refers to original indices until the first edit.
            i32 cut=0;
            for (i32 i=0;i<npicked;++i) {
                while (cut<n_old && op.items2[2*cut+1].index<=picked[i]) ++cut;
                picked[i]-=cut;
            }
            *out_n=npicked;
            return picked;
        }
        list_remove(milton, l, op.items, op.n);
        list_insert(l, op.items2, op.n2);
        sel_push_op(milton, op);
        milton->render_settings.do_full_redraw = true;
    }
    *out_n = npicked;
    return picked;
}

static void
sel_pick_from_lasso(Milton* milton,bool preview=false)
{
    Selection* s = milton->selection;
    sel_deselect(milton);

    Layer* l = milton->canvas->working_layer;
    if ( !l || !(l->flags & LayerFlags_VISIBLE) || s->lasso.count < 3 ) { return; }

    LassoGeometry g = sel_lasso_geometry(&s->lasso);
    g.bridges = s->lasso_bridges;
    if ( !sel_lasso_precision_safe(l, &s->lasso, g) ) {
        s->toast_n = -2;
        s->toast_until = SDL_GetTicks() + 3000;
        return;
    }

    i64 cnt = l->strokes.count;
    i32* picked = NULL;
    i32 npicked = 0;
    if ( !milton->settings->lasso_whole ) {
        picked = sel_lasso_split(milton, l, &npicked, g,preview && s->region);
        if ( npicked < 0 ) {
            s->toast_n = -2;
            s->toast_until = SDL_GetTicks() + 3000;
            return;
        }
        cnt = 0;
    } else {
        picked = (i32*)calloc((size_t)(cnt > 0 ? cnt : 1), sizeof(i32));
    }
    for ( i64 si = 0; si < cnt; ++si ) {
        Stroke* st = get(&l->strokes, si);
        if ( !l->shows(*st) || st->num_points <= 0 ) { continue; }
        if ( !sel_lasso_near_bounds(st->bounding_rect, g.bounds) ) {
            continue;
        }
        i32 side = sel_mask_side(st->mask, s->region);
        if ( side < 0 ) { continue; }
        b32 hit = side > 0;
        // A fill's capsule extends past what it paints, so its area outline is tested instead.
        const b32 fill = (st->flags & StrokeFlag_FILL) != 0;
        for ( i32 p = 0; p < st->num_points && !hit && !fill; ++p ) {
            v2l point = st->points[p];
            if ( point.x < g.bounds.left || point.x > g.bounds.right
                 || point.y < g.bounds.top || point.y > g.bounds.bottom ) { continue; }
            double x = canvas_coordinate_difference(point.x, g.origin.x);
            double y = canvas_coordinate_difference(point.y, g.origin.y);
            hit = point_in_poly(&s->lasso, g.origin, x, y);
        }
        for ( i32 p = 0; p + 1 < st->num_points && !hit && !fill; ++p ) {
            v2l a = st->points[p], b = st->points[p + 1];
            if ( max(a.x, b.x) < g.bounds.left || min(a.x, b.x) > g.bounds.right
                 || max(a.y, b.y) < g.bounds.top || min(a.y, b.y) > g.bounds.bottom ) {
                continue;
            }
            double ax = canvas_coordinate_difference(a.x, g.origin.x);
            double ay = canvas_coordinate_difference(a.y, g.origin.y);
            double bx = canvas_coordinate_difference(b.x, g.origin.x);
            double by = canvas_coordinate_difference(b.y, g.origin.y);
            for ( i64 e = 0; e < s->lasso.count && !hit; ++e ) {
                if ( g.bridges && g.bridges[e] ) { continue; }
                v2l c = s->lasso.data[e];
                v2l d = s->lasso.data[(e + 1) % s->lasso.count];
                hit = segments_cross(ax, ay, bx, by,
                                     canvas_coordinate_difference(c.x, g.origin.x),
                                     canvas_coordinate_difference(c.y, g.origin.y),
                                     canvas_coordinate_difference(d.x, g.origin.x),
                                     canvas_coordinate_difference(d.y, g.origin.y));
            }
        }
        if ( fill && !hit ) {
            StrokeMask* root = sel_mask_root(st->mask);
            for ( i32 p = 0; root && p < root->count && !hit; ++p ) {
                v2l point = root->points[p];
                hit = point_in_poly(&s->lasso, g.origin, canvas_coordinate_difference(point.x, g.origin.x),
                                    canvas_coordinate_difference(point.y, g.origin.y))
                      && sel_mask_contains(st->mask, point);
            }
            for ( i64 e = 0; e < s->lasso.count && !hit; ++e ) {
                hit = sel_mask_contains(st->mask, s->lasso.data[e]);
            }
        }
        if (fill && !hit && sel_fine_mask(milton->canvas->infinite,st->mask)) {
            v2l p=st->points[0];
            hit=point_in_poly(&s->lasso,g.origin,canvas_coordinate_difference(p.x,g.origin.x),
                              canvas_coordinate_difference(p.y,g.origin.y));
        }
        if (hit && st->mask && s->region && !sel_fine_mask(milton->canvas->infinite,st->mask)) {
            Rect visible=sel_paint_box(st);
            hit=sel_clip_area(visible,st->mask,s->region);
        }
        if ( hit ) { picked[npicked++] = (i32)si; }
    }

    if ( npicked > 0 ) {
        s->active = true;
        s->layer_id = l->id;
        s->n = npicked;
        s->items = (SelItem*)calloc((size_t)npicked, sizeof(SelItem));
        for ( i32 i = 0; i < npicked; ++i ) {
            s->items[i].index = picked[i];
        }
        sel_snapshot(milton);
    }
    free(picked);
}

