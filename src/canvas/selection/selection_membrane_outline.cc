// Trace each boundary separately, with selected pixels on its right.
static bool
membrane_trace_contours(const MembraneGrid& grid, const std::vector<u8>& mask,
                        std::vector<std::vector<v2i>>& contours)
{
    std::vector<u8> edges(grid.size());
    const v2i step[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
    const v2i owner[] = {{0, 0}, {-1, 0}, {-1, -1}, {0, -1}};
    auto selected = [&](i32 x, i32 y) { return grid.contains(x, y) && mask[grid.index(x, y)]; };
    for ( i32 y = 0; y < grid.height; ++y ) {
        for ( i32 x = 0; x < grid.width; ++x ) {
            if ( !selected(x, y) ) { continue; }
            edges[grid.index(x, y)] = !selected(x, y - 1) | (!selected(x + 1, y) << 1)
                                   | (!selected(x, y + 1) << 2) | (!selected(x - 1, y) << 3);
        }
    }
    size_t vertex_count = 0;
    for ( i32 y = 0; y < grid.height; ++y ) {
        for ( i32 x = 0; x < grid.width; ++x ) {
            u8& bits = edges[grid.index(x, y)];
            while ( bits ) {
                i32 direction = 0;
                while ( !(bits & (1 << direction)) ) { ++direction; }
                const v2i start = v2i{x, y} - owner[direction];
                contours.emplace_back();
                auto& contour = contours.back();
                contour.push_back(start);
                if ( ++vertex_count > k_membrane_max_vertices ) { return false; }
                v2i point = start;
                for ( ;; ) {
                    const v2i pixel = point + owner[direction];
                    edges[grid.index(pixel.x, pixel.y)] &= (u8)~(1 << direction);
                    point = point + step[direction];
                    if ( point == start ) { break; }
                    i32 next = -1;
                    for ( i32 turn = 1; turn >= -1; --turn ) {
                        const i32 candidate = (direction + turn + 4) % 4;
                        const v2i neighbor = point + owner[candidate];
                        if ( grid.contains(neighbor.x, neighbor.y)
                             && (edges[grid.index(neighbor.x, neighbor.y)] & (1 << candidate)) ) {
                            next = candidate;
                            break;
                        }
                    }
                    if ( next < 0 ) { return false; }
                    if ( next != direction ) {
                        contour.push_back(point);
                        if ( ++vertex_count > k_membrane_max_vertices ) { return false; }
                    }
                    direction = next;
                }
            }
        }
    }
    return true;
}

static bool
membrane_collinear(SelOverlayPoint a, SelOverlayPoint b, SelOverlayPoint c)
{
    const double x = b.x - a.x, y = b.y - a.y;
    const double dx = c.x - b.x, dy = c.y - b.y;
    return fabs(x*dy - y*dx) <= 1e-7 && x*dx + y*dy >= 0.0;
}

// Trim only the corner of a pixel cell. The cut never reaches a pixel center,
// so hairline strokes, diagonal contacts, and holes survive even on a tight fit.
static void
membrane_chamfer_contour(const std::vector<v2i>& contour, const MembraneGrid& grid, double radius,
                         std::vector<SelOverlayPoint>& result)
{
    auto append = [&](SelOverlayPoint point) {
        if ( !result.empty() && result.back().x == point.x && result.back().y == point.y ) { return; }
        while ( result.size() >= 2 && membrane_collinear(result[result.size() - 2], result.back(), point) ) {
            result.pop_back();
        }
        result.push_back(point);
    };
    for ( size_t i = 0, n = contour.size(); i < n; ++i ) {
        const v2i prev = contour[(i + n - 1) % n];
        const v2i curr = contour[i];
        const v2i next = contour[(i + 1) % n];
        const double x = (double)grid.origin.x + curr.x;
        const double y = (double)grid.origin.y + curr.y;
        if ( radius > 0 && (prev.x != next.x && prev.y != next.y) ) {
            append({x + radius*((prev.x > curr.x) - (prev.x < curr.x)),
                              y + radius*((prev.y > curr.y) - (prev.y < curr.y))});
            append({x + radius*((next.x > curr.x) - (next.x < curr.x)),
                              y + radius*((next.y > curr.y) - (next.y < curr.y))});
        } else {
            append({x, y});
        }
    }
}

static double
membrane_segment_distance2(SelOverlayPoint p, SelOverlayPoint a, SelOverlayPoint b)
{
    const double dx = b.x - a.x, dy = b.y - a.y;
    const double length2 = dx*dx + dy*dy;
    const double x = p.x - a.x, y = p.y - a.y;
    const double t = length2 > 0 ? clamp((x*dx + y*dy) / length2, 0.0, 1.0) : 0.0;
    return (x - t*dx)*(x - t*dx) + (y - t*dy)*(y - t*dy);
}

static void
membrane_fit_contour(const std::vector<SelOverlayPoint>& contour, double tolerance,
                    std::vector<SelOverlayPoint>& fitted)
{
    const size_t count = contour.size();
    size_t opposite = 0;
    double distance = 0.0;
    for ( size_t i = 1; i < count; ++i ) {
        const double d = membrane_segment_distance2(contour[i], contour.front(), contour.front());
        if ( d > distance ) { distance = d; opposite = i; }
    }
    if ( opposite == 0 ) { fitted = contour; return; }

    struct Range { size_t first, last; };
    std::vector<Range> pending = {{0, opposite}, {opposite, count}};
    std::vector<u8> keep(count, 0);
    keep[0] = keep[opposite] = 1;
    size_t budget = count*32;
    size_t coverage_budget = min(count*(size_t)512, (size_t)128*1024);
    auto preserves_centers = [&](Range range) {
        const auto& start = contour[range.first];
        double left = start.x, right = start.x, top = start.y, bottom = start.y;
        for ( size_t i = range.first + 1; i <= range.last; ++i ) {
            const auto& point = contour[i % count];
            left = min(left, point.x); right = max(right, point.x);
            top = min(top, point.y); bottom = max(bottom, point.y);
        }
        const v2l origin = {(i64)floor(left), (i64)floor(top)};
        const i64 width = (i64)ceil(right) - origin.x, height = (i64)ceil(bottom) - origin.y;
        if ( width == 0 || height == 0 ) { return true; }
        if ( width > (i64)coverage_budget / height ) { return false; }
        const MembraneGrid patch = {(i32)width, (i32)height, origin};
        coverage_budget -= patch.size();
        // The old chain closed by the new chord is exactly the region whose
        // even-odd coverage the shortcut changes.
        std::vector<SelOverlayPoint> difference;
        for ( size_t i = range.first; i <= range.last; ++i ) { difference.push_back(contour[i % count]); }
        const auto coverage = membrane_rasterize(patch, difference);
        return std::find(coverage.begin(), coverage.end(), 1) == coverage.end();
    };
    while ( !pending.empty() ) {
        const Range range = pending.back();
        pending.pop_back();
        if ( range.last - range.first <= 1 ) { continue; }
        if ( range.last - range.first > budget ) {
            for ( size_t i = range.first; i < range.last; ++i ) { keep[i] = 1; }
            continue;
        }
        budget -= range.last - range.first;
        const SelOverlayPoint a = contour[range.first], b = contour[range.last % count];
        size_t split = 0;
        double most = 0.0;
        for ( size_t i = range.first + 1; i < range.last; ++i ) {
            const double d = membrane_segment_distance2(contour[i], a, b);
            if ( d > most ) { most = d; split = i; }
        }
        if ( split && (most > tolerance*tolerance || !preserves_centers(range)) ) {
            keep[split] = 1;
            pending.push_back({range.first, split});
            pending.push_back({split, range.last});
        }
    }
    for ( size_t i = 0; i < count; ++i ) {
        if ( keep[i] ) { fitted.push_back(contour[i]); }
    }
    if ( fitted.size() < 3 ) { fitted = contour; }
}

static void
membrane_append_contour(const std::vector<SelOverlayPoint>& contour, std::vector<SelOverlayPoint>& path)
{
    // Doubled bridges let the even-odd mask represent disconnected islands and holes.
    if ( !path.empty() ) { path.push_back(path.front()); }
    for ( const SelOverlayPoint& point : contour ) { path.push_back(point); }
    path.push_back(contour.front());
}

static bool
membrane_trace(CanvasView* view, const MembraneGrid& grid, const std::vector<u8>& mask,
               std::vector<v2l>& outline, i32 smoothness)
{
    if ( view->scale <= 0 || view->scale > INT32_MAX ) { return false; }
    std::vector<std::vector<v2i>> contours;
    if ( !membrane_trace_contours(grid, mask, contours) ) { return false; }
    if ( contours.empty() ) { return true; }

    // Fit subpixel points before projecting into canvas coordinates. Keep the
    // shorter fit only when it preserves all the sampled pixel centers.
    const double amount = clamp(smoothness, 0, 100) / 100.0;
    std::vector<SelOverlayPoint> chamfered, fitted;
    for ( const auto& contour : contours ) {
        std::vector<SelOverlayPoint> corners;
        membrane_chamfer_contour(contour, grid, min(amount, 0.5), corners);
        membrane_append_contour(corners, chamfered);
        if ( amount > 0.0 ) {
            std::vector<SelOverlayPoint> fit;
            membrane_fit_contour(corners, amount*1.5, fit);
            membrane_append_contour(fit, fitted);
        }
    }
    if ( contours.size() == 1 ) {
        chamfered.pop_back();
        if ( !fitted.empty() ) { fitted.pop_back(); }
    }
    const bool use_fit = !fitted.empty() && fitted.size() < chamfered.size()
                         && membrane_rasterize(grid, fitted) == mask;
    if ( !use_fit && chamfered.size() > k_membrane_max_vertices && amount > 0.0 ) {
        return membrane_trace(view, grid, mask, outline, 0);
    }
    const auto& path = use_fit ? fitted : chamfered;

    // Project with double precision so subpixel corners remain meaningful even
    // when adjusting a selection that now lies far outside the current view.
    const double cs = cos((double)view->angle), sn = sin((double)view->angle);
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    for ( SelOverlayPoint p : path ) {
        const double x = (p.x - view->zoom_center.x) * (view->flipped ? -1.0 : 1.0);
        const double y = p.y - view->zoom_center.y;
        const double dx = (x*cs - y*sn)*view->scale;
        const double dy = (x*sn + y*cs)*view->scale;
        v2l canvas;
        if ( !(fabs(dx) <= limit && fabs(dy) <= limit)
             || !canvas_add_integral_offset(view->pan_center.x, round(dx), &canvas.x)
             || !canvas_add_integral_offset(view->pan_center.y, round(dy), &canvas.y)
             || (!outline.empty() && !sel_lasso_local_point_safe(canvas, outline.front())) ) {
            return false;
        }
        if ( outline.size() >= k_membrane_max_vertices ) { return false; }
        if ( outline.empty() || outline.back() != canvas ) { outline.push_back(canvas); }
    }
    return true;
}
