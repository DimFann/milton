// ---- Adding to and removing from the selection area

struct SelBoolVert { double x, y; v2l exact; b32 crossing; };
struct SelBoolSeg { i32 v0, v1; };
struct SelBoolCross { i64 seg; double t; i32 v; };

static int
sel_compare_bool_cross(const void* l, const void* r)
{
    const SelBoolCross* a = (const SelBoolCross*)l;
    const SelBoolCross* b = (const SelBoolCross*)r;
    if ( a->seg != b->seg ) { return a->seg < b->seg ? -1 : 1; }
    if ( a->t != b->t ) { return a->t < b->t ? -1 : 1; }
    return 0;
}

// The outline's undirected edges, with coincident pairs cancelled as they are in the even-odd fill.
static void
sel_bool_edges(const v2l* points, i64 n, DArray<SelEdgeKey>* out)
{
    reset(out);
    for ( i64 i = 0; i < n; ++i ) {
        v2l p = points[i], q = points[(i + 1) % n];
        if ( p == q ) { continue; }
        if ( sel_compare_v2l(q, p) < 0 ) { v2l t = p; p = q; q = t; }
        push(out, SelEdgeKey{ p, q });
    }
    if ( out->count == 0 ) { return; }
    qsort(out->data, (size_t)out->count, sizeof(SelEdgeKey), sel_compare_edge_keys);
    i64 kept = 0;
    for ( i64 i = 0; i < out->count; ) {
        i64 j = i;
        while ( j < out->count && sel_compare_edge_keys(&out->data[i], &out->data[j]) == 0 ) { ++j; }
        if ( (j - i) & 1 ) { out->data[kept++] = out->data[i]; }
        i = j;
    }
    out->count = kept;
}

static double
sel_bool_orient(const SelBoolVert& p, const SelBoolVert& q, const SelBoolVert& r)
{
    return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
}

static b32
sel_bool_inside(const SelBoolVert* verts, const SelBoolSeg* segs, i64 n, double x, double y)
{
    b32 inside = false;
    for ( i64 i = 0; i < n; ++i ) {
        const SelBoolVert& p = verts[segs[i].v0];
        const SelBoolVert& q = verts[segs[i].v1];
        if ( (p.y > y) != (q.y > y) && x < p.x + (y - p.y) * (q.x - p.x) / (q.y - p.y) ) { inside = !inside; }
    }
    return inside;
}

// One attempt at combining edge sets ea (the area) and eb (the lasso, offset by a tiny perturbation so that
// no vertex lies exactly on the other outline). Each lasso and area edge is split where they cross; a piece
// is kept when it separates selected from unselected space. Returns 1 on success, 0 when rounding made the
// arrangement inconsistent (retry with another perturbation) and -1 when the result is unrepresentable.
static i32
sel_bool_try(const SelEdgeKey* ea, i64 na, const SelEdgeKey* eb, i64 nb, v2l o, b32 subtract,
             double ex, double ey, DArray<v2l>* out)
{
    DArray<SelBoolVert> verts = {};
    SelBoolSeg* sa = (SelBoolSeg*)malloc(sizeof(SelBoolSeg) * (size_t)max(na, (i64)1));
    SelBoolSeg* sb = (SelBoolSeg*)malloc(sizeof(SelBoolSeg) * (size_t)max(nb, (i64)1));
    v2l* ends = (v2l*)malloc(sizeof(v2l) * (size_t)(2 * max(na, nb) + 1));
    if ( !sa || !sb || !ends ) { milton_die_gracefully(loc(TXT_fatal_selection_area)); }
    auto add_vertices = [&](const SelEdgeKey* e, i64 n, double px, double py, SelBoolSeg* segs) {
        for ( i64 i = 0; i < n; ++i ) { ends[2 * i] = e[i].p; ends[2 * i + 1] = e[i].q; }
        qsort(ends, (size_t)(2 * n), sizeof(v2l), sel_compare_v2l_qsort);
        i64 unique = 0;
        for ( i64 i = 0; i < 2 * n; ++i ) {
            if ( unique == 0 || !(ends[unique - 1] == ends[i]) ) { ends[unique++] = ends[i]; }
        }
        i32 base = (i32)verts.count;
        for ( i64 i = 0; i < unique; ++i ) {
            push(&verts, SelBoolVert{ canvas_coordinate_difference(ends[i].x, o.x) + px,
                                      canvas_coordinate_difference(ends[i].y, o.y) + py, ends[i], false });
        }
        for ( i64 i = 0; i < n; ++i ) {
            const v2l* p = (const v2l*)bsearch(&e[i].p, ends, (size_t)unique, sizeof(v2l), sel_compare_v2l_qsort);
            const v2l* q = (const v2l*)bsearch(&e[i].q, ends, (size_t)unique, sizeof(v2l), sel_compare_v2l_qsort);
            segs[i].v0 = base + (i32)(p - ends);
            segs[i].v1 = base + (i32)(q - ends);
        }
    };
    add_vertices(ea, na, 0, 0, sa);
    i64 nva = verts.count;
    add_vertices(eb, nb, ex, ey, sb);
    i64 nv = verts.count;
    free(ends);

    DArray<SelBoolCross> xa = {}, xb = {};
    for ( i64 i = 0; i < na; ++i ) {
        SelBoolVert a0 = verts.data[sa[i].v0], a1 = verts.data[sa[i].v1];
        double alx = min(a0.x, a1.x), ahx = max(a0.x, a1.x), aly = min(a0.y, a1.y), ahy = max(a0.y, a1.y);
        for ( i64 j = 0; j < nb; ++j ) {
            const SelBoolVert& b0 = verts.data[sb[j].v0];
            const SelBoolVert& b1 = verts.data[sb[j].v1];
            if ( max(b0.x, b1.x) < alx || min(b0.x, b1.x) > ahx || max(b0.y, b1.y) < aly || min(b0.y, b1.y) > ahy ) { continue; }
            double d1 = sel_bool_orient(b0, b1, a0), d2 = sel_bool_orient(b0, b1, a1);
            if ( (d1 > 0) == (d2 > 0) ) { continue; }
            double d3 = sel_bool_orient(a0, a1, b0), d4 = sel_bool_orient(a0, a1, b1);
            if ( (d3 > 0) == (d4 > 0) ) { continue; }
            double ta = d1 / (d1 - d2), tb = d3 / (d3 - d4);
            i32 id = (i32)verts.count;
            push(&verts, SelBoolVert{ a0.x + (a1.x - a0.x) * ta, a0.y + (a1.y - a0.y) * ta, {}, true });
            push(&xa, SelBoolCross{ i, ta, id });
            push(&xb, SelBoolCross{ j, tb, id });
        }
    }
    if ( xa.count > 0 ) {
        qsort(xa.data, (size_t)xa.count, sizeof(SelBoolCross), sel_compare_bool_cross);
        qsort(xb.data, (size_t)xb.count, sizeof(SelBoolCross), sel_compare_bool_cross);
    }

    // Whether each original vertex lies inside the other outline.
    u8* in_other = (u8*)calloc((size_t)max(nv, (i64)1), 1);
    if ( !in_other ) { milton_die_gracefully(loc(TXT_fatal_selection_area)); }
    double box[2][4] = { { DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX }, { DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX } };
    for ( i64 v = 0; v < nv; ++v ) {
        double* b = box[v < nva ? 0 : 1];
        b[0] = min(b[0], verts.data[v].x); b[1] = min(b[1], verts.data[v].y);
        b[2] = max(b[2], verts.data[v].x); b[3] = max(b[3], verts.data[v].y);
    }
    for ( i64 v = 0; v < nv; ++v ) {
        const double* b = box[v < nva ? 1 : 0];
        double x = verts.data[v].x, y = verts.data[v].y;
        if ( x < b[0] || y < b[1] || x > b[2] || y > b[3] ) { continue; }
        in_other[v] = v < nva ? (u8)sel_bool_inside(verts.data, sb, nb, x, y)
                              : (u8)sel_bool_inside(verts.data, sa, na, x, y);
    }

    DArray<SelBoolSeg> kept = {};
    // Walk each edge from its start, flipping inside/outside at every crossing. Disagreeing with the far
    // end's own test means rounding broke the arrangement.
    auto emit = [&](const SelBoolSeg* segs, i64 n, DArray<SelBoolCross>* xs, b32 from_lasso) -> b32 {
        i64 k = 0;
        for ( i64 i = 0; i < n; ++i ) {
            i32 cur = segs[i].v0;
            b32 in = in_other[cur];
            auto keep = [&](i32 v0, i32 v1, b32 inside) {
                b32 boundary = from_lasso && subtract ? inside : !inside;
                if ( boundary ) { push(&kept, SelBoolSeg{ v0, v1 }); }
            };
            for ( ; k < xs->count && xs->data[k].seg == i; ++k ) {
                keep(cur, xs->data[k].v, in);
                cur = xs->data[k].v;
                in = !in;
            }
            if ( in != (b32)in_other[segs[i].v1] ) { return false; }
            keep(cur, segs[i].v1, in);
        }
        return true;
    };
    i32 result = emit(sa, na, &xa, false) && emit(sb, nb, &xb, true) ? 1 : 0;
    free(in_other);
    free(sa);
    free(sb);
    release(&xa);
    release(&xb);

    // Chain the kept edges into closed outlines. Every vertex has even degree when the arrangement is sound.
    i64 nk = kept.count;
    i64 nvt = verts.count;
    i32* offsets = (i32*)calloc((size_t)(nvt + 1), sizeof(i32));
    i32* adjacency = (i32*)malloc(sizeof(i32) * (size_t)max(2 * nk, (i64)1));
    u8* used = (u8*)calloc((size_t)max(nk, (i64)1), 1);
    if ( !offsets || !adjacency || !used ) { milton_die_gracefully(loc(TXT_fatal_selection_area)); }
    if ( result > 0 ) {
        for ( i64 e = 0; e < nk; ++e ) { ++offsets[kept.data[e].v0 + 1]; ++offsets[kept.data[e].v1 + 1]; }
        for ( i64 v = 0; v < nvt && result > 0; ++v ) {
            if ( offsets[v + 1] & 1 ) { result = 0; }
            offsets[v + 1] += offsets[v];
        }
    }
    DArray<v2l> contours = {};
    DArray<i64> starts = {};
    if ( result > 0 ) {
        i32* fill = (i32*)malloc(sizeof(i32) * (size_t)nvt);
        if ( !fill ) { milton_die_gracefully(loc(TXT_fatal_selection_area)); }
        memcpy(fill, offsets, sizeof(i32) * (size_t)nvt);
        for ( i64 e = 0; e < nk; ++e ) {
            adjacency[fill[kept.data[e].v0]++] = (i32)e;
            adjacency[fill[kept.data[e].v1]++] = (i32)e;
        }
        memcpy(fill, offsets, sizeof(i32) * (size_t)nvt);  // Reused as each vertex's next unvisited edge.
        auto point_of = [&](i32 v, v2l* p) -> b32 {
            const SelBoolVert& vert = verts.data[v];
            if ( !vert.crossing ) { *p = vert.exact; return true; }
            return sel_add_local_coordinate(o.x, vert.x, &p->x) && sel_add_local_coordinate(o.y, vert.y, &p->y);
        };
        for ( i64 e0 = 0; e0 < nk && result > 0; ++e0 ) {
            if ( used[e0] ) { continue; }
            used[e0] = 1;
            i32 start = kept.data[e0].v0;
            i32 cur = kept.data[e0].v1;
            i64 first = contours.count;
            v2l p;
            if ( !point_of(start, &p) ) { result = -1; break; }
            push(&contours, p);
            while ( cur != start ) {
                if ( !point_of(cur, &p) ) { result = -1; break; }
                // Coincident edges can become a zero-width out-and-back path
                // after rounding, notably when subtracting the viewport itself.
                if ( contours.count - first >= 2 && contours.data[contours.count - 2] == p ) {
                    --contours.count;
                } else if ( !(contours.data[contours.count - 1] == p) ) { push(&contours, p); }
                i32 next = -1;
                while ( fill[cur] < offsets[cur + 1] ) {
                    i32 e = adjacency[fill[cur]++];
                    if ( !used[e] ) { next = e; break; }
                }
                if ( next < 0 ) { result = 0; break; }
                used[next] = 1;
                cur = kept.data[next].v0 == cur ? kept.data[next].v1 : kept.data[next].v0;
            }
            if ( result <= 0 ) { break; }
            while ( contours.count - first > 1 && contours.data[contours.count - 1] == contours.data[first] ) { --contours.count; }
            i64 begin = first;
            while ( contours.count - begin >= 3 && contours.data[begin + 1] == contours.data[contours.count - 1] ) {
                ++begin;
                --contours.count;
            }
            if ( begin != first ) {
                memmove(contours.data + first, contours.data + begin, (contours.count - begin) * sizeof(v2l));
                contours.count -= begin - first;
            }
            if ( contours.count - first < 3 ) { contours.count = first; continue; }
            push(&starts, first);
        }
        free(fill);
    }
    free(offsets);
    free(adjacency);
    free(used);
    release(&kept);
    release(&verts);

    // Join the outlines into one even-odd polygon: each extra outline hangs off the first one's start by a
    // bridge traversed out and back.
    reset(out);
    if ( result > 0 ) {
        for ( i64 c = 0; c < starts.count; ++c ) {
            i64 begin = starts.data[c];
            i64 end = c + 1 < starts.count ? starts.data[c + 1] : contours.count;
            for ( i64 i = begin; i < end; ++i ) { push(out, contours.data[i]); }
            if ( starts.count > 1 ) {
                push(out, contours.data[begin]);
                if ( c > 0 && c + 1 < starts.count ) { push(out, contours.data[0]); }
            }
        }
        if ( out->count > (i64)(INT32_MAX / 2) ) { result = -1; }
    }
    release(&contours);
    release(&starts);
    return result;
}

// Replaces out with the union of the area and the lasso, or with the area minus the lasso. Both outlines use
// the even-odd rule. An empty result means nothing remains selected. Fails when precision limits are exceeded.
static b32
sel_region_combine(const v2l* area, i64 na, const v2l* lasso, i64 nl, b32 subtract, DArray<v2l>* out)
{
    reset(out);
    if ( na < 3 ) { return false; }
    v2l o = area[0];
    for ( i64 i = 0; i < na; ++i ) { if ( !sel_lasso_local_point_safe(area[i], o) ) { return false; } }
    for ( i64 i = 0; i < nl; ++i ) { if ( !sel_lasso_local_point_safe(lasso[i], o) ) { return false; } }
    DArray<SelEdgeKey> ea = {}, eb = {};
    sel_bool_edges(area, na, &ea);
    sel_bool_edges(lasso, nl, &eb);
    static const double offsets[][2] = { { 0.0137, 0.0291 }, { -0.0213, 0.0119 }, { 0.0371, -0.0257 } };
    i32 result = 0;
    for ( i32 a = 0; a < 3 && result == 0; ++a ) {
        result = sel_bool_try(ea.data, ea.count, eb.data, eb.count, o, subtract, offsets[a][0], offsets[a][1], out);
    }
    release(&ea);
    release(&eb);
    if ( result <= 0 ) { reset(out); }
    return result > 0;
}

// Subtract in canvas coordinates so the boundary stays fixed when the user
// pans, zooms, flips or rotates the view after inverting.
static void
sel_invert_region(Milton* milton)
{
    Selection* s = milton->selection;
    StrokeMask* before = s->region;
    CanvasView* view = milton->view;
    v2i size = view->screen_size;
    if ( !before || size.w <= 0 || size.h <= 0 ) { return; }
    v2l corners[] = {{0, 0}, {size.w, 0}, {size.w, size.h}, {0, size.h}};
    for ( v2l& p : corners ) {
        if ( !try_raster_to_canvas_with_scale(view, p, view->scale, &p) ) {
            selection_warn_navigation_coordinate_limit(milton);
            return;
        }
    }
    DArray<v2l> result = {};
    if ( sel_region_combine(corners, 4, before->points, before->count, true, &result) ) {
        StrokeMask* mask = result.count >= 3 ? stroke_mask_create(result.data, (i32)result.count) : NULL;
        if ( mask ) { push(&milton->canvas->masks, mask); }
        s->region = s->region_orig = mask;
        sel_push_region_op(milton, before);
        s->dirty = true;
    } else {
        s->toast_n = -2;
        s->toast_until = SDL_GetTicks() + 3000;
    }
    release(&result);
}

// Updates the marching-ants area from the finished lasso: replace it, or add or remove the outlined area.
// A click without an outline clears the area when replacing and leaves it unchanged otherwise.
static void
sel_replace_region_from_lasso(Milton* milton, i32 op)
{
    Selection* s = milton->selection;
    s->dirty = true;
    double area = 0;
    if ( s->lasso.count >= 3 ) {
        v2l o = s->lasso.data[0];
        for ( i64 i = 0; i < s->lasso.count; ++i ) {
            v2l a = s->lasso.data[i], b = s->lasso.data[(i + 1) % s->lasso.count];
            double ax = canvas_coordinate_difference(a.x, o.x), ay = canvas_coordinate_difference(a.y, o.y);
            double bx = canvas_coordinate_difference(b.x, o.x), by = canvas_coordinate_difference(b.y, o.y);
            area += ax * by - bx * ay;
        }
    }
    b32 outlined = fabs(area) >= 1.0;
    if ( op != SelLasso_REPLACE && (!outlined || !s->region) ) {
        // Nothing to remove from, or an empty outline: only adding to no area acts like a new selection.
        if ( !(op == SelLasso_ADD && outlined) ) { return; }
    }
    else if ( op != SelLasso_REPLACE ) {
        DArray<v2l> combined = {};
        if ( !sel_region_combine(s->region->points, s->region->count, s->lasso.data, s->lasso.count,
                                 op == SelLasso_SUBTRACT, &combined) ) {
            s->toast_n = -2;
            s->toast_until = SDL_GetTicks() + 3000;
            release(&combined);
            return;
        }
        StrokeMask* mask = combined.count >= 3 ? stroke_mask_create(combined.data, (i32)combined.count) : NULL;
        if ( mask ) { push(&milton->canvas->masks, mask); }
        s->region = s->region_orig = mask;
        release(&combined);
        return;
    }
    s->region = s->region_orig = NULL;
    if ( !outlined ) { return; }
    StrokeMask* mask = stroke_mask_create(s->lasso.data, (i32)s->lasso.count);
    push(&milton->canvas->masks, mask);
    s->region = s->region_orig = mask;
}

static void
sel_set_region_from_lasso(Milton* milton, i32 op = SelLasso_REPLACE)
{
    Selection* s = milton->selection;
    sel_deselect(milton);
    StrokeMask* before = s->region;
    sel_replace_region_from_lasso(milton, op);
    sel_push_region_op(milton, before);
}

// Select the working layer's strokes inside the region, honoring the whole/split setting.
static void
sel_pick_from_region(Milton* milton,bool preview=false)
{
    Selection* s = milton->selection;
    StrokeMask* region = s->region;
    if ( !region ) { return; }
    reset(&s->lasso);
    for ( i32 i = 0; i < region->count; ++i ) { push(&s->lasso, region->points[i]); }
    s->lasso_bridges = sel_region_bridges(s, region);
    sel_pick_from_lasso(milton,preview);
    s->lasso_bridges = NULL;
    reset(&s->lasso);
    s->region = s->region_orig = region;
}

