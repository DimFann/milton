// ---- Cutting eraser

struct CutCap
{
    double ax, ay, bx, by, R;
    double ux, uy, L;
    double minx, miny, maxx, maxy;  // Of the centre line
    // Rectangle brushes: convex hull (CCW) of the rectangle swept along the segment.
    b32 is_rect;
    i32 np;
    double hx[8], hy[8];
    double corner;
};

static void
sel_cap_build_rect_hull(CutCap* c, Stroke* cutter, i32 k, i32 k2)
{
    double axx = (double)cutter->brush.shape_axis_x, axy = (double)cutter->brush.shape_axis_y;
    double al = sqrt(axx * axx + axy * axy);
    if ( al < 1e-9 ) { axx = 1; axy = 0; al = 1; }
    axx /= al; axy /= al;
    double aspect = (double)cutter->brush.shape_aspect;
    double ends[2] = { sel_radius_at(cutter, k, false), sel_radius_at(cutter, k2, false) };
    double r = max(ends[0], ends[1]);
    c->corner = r * aspect * cutter->brush.corner_radius;
    double hl = r - c->corner, hw = r * aspect - c->corner;
    double pts[16][2];
    i32 n = 0;
    for ( int e = 0; e < 2; ++e ) {
        if ( cutter->angles ) {
            double angle = cutter->angles[e ? k2 : k];
            axx = cos(angle);
            axy = sin(angle);
        }
        double pxx = -axy, pxy = axx;
        double cx = e ? c->bx : c->ax, cy = e ? c->by : c->ay;
        for ( int sx = -1; sx <= 1; sx += 2 ) {
            for ( int sy = -1; sy <= 1; sy += 2 ) {
                pts[n][0] = cx + axx * hl * sx + pxx * hw * sy;
                pts[n][1] = cy + axy * hl * sx + pxy * hw * sy;
                ++n;
            }
        }
    }
    // Monotone chain.
    i32 idx[8];
    for ( i32 i = 0; i < n; ++i ) { idx[i] = i; }
    for ( i32 i = 1; i < n; ++i ) {
        i32 v = idx[i]; i32 j = i - 1;
        while ( j >= 0 && (pts[idx[j]][0] > pts[v][0] || (pts[idx[j]][0] == pts[v][0] && pts[idx[j]][1] > pts[v][1])) ) { idx[j + 1] = idx[j]; --j; }
        idx[j + 1] = v;
    }
    auto cross = [&](i32 o, i32 a, i32 b) {
        return (pts[a][0] - pts[o][0]) * (pts[b][1] - pts[o][1]) - (pts[a][1] - pts[o][1]) * (pts[b][0] - pts[o][0]);
    };
    i32 hull[16]; i32 h = 0;
    for ( i32 i = 0; i < n; ++i ) {
        while ( h >= 2 && cross(hull[h - 2], hull[h - 1], idx[i]) <= 1e-9 ) { --h; }
        hull[h++] = idx[i];
    }
    i32 lower = h + 1;
    for ( i32 i = n - 2; i >= 0; --i ) {
        while ( h >= lower && cross(hull[h - 2], hull[h - 1], idx[i]) <= 1e-9 ) { --h; }
        hull[h++] = idx[i];
    }
    h -= 1;
    c->np = h > 8 ? 8 : h;
    for ( i32 i = 0; i < c->np; ++i ) { c->hx[i] = pts[hull[i]][0]; c->hy[i] = pts[hull[i]][1]; }
    c->is_rect = c->np >= 3 || c->corner > 0;
}

// Parameter range [lo, hi] of segment A + tD (t in 0..1) that lies within `Rs` of the capsule.
// The capsule is convex, so the range is a single interval.
static b32
sel_cap_interval(const CutCap* c, double Rs, double Ax, double Ay, double Dx, double Dy, double* out_lo, double* out_hi)
{
    if ( c->is_rect && c->corner > 0 ) {
        // The rounded footprint is the union of the inset hull and a capsule along each edge.
        CutCap core = *c;
        core.corner = 0;
        double lo = 2.0, hi = -1.0;
        if ( core.np >= 3 ) { sel_cap_interval(&core, 0, Ax, Ay, Dx, Dy, &lo, &hi); }
        for ( i32 i = 0; i < c->np; ++i ) {
            const i32 j = (i + 1) % c->np;
            CutCap edge = {};
            edge.ax = c->hx[i]; edge.ay = c->hy[i];
            edge.bx = c->hx[j]; edge.by = c->hy[j];
            edge.R = c->corner;
            const double dx = edge.bx - edge.ax, dy = edge.by - edge.ay;
            edge.L = hypot(dx, dy);
            if ( edge.L > 0 ) { edge.ux = dx / edge.L; edge.uy = dy / edge.L; }
            double first, last;
            if ( sel_cap_interval(&edge, Rs, Ax, Ay, Dx, Dy, &first, &last) ) {
                lo = min(lo, first);
                hi = max(hi, last);
            }
        }
        *out_lo = lo;
        *out_hi = hi;
        return lo <= hi;
    }
    if ( c->is_rect ) {
        // Cyrus-Beck against the swept rectangle, with every edge pushed out by Rs.
        double t0 = 0.0, t1 = 1.0;
        for ( i32 i = 0; i < c->np; ++i ) {
            i32 j = (i + 1) % c->np;
            double ex = c->hx[j] - c->hx[i], ey = c->hy[j] - c->hy[i];
            double el = sqrt(ex * ex + ey * ey);
            if ( el < 1e-9 ) { continue; }
            double nx = ey / el, ny = -ex / el;  // Outward for CCW.
            double num = Rs - ((Ax - c->hx[i]) * nx + (Ay - c->hy[i]) * ny);  // Allowed: n.(P - v) <= Rs
            double den = Dx * nx + Dy * ny;
            if ( fabs(den) < 1e-12 ) {
                if ( num < 0.0 ) { return false; }
                continue;
            }
            double t = num / den;
            if ( den > 0 ) { if ( t < t1 ) { t1 = t; } }
            else { if ( t > t0 ) { t0 = t; } }
            if ( t0 > t1 ) { return false; }
        }
        *out_lo = t0;
        *out_hi = t1;
        return t0 <= t1;
    }
    double R = c->R + Rs;
    double lo = 2.0, hi = -1.0;
    auto add = [&](double a, double b) {
        if ( a <= b ) { lo = a < lo ? a : lo; hi = b > hi ? b : hi; }
    };
    auto disc = [&](double cx, double cy) {
        double fx = Ax - cx, fy = Ay - cy;
        double a = Dx * Dx + Dy * Dy;
        double b = 2.0 * (Dx * fx + Dy * fy);
        double cc = fx * fx + fy * fy - R * R;
        if ( a < 1e-12 ) {
            if ( cc <= 0 ) { add(0.0, 1.0); }
            return;
        }
        double dd = b * b - 4.0 * a * cc;
        if ( dd < 0 ) { return; }
        double sq = sqrt(dd);
        double t0 = (-b - sq) / (2.0 * a), t1 = (-b + sq) / (2.0 * a);
        add(t0 < 0.0 ? 0.0 : t0, t1 > 1.0 ? 1.0 : t1);
    };
    disc(c->ax, c->ay);
    disc(c->bx, c->by);
    if ( c->L > 0 ) {
        double fx = Ax - c->ax, fy = Ay - c->ay;
        double t0 = 0.0, t1 = 1.0;
        auto clip = [&](double al, double be, double l, double h) {
            if ( fabs(be) < 1e-12 ) {
                if ( al < l || al > h ) { t1 = -1.0; }
                return;
            }
            double ta = (l - al) / be, tb = (h - al) / be;
            if ( ta > tb ) { double tmp = ta; ta = tb; tb = tmp; }
            if ( ta > t0 ) { t0 = ta; }
            if ( tb < t1 ) { t1 = tb; }
        };
        clip(fx * c->ux + fy * c->uy, Dx * c->ux + Dy * c->uy, 0.0, c->L);
        clip(-fx * c->uy + fy * c->ux, -Dx * c->uy + Dy * c->ux, -R, R);
        if ( t0 <= t1 ) { add(t0, t1); }
    }
    *out_lo = lo;
    *out_hi = hi;
    return lo <= hi;
}

struct CutPiece
{
    double bitmap_phase;
    v2l* p;
    f32* q;
    f32* angle;
    i32  n;
};

static void
sel_cut_impl(Milton* milton, Layer* l, Stroke* cutter, i64 limit, b32 push_undo, b32 cut_erasers)
{
    if ( !l || cutter->num_points <= 0 ) { return; }
    Selection* s = milton->selection;
    sel_deselect(milton);

    i32 m = cutter->num_points;
    i32 ncaps = max(m - 1, 1);
    CutCap* caps = (CutCap*)malloc(sizeof(CutCap) * (size_t)ncaps);
    for ( i32 k = 0; k < ncaps; ++k ) {
        i32 k2 = min(k + 1, m - 1);
        CutCap* c = &caps[k];
        c->ax = (double)cutter->points[k].x;  c->ay = (double)cutter->points[k].y;
        c->bx = (double)cutter->points[k2].x; c->by = (double)cutter->points[k2].y;
        c->is_rect = false;
        c->corner = 0;
        c->R = max(sel_radius_at(cutter, k, false), sel_radius_at(cutter, k2, false));
        double dx = c->bx - c->ax, dy = c->by - c->ay;
        c->L = sqrt(dx * dx + dy * dy);
        c->ux = c->L > 0 ? dx / c->L : 1.0;
        c->uy = c->L > 0 ? dy / c->L : 0.0;
        c->minx = min(c->ax, c->bx); c->maxx = max(c->ax, c->bx);
        c->miny = min(c->ay, c->by); c->maxy = max(c->ay, c->by);
        if ( cutter->brush.shape == BrushShape_RECTANGLE ) {
            c->R = max(sel_radius_at(cutter, k, true), sel_radius_at(cutter, k2, true));
            sel_cap_build_rect_hull(c, cutter, k, k2);
        }
    }
    Rect cb = bounding_box_for_stroke(cutter);
    if ( cutter->brush.shape == BrushShape_RECTANGLE ) { cb = rect_enlarge(cb, (i64)ceil((double)cutter->brush.radius * 0.5)); }

    SelOpItem* old_items = NULL; i32 n_old = 0, cap_old = 0;
    SelOpItem* new_items = NULL; i32 n_new = 0, cap_new = 0;
    double* iv = NULL; i32 iv_cap = 0;
    CutPoints cur = {};
    CutPiece* pieces = NULL; i32 n_pieces = 0, cap_pieces = 0;

    i64 count = l->strokes.count;
    i64 new_index = 0;
    for ( i64 si = 0; si < count; ++si ) {
        Stroke* st = get(&l->strokes, si);
        b32 touched = false;
        n_pieces = 0;
        cur.n = 0;

        Rect sb = st->bounding_rect;
        if ( st->brush.shape == BrushShape_RECTANGLE ) { sb = rect_enlarge(sb, (i64)ceil((double)st->brush.radius * 0.5)); }
        b32 overlaps = !(sb.right < cb.left || sb.left > cb.right || sb.bottom < cb.top || sb.top > cb.bottom);
        double piece_phase = st->brush.bitmap_phase;
        const double spacing = st->brush.bitmap ? bitmap_dab_spacing(st->brush.radius, st->brush.bitmap_spacing, st->brush.bitmap_draw_scale) : 0.0;
        double segment_phase = piece_phase;
        if ( si < limit && overlaps && (cut_erasers || !(st->flags & StrokeFlag_ERASER))
             && !(st->flags & StrokeFlag_FILL) && st->num_points > 0 ) {
            auto break_piece = [&]() {
                if ( cur.n == 0 ) { return; }
                if ( n_pieces == cap_pieces ) {
                    cap_pieces = cap_pieces ? cap_pieces * 2 : 8;
                    pieces = (CutPiece*)realloc(pieces, sizeof(CutPiece) * (size_t)cap_pieces);
                }
                CutPiece pc;
                pc.n = cur.n;
                pc.bitmap_phase = piece_phase;
                pc.p = (v2l*)malloc(sizeof(v2l) * (size_t)cur.n);
                pc.q = (f32*)malloc(sizeof(f32) * (size_t)cur.n);
                pc.angle = NULL;
                memcpy(pc.p, cur.p, sizeof(v2l) * (size_t)cur.n);
                memcpy(pc.q, cur.q, sizeof(f32) * (size_t)cur.n);
                if ( st->angles ) {
                    pc.angle = (f32*)malloc(sizeof(f32) * (size_t)cur.n);
                    if ( !pc.angle ) { milton_die_gracefully("Cannot allocate cut angles."); }
                    memcpy(pc.angle, cur.angle, sizeof(f32) * (size_t)cur.n);
                }
                pieces[n_pieces++] = pc;
                cur.n = 0;
            };

            i32 ns = st->num_points;
            if ( ns == 1 ) {
                double Ax = (double)st->points[0].x, Ay = (double)st->points[0].y;
                double rs = sel_radius_at(st, 0, true);
                for ( i32 k = 0; k < ncaps; ++k ) {
                    double lo, hi;
                    if ( sel_cap_interval(&caps[k], rs, Ax, Ay, 0.0, 0.0, &lo, &hi) ) { touched = true; break; }
                }
            } else {
                for ( i32 i = 0; i < ns - 1; ++i ) {
                    double Ax = (double)st->points[i].x, Ay = (double)st->points[i].y;
                    double Bx = (double)st->points[i + 1].x, By = (double)st->points[i + 1].y;
                    double Dx = Bx - Ax, Dy = By - Ay;
                    const double phase_at_start = segment_phase;
                    double segment_length = 0.0;
                    if ( spacing ) {
                        segment_length = hypot(Dx, Dy);
                        segment_phase = bitmap_dab_phase(segment_phase, segment_length, spacing);
                    }
                    auto push_piece_start = [&](v2l p, f32 q, double t) {
                        if ( spacing ) {
                            piece_phase = bitmap_dab_phase(phase_at_start, t * segment_length, spacing);
                        }
                        cut_points_push(&cur, p, q, sel_angle_at(st, i, (f32)t));
                    };
                    double Rs = max(sel_radius_at(st, i, true), sel_radius_at(st, i + 1, true));
                    double sminx = min(Ax, Bx) - Rs, smaxx = max(Ax, Bx) + Rs;
                    double sminy = min(Ay, By) - Rs, smaxy = max(Ay, By) + Rs;
                    f32 qa = st->pressures[i], qb = st->pressures[i + 1];

                    i32 niv = 0;
                    for ( i32 k = 0; k < ncaps; ++k ) {
                        const CutCap* c = &caps[k];
                        if ( sminx > c->maxx + c->R || smaxx < c->minx - c->R
                             || sminy > c->maxy + c->R || smaxy < c->miny - c->R ) { continue; }
                        double lo, hi;
                        if ( sel_cap_interval(c, Rs, Ax, Ay, Dx, Dy, &lo, &hi) ) {
                            if ( (niv + 1) * 2 > iv_cap ) {
                                iv_cap = iv_cap ? iv_cap * 2 : 64;
                                iv = (double*)realloc(iv, sizeof(double) * (size_t)iv_cap);
                            }
                            iv[niv * 2] = lo;
                            iv[niv * 2 + 1] = hi;
                            ++niv;
                        }
                    }

                    auto point_at = [&](double t, v2l* p, f32* q) {
                        p->x = (i64)llround(Ax + Dx * t);
                        p->y = (i64)llround(Ay + Dy * t);
                        *q = qa + (qb - qa) * (f32)t;
                    };

                    if ( niv == 0 ) {
                        // Untouched segment: carry on the current piece.
                        if ( cur.n == 0 ) { push_piece_start(st->points[i], qa, 0.0); }
                        cut_points_push(&cur, st->points[i + 1], qb, sel_angle_at(st, i, 1));
                        continue;
                    }
                    touched = true;

                    // Sort the removal intervals by start and walk the gaps between them.
                    for ( i32 a = 1; a < niv; ++a ) {
                        double lo = iv[a * 2], hi = iv[a * 2 + 1];
                        i32 b = a - 1;
                        while ( b >= 0 && iv[b * 2] > lo ) {
                            iv[(b + 1) * 2] = iv[b * 2];
                            iv[(b + 1) * 2 + 1] = iv[b * 2 + 1];
                            --b;
                        }
                        iv[(b + 1) * 2] = lo;
                        iv[(b + 1) * 2 + 1] = hi;
                    }
                    double kept_from = 0.0;
                    b32 first = true;
                    for ( i32 a = 0; a <= niv; ++a ) {
                        double rm_lo = a < niv ? iv[a * 2] : 2.0;
                        double rm_hi = a < niv ? iv[a * 2 + 1] : 2.0;
                        if ( a < niv && rm_lo <= kept_from ) {
                            kept_from = max(kept_from, rm_hi);
                            if ( first ) { break_piece(); }
                            first = false;
                            continue;
                        }
                        double k0 = kept_from;
                        double k1 = a < niv ? rm_lo : 1.0;
                        if ( k1 - k0 > 1e-9 ) {
                            v2l p; f32 q;
                            if ( k0 <= 0.0 ) {
                                if ( cur.n == 0 ) { push_piece_start(st->points[i], qa, 0.0); }
                            } else {
                                break_piece();
                                point_at(k0, &p, &q);
                                push_piece_start(p, q, k0);
                            }
                            if ( k1 >= 1.0 ) {
                                cut_points_push(&cur, st->points[i + 1], qb, sel_angle_at(st, i, 1));
                            } else {
                                point_at(k1, &p, &q);
                                cut_points_push(&cur, p, q, sel_angle_at(st, i, (f32)k1));
                                break_piece();
                            }
                        } else if ( first && k0 <= 0.0 ) {
                            break_piece();
                        }
                        first = false;
                        if ( a < niv ) { kept_from = max(kept_from, rm_hi); }
                    }
                    if ( kept_from >= 1.0 ) { break_piece(); }
                }
                break_piece();
            }
        }

        if ( !touched ) {
            for ( i32 pi = 0; pi < n_pieces; ++pi ) {
                free(pieces[pi].p);
                free(pieces[pi].q);
                free(pieces[pi].angle);
            }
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
            ns_.brush.bitmap_phase = pieces[pi].bitmap_phase;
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
            ++new_index;
        }
    }

    free(caps);
    free(iv);
    free(cur.p);
    free(cur.q);
    free(cur.angle);
    free(pieces);

    if ( n_old == 0 ) {
        free(old_items);
        free(new_items);
        return;
    }

    SelOp op = {};
    op.kind = SelOp_CUT;
    op.layer_id = l->id;
    op.n = n_old;
    op.items = old_items;
    op.n2 = n_new;
    op.items2 = new_items;
    list_remove(milton, l, op.items, op.n);
    list_insert(l, op.items2, op.n2);
    if ( push_undo ) {
        sel_push_op(milton, op);
    } else {
        sel_op_free(&op);
    }
    milton->render_settings.do_full_redraw = true;
}

void
selection_cut(Milton* milton, Stroke* cutter)
{
    Layer* l = milton->canvas->working_layer;
    if ( !l || !(l->flags & LayerFlags_VISIBLE) ) { return; }
    sel_cut_impl(milton, l, cutter, INT64_MAX, true, true);
}

