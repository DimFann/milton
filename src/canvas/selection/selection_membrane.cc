#include <algorithm>
#include <deque>
#include <vector>

// Raster work is bounded even when the canvas itself extends beyond the viewport.
static constexpr i64 k_membrane_max_pixels = 32LL*1024*1024;
static constexpr size_t k_membrane_max_vertices = 65536;

struct MembraneGrid
{
    i32 width, height;
    v2l origin;

    size_t size() const { return (size_t)width*height; }
    size_t index(i32 x, i32 y) const { return (size_t)y*width + x; }
    bool contains(i32 x, i32 y) const { return x >= 0 && y >= 0 && x < width && y < height; }
};

static bool
membrane_grid_valid(const MembraneGrid& grid)
{
    return grid.width > 0 && grid.height > 0 && (i64)grid.width*grid.height <= k_membrane_max_pixels;
}

// Separable square dilation (grow) or erosion (shrink) in viewport pixels.
static void
membrane_offset(const MembraneGrid& grid, std::vector<u8>& mask, i32 radius, bool grow)
{
    if ( radius == 0 ) { return; }
    std::vector<u8> rows(grid.size());
    auto pass = [&](const std::vector<u8>& source, std::vector<u8>& dest, i32 line_count,
                    i32 line_length, size_t line_step, size_t pixel_step) {
        for ( i32 line = 0; line < line_count; ++line ) {
            const size_t base = (size_t)line*line_step;
            i32 count = 0;
            for ( i32 i = 0; i <= radius && i < line_length; ++i ) { count += source[base + i*pixel_step]; }
            for ( i32 i = 0; i < line_length; ++i ) {
                dest[base + i*pixel_step] = grow ? count > 0 : count == 2*radius + 1;
                if ( i >= radius ) { count -= source[base + (i - radius)*pixel_step]; }
                if ( i + radius + 1 < line_length ) { count += source[base + (i + radius + 1)*pixel_step]; }
            }
        }
    };
    pass(mask, rows, grid.height, grid.width, grid.width, 1);
    pass(rows, mask, grid.width, grid.height, 1, grid.width);
}

static void
membrane_close_gaps(const MembraneGrid& grid, std::vector<u8>& mask, i32 radius)
{
    if ( radius == 0 ) { return; }
    std::vector<u8> closed = mask;
    membrane_offset(grid, closed, radius, true);
    membrane_offset(grid, closed, radius, false);
    // Preserve walls and artwork that meet the cropped edge.
    for ( size_t i = 0; i < mask.size(); ++i ) { mask[i] |= closed[i]; }
}

// In a mask with solid pixels marked 1, mark reachable empty pixels 2. Four-neighbor
// connectivity keeps diagonally adjacent wall pixels from leaking into an enclosure.
static bool
membrane_flood(const MembraneGrid& grid, std::vector<u8>& mask, const v2i* seed)
{
    std::vector<i32> queue;
    auto visit = [&](i32 x, i32 y) {
        const size_t index = grid.index(x, y);
        if ( mask[index] == 0 ) {
            mask[index] = 2;
            queue.push_back((i32)index);
        }
    };
    if ( seed ) {
        visit(seed->x, seed->y);
    } else {
        for ( i32 x = 0; x < grid.width; ++x ) {
            visit(x, 0);
            visit(x, grid.height - 1);
        }
        for ( i32 y = 0; y < grid.height; ++y ) {
            visit(0, y);
            visit(grid.width - 1, y);
        }
    }
    for ( size_t i = 0; i < queue.size(); ++i ) {
        const i32 x = queue[i] % grid.width;
        const i32 y = queue[i] / grid.width;
        if ( seed && (x == 0 || y == 0 || x == grid.width - 1 || y == grid.height - 1) ) {
            return true;
        }
        if ( x > 0 ) { visit(x - 1, y); }
        if ( y > 0 ) { visit(x, y - 1); }
        if ( x + 1 < grid.width ) { visit(x + 1, y); }
        if ( y + 1 < grid.height ) { visit(x, y + 1); }
    }
    return false;
}

static b32 sel_overlay_project(CanvasView* view, double dx, double dy, b32 truncate, SelOverlayPoint* point);

static bool
membrane_project(CanvasView* view, const v2l* points, i32 count, std::vector<SelOverlayPoint>& result)
{
    for ( i32 i = 0; i < count; ++i ) {
        SelOverlayPoint p;
        if ( !sel_overlay_project(view, canvas_coordinate_difference(points[i].x, view->pan_center.x),
                                  canvas_coordinate_difference(points[i].y, view->pan_center.y), false, &p) ) {
            return false;
        }
        result.push_back(p);
    }
    return true;
}

struct MembraneScanEdge
{
    double x, slope;
    i32 first, end;
};

// Rasterize any even-odd selection outline, including the doubled bridges between contours.
static std::vector<u8>
membrane_rasterize(const MembraneGrid& grid, const std::vector<SelOverlayPoint>& points)
{
    std::vector<u8> mask(grid.size());
    std::vector<MembraneScanEdge> edges;
    for ( size_t i = 0; i < points.size(); ++i ) {
        SelOverlayPoint a = points[i];
        SelOverlayPoint b = points[(i + 1) % points.size()];
        if ( a.y > b.y ) { swap(a, b); }
        const i32 first = (i32)clamp(ceil(a.y - grid.origin.y - 0.5), 0.0, (double)grid.height);
        const i32 end = (i32)clamp(ceil(b.y - grid.origin.y - 0.5), 0.0, (double)grid.height);
        if ( first >= end ) { continue; }
        const double slope = (b.x - a.x) / (b.y - a.y);
        edges.push_back({a.x - grid.origin.x + (grid.origin.y + first + 0.5 - a.y)*slope,
                         slope, first, end});
    }
    if ( !edges.empty() ) {
        qsort(edges.data(), edges.size(), sizeof(MembraneScanEdge), [](const void* left, const void* right) {
            const auto& a = *(const MembraneScanEdge*)left;
            const auto& b = *(const MembraneScanEdge*)right;
            return a.first - b.first;
        });
    }
    std::vector<size_t> active;
    std::vector<double> crossings;
    size_t next = 0;
    for ( i32 y = 0; y < grid.height; ++y ) {
        while ( next < edges.size() && edges[next].first == y ) { active.push_back(next++); }
        crossings.clear();
        size_t kept = 0;
        for ( size_t id : active ) {
            const auto& edge = edges[id];
            if ( edge.end <= y ) { continue; }
            active[kept++] = id;
            crossings.push_back(edge.x + (y - edge.first)*edge.slope);
        }
        active.resize(kept);
        std::sort(crossings.begin(), crossings.end());
        for ( size_t i = 1; i < crossings.size(); i += 2 ) {
            const i32 left = (i32)clamp(ceil(crossings[i - 1] - 0.5), 0.0, (double)grid.width);
            const i32 right = (i32)clamp(ceil(crossings[i] - 0.5), 0.0, (double)grid.width);
            memset(mask.data() + grid.index(left, y), 1, (size_t)(right - left));
        }
    }
    return mask;
}

static bool
membrane_color_near(const u8* pixel, const u8* color, i32 tolerance)
{
    for ( i32 c = 0; c < 3; ++c ) {
        if ( abs((int)pixel[c] - color[c]) > tolerance ) { return false; }
    }
    return true;
}

// The wrap minimizes perimeter tension plus a charge for every empty pixel it encloses.
// Fixed artwork anchors the membrane; the area charge pulls it away from the drawn loop.
// A deep channel is expensive to follow and may be bridged, while open areas can retract.
enum MembraneWrapCell : u8 { MembraneWrap_OUTSIDE, MembraneWrap_FREE, MembraneWrap_ARTWORK, MembraneWrap_BRIDGE };

struct MembraneWrapNode
{
    i32 residual[8] = {};
    i32 sink = 0;
    i32 excess = 0;
    i32 height = 0;
    u8 edge = 0;
    bool queued = false;
};

static constexpr v2i k_membrane_wrap_neighbor[] = {
    {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1},
};

static i32
membrane_wrap_neighbor(const MembraneGrid& grid, i32 index, i32 direction)
{
    const v2i offset = k_membrane_wrap_neighbor[direction];
    const i32 x = index % grid.width + offset.x;
    const i32 y = index / grid.width + offset.y;
    return grid.contains(x, y) ? (i32)grid.index(x, y) : -1;
}

// Grid min-cut using a push-relabel preflow. Terminal edges are folded into each
// free cell's initial excess (artwork/source) and remaining sink capacity (empty space).
static void
membrane_solve_wrap(const MembraneGrid& grid, std::vector<u8>& cells, i32 pressure)
{
    const i32 unreachable = (i32)cells.size() + 1;
    std::vector<MembraneWrapNode> nodes(cells.size());
    for ( i32 i = 0; i < (i32)cells.size(); ++i ) {
        if ( cells[i] != MembraneWrap_FREE ) { continue; }
        MembraneWrapNode& node = nodes[i];
        node.sink = pressure;
        for ( i32 d = 0; d < 8; ++d ) {
            const i32 neighbor = membrane_wrap_neighbor(grid, i, d);
            const i32 tension = (d & 1) ? 707 : 1000;
            const u8 adjacent = neighbor < 0 ? (u8)MembraneWrap_OUTSIDE : cells[neighbor];
            if ( adjacent == MembraneWrap_FREE ) { node.residual[d] = tension; }
            else if ( adjacent == MembraneWrap_ARTWORK ) { node.excess += tension; }
            else { node.sink += tension; }
        }
    }

    std::deque<i32> active;
    std::vector<i32> queue;
    queue.reserve(cells.size());
    auto enqueue = [&](i32 i) {
        MembraneWrapNode& node = nodes[i];
        if ( node.excess > 0 && node.height < unreachable && !node.queued ) {
            node.queued = true;
            active.push_back(i);
        }
    };
    auto relabel_from_sink = [&]() {
        active.clear();
        queue.clear();
        for ( i32 i = 0; i < (i32)cells.size(); ++i ) {
            MembraneWrapNode& node = nodes[i];
            node.height = unreachable;
            node.edge = 0;
            node.queued = false;
            if ( node.sink > 0 ) {
                node.height = 1;
                queue.push_back(i);
            }
        }
        for ( size_t j = 0; j < queue.size(); ++j ) {
            const i32 i = queue[j];
            enqueue(i);
            for ( i32 d = 0; d < 8; ++d ) {
                const i32 neighbor = membrane_wrap_neighbor(grid, i, d);
                if ( neighbor >= 0 && nodes[neighbor].height == unreachable
                     && nodes[neighbor].residual[(d + 4) % 8] > 0 ) {
                    nodes[neighbor].height = nodes[i].height + 1;
                    queue.push_back(neighbor);
                }
            }
        }
    };
    relabel_from_sink();
    size_t work = 0;
    while ( !active.empty() ) {
        const i32 i = active.front();
        active.pop_front();
        MembraneWrapNode& node = nodes[i];
        node.queued = false;
        while ( node.excess > 0 && node.height < unreachable ) {
            if ( node.height == 1 && node.sink > 0 ) {
                const i32 amount = min(node.excess, node.sink);
                node.excess -= amount;
                node.sink -= amount;
            }
            if ( node.excess == 0 ) { break; }
            if ( node.edge < 8 ) {
                const i32 d = node.edge;
                ++work;
                if ( node.residual[d] > 0 ) {
                    const i32 neighbor = membrane_wrap_neighbor(grid, i, d);
                    MembraneWrapNode& other = nodes[neighbor];
                    if ( node.height == other.height + 1 ) {
                        const i32 amount = min(node.excess, node.residual[d]);
                        node.residual[d] -= amount;
                        other.residual[(d + 4) % 8] += amount;
                        node.excess -= amount;
                        other.excess += amount;
                        enqueue(neighbor);
                        if ( node.excess == 0 ) { break; }
                    }
                }
                ++node.edge;
            } else {
                i32 best = node.sink > 0 ? 0 : unreachable;
                for ( i32 d = 0; d < 8; ++d ) {
                    if ( node.residual[d] > 0 ) {
                        const i32 neighbor = membrane_wrap_neighbor(grid, i, d);
                        best = min(best, nodes[neighbor].height);
                    }
                }
                node.height = min(best + 1, unreachable);
                node.edge = 0;
                work += 8;
            }

            if ( work >= cells.size()*12 ) {
                relabel_from_sink();
                work = 0;
                break;
            }
        }
    }
    // The largest minimum cut includes free cells from which the sink is unreachable.
    relabel_from_sink();
    for ( i32 i = 0; i < (i32)cells.size(); ++i ) {
        if ( cells[i] == MembraneWrap_FREE && nodes[i].height == unreachable ) { cells[i] = MembraneWrap_BRIDGE; }
    }
}

static Rect
membrane_mask_bounds(const MembraneGrid& grid, const std::vector<u8>& mask)
{
    Rect bounds = {grid.width, grid.height, 0, 0};
    for ( i32 y = 0; y < grid.height; ++y ) {
        for ( i32 x = 0; x < grid.width; ++x ) {
            if ( !mask[grid.index(x, y)] ) { continue; }
            bounds.left = min(bounds.left, (i64)x);
            bounds.top = min(bounds.top, (i64)y);
            bounds.right = max(bounds.right, (i64)x + 1);
            bounds.bottom = max(bounds.bottom, (i64)y + 1);
        }
    }
    return bounds;
}

static void
membrane_tension_wrap(const MembraneGrid& grid, const std::vector<u8>& inside, i32 tension, std::vector<u8>& mask)
{
    if ( tension == 0 ) { return; }

    // The wrap never needs empty space outside the bounding box of the visible artwork.
    const Rect bounds = membrane_mask_bounds(grid, mask);
    const i32 left = (i32)bounds.left, top = (i32)bounds.top;
    const i32 right = (i32)bounds.right, bottom = (i32)bounds.bottom;
    if ( left >= right || top >= bottom ) { return; }

    // Solve at full resolution for small gestures. Larger ones use blocks to keep
    // runtime and graph memory bounded at large viewport sizes.
    constexpr i64 max_cells = 256*1024;
    const i32 width = right - left, height = bottom - top;
    i32 stride = 1;
    while ( (i64)((width + stride - 1) / stride)*((height + stride - 1) / stride) > max_cells ) { ++stride; }
    const MembraneGrid cells_grid = {(width + stride - 1)/stride, (height + stride - 1)/stride, {}};
    std::vector<u8> cells(cells_grid.size(), MembraneWrap_OUTSIDE);
    for ( i32 y = 0; y < height; ++y ) {
        for ( i32 x = 0; x < width; ++x ) {
            const size_t i = grid.index(x + left, y + top);
            if ( !inside[i] ) { continue; }
            u8& cell = cells[cells_grid.index(x/stride, y/stride)];
            cell = max(cell, (u8)(mask[i] ? MembraneWrap_ARTWORK : MembraneWrap_FREE));
        }
    }

    const double amount = tension / 100.0;
    const double length = 0.5 * sqrt((double)width*height) * amount*amount / stride;
    // A straight axial cut crosses one cardinal and two diagonal graph edges.
    const i32 pressure = (i32)round(2414.0 / max(0.25, length));
    membrane_solve_wrap(cells_grid, cells, pressure);

    std::vector<u8> fill(cells.size());
    for ( i32 i = 0; i < (i32)cells.size(); ++i ) {
        if ( cells[i] == MembraneWrap_BRIDGE ) {
            fill[i] = 1;
        } else if ( stride > 1 && cells[i] == MembraneWrap_ARTWORK ) {
            // Join a bridge to the original pixels in its anchor block. Elsewhere,
            // keep the exact silhouette instead of expanding it to the block size.
            for ( i32 d = 0; d < 8; ++d ) {
                const i32 neighbor = membrane_wrap_neighbor(cells_grid, i, d);
                if ( neighbor >= 0 && cells[neighbor] == MembraneWrap_BRIDGE ) {
                    fill[i] = 1;
                    break;
                }
            }
        }
    }

    for ( i32 y = 0; y < height; ++y ) {
        for ( i32 x = 0; x < width; ++x ) {
            const size_t i = grid.index(x + left, y + top);
            if ( inside[i] && fill[cells_grid.index(x/stride, y/stride)] ) {
                mask[i] = 1;
            }
        }
    }
}

// Squared Euclidean distance to the nearest seed, truncated at limit. Each
// separable pass takes the lower envelope of one parabola per reachable sample.
static void
membrane_disk_distance(const MembraneGrid& grid, std::vector<i32>& distance, i32 limit)
{
    const size_t max_length = (size_t)max(grid.width, grid.height);
    std::vector<i32> sites(max_length);
    std::vector<i32> values(max_length);
    std::vector<double> starts(max_length);

    auto transform_line = [&](size_t base, size_t stride, i32 length) {
        i32 count = 0;
        for ( i32 x = 0; x < length; ++x ) {
            const i32 value = distance[base + x*stride];
            if ( value >= limit ) { continue; }
            double start = -DBL_MAX;
            while ( count > 0 ) {
                const i32 p = sites[count - 1];
                start = (x + (double)p)*0.5 + (value - values[count - 1]) / (2.0*(x - p));
                if ( start > starts[count - 1] ) { break; }
                --count;
            }
            sites[count] = x;
            values[count] = value;
            starts[count] = count > 0 ? start : -DBL_MAX;
            ++count;
        }
        if ( count == 0 ) { return; }
        i32 site = 0;
        for ( i32 x = 0; x < length; ++x ) {
            while ( site + 1 < count && starts[site + 1] <= x ) { ++site; }
            const i64 delta = (i64)x - sites[site];
            distance[base + x*stride] = (i32)min(delta*delta + values[site], (i64)limit);
        }
    };
    for ( i32 y = 0; y < grid.height; ++y ) { transform_line(grid.index(0, y), 1, grid.width); }
    for ( i32 x = 0; x < grid.width; ++x ) { transform_line(x, grid.width, grid.height); }
}

// Roll a disk along the outside of the settled wrap. Closing with a disk fills
// concave creases the disk cannot fit into and restores straight/convex edges.
static void
membrane_apply_outside_pressure(const MembraneGrid& grid, const std::vector<u8>& inside,
                                i32 pressure, std::vector<u8>& mask)
{
    if ( pressure <= 0 ) { return; }

    const Rect bounds = membrane_mask_bounds(grid, mask);
    const i32 left = (i32)bounds.left, top = (i32)bounds.top;
    const i32 right = (i32)bounds.right, bottom = (i32)bounds.bottom;
    if ( left >= right || top >= bottom ) { return; }

    const i32 width = right - left, height = bottom - top;
    // Scale the disk to the wrap rather than the viewport so zooming out keeps
    // a similar result. Cap the radius at one tenth of the shorter span.
    const f32 amount = pressure / 100.0f;
    const i32 radius = clamp((i32)roundf(min(width, height)*0.1f*amount*amount*amount), 0, 128);
    if ( radius == 0 ) { return; }
    const i32 radius2 = radius*radius;
    const i32 limit = radius2 + 1;
    const i32 padding = radius + 1;
    const MembraneGrid crop = {width + padding*2, height + padding*2, {}};
    if ( crop.size() > 2*(size_t)k_membrane_max_pixels ) { return; }
    // Only the original bounding box can gain pixels from closing. The padding
    // gives the disk room to roll around its edges, including viewport edges.
    std::vector<u8> outside(crop.size());
    std::vector<i32> distance(crop.size(), limit);
    for ( i32 y = 0; y < height; ++y ) {
        for ( i32 x = 0; x < width; ++x ) {
            const size_t i = crop.index(x + padding, y + padding);
            if ( mask[grid.index(x + left, y + top)] ) {
                outside[i] = 1;
                distance[i] = 0;
            }
        }
    }
    membrane_flood(crop, outside, NULL);
    membrane_disk_distance(crop, distance, limit);
    for ( i32& value : distance ) { value = value > radius2 ? 0 : limit; }
    membrane_disk_distance(crop, distance, limit);

    for ( i32 y = 0; y < height; ++y ) {
        for ( i32 x = 0; x < width; ++x ) {
            const size_t i = crop.index(x + padding, y + padding);
            const size_t target = grid.index(x + left, y + top);
            if ( inside[target] && outside[i] == 2 && distance[i] > radius2 ) { mask[target] = 1; }
        }
    }
}

// Use temporary seals to recover interiors that leak through narrow breaks in the ink.
// Keep the newly enclosed space and its immediate seam, leaving open creases untouched.
static void
membrane_fill_ink_enclosures(const MembraneGrid& grid, const std::vector<u8>& inside,
                             i32 pressure, std::vector<u8>& mask)
{
    const Rect bounds = membrane_mask_bounds(grid, mask);
    const i64 span = max((i64)0, min(bounds.right - bounds.left, bounds.bottom - bounds.top));
    const i32 radius = clamp((i32)roundf((f32)span*0.001f*pressure), 0, 64);
    std::vector<u8> sealed;
    if ( radius > 0 ) {
        sealed = mask;
        membrane_close_gaps(grid, sealed, radius);
        for ( size_t i = 0; i < sealed.size(); ++i ) { sealed[i] &= inside[i]; }
        membrane_flood(grid, sealed, NULL);
    }
    membrane_flood(grid, mask, NULL);
    for ( i32 y = 0; y < grid.height; ++y ) {
        for ( i32 x = 0; x < grid.width; ++x ) {
            const size_t i = grid.index(x, y);
            bool seam = false;
            if ( !sealed.empty() && sealed[i] == 1 && mask[i] == 2 ) {
                seam = (x > 0 && sealed[i - 1] == 0)
                    || (x + 1 < grid.width && sealed[i + 1] == 0)
                    || (y > 0 && sealed[i - grid.width] == 0)
                    || (y + 1 < grid.height && sealed[i + grid.width] == 0);
            }
            mask[i] = inside[i] && (mask[i] != 2 || (!sealed.empty() && sealed[i] == 0) || seam);
        }
    }
}

static bool
membrane_select_pixels(const MembraneGrid& grid, const u8* pixels, v3f background, v2i seed,
                   const std::vector<SelOverlayPoint>& path, i32 gap_radius, i32 tension, i32 outside_pressure,
                       std::vector<u8>& mask)
{
    mask.resize(grid.size());
    if ( path.empty() ) {
        if ( !grid.contains(seed.x, seed.y) ) { return false; }
        const u8* color = pixels + 4*grid.index(seed.x, seed.y);
        for ( size_t i = 0; i < mask.size(); ++i ) { mask[i] = !membrane_color_near(pixels + 4*i, color, 24); }
        membrane_close_gaps(grid, mask, gap_radius);
        if ( mask[grid.index(seed.x, seed.y)] || membrane_flood(grid, mask, &seed) ) { return false; }
        for ( u8& pixel : mask ) { pixel = pixel == 2; }
    } else {
        const u8 bg[3] = {(u8)roundf(clamp(background.r, 0.0f, 1.0f)*255),
                          (u8)roundf(clamp(background.g, 0.0f, 1.0f)*255),
                          (u8)roundf(clamp(background.b, 0.0f, 1.0f)*255)};
        const std::vector<u8> inside = membrane_rasterize(grid, path);
        for ( size_t i = 0; i < mask.size(); ++i ) {
            mask[i] = inside[i] && !membrane_color_near(pixels + 4*i, bg, 16);
        }
        membrane_fill_ink_enclosures(grid, inside, outside_pressure, mask);
        membrane_tension_wrap(grid, inside, tension, mask);
        membrane_apply_outside_pressure(grid, inside, outside_pressure, mask);
    }
    return true;
}

static bool membrane_trace(CanvasView* view, const MembraneGrid& grid, const std::vector<u8>& mask,
                           std::vector<v2l>& outline, i32 smoothness = 0);

static void
membrane_replace_region(Milton* milton, const std::vector<v2l>& outline)
{
    Selection* s = milton->selection;
    sel_deselect(milton);
    StrokeMask* before = s->region;
    StrokeMask* mask = stroke_mask_create(outline.data(), (i32)outline.size());
    if ( mask ) { push(&milton->canvas->masks, mask); }
    s->region = s->region_orig = mask;
    sel_push_region_op(milton, before);
}

static void
membrane_warn(Milton* milton, i32 message)
{
    milton->selection->toast_n = message;
    milton->selection->toast_until = SDL_GetTicks() + 2400;
    milton->platform->force_next_frame = true;
}

static void
membrane_adjust_region(Milton* milton, bool grow)
{
    const StrokeMask* region = selection_region(milton);
    if ( !region ) { return; }
    CanvasView* view = milton->view;
    std::vector<SelOverlayPoint> points;
    if ( !membrane_project(view, region->points, region->count, points) ) {
        membrane_warn(milton, -11);
        return;
    }
    const i32 step = clamp(milton->gui->membrane_step, 1, 16);
    double left = points.front().x, right = left;
    double top = points.front().y, bottom = top;
    for ( const auto& point : points ) {
        left = min(left, point.x); right = max(right, point.x);
        top = min(top, point.y); bottom = max(bottom, point.y);
    }
    const v2l origin = {(i64)floor(left) - step, (i64)floor(top) - step};
    const i64 width = (i64)ceil(right) + step - origin.x;
    const i64 height = (i64)ceil(bottom) + step - origin.y;
    if ( width > INT32_MAX || height > INT32_MAX ) {
        membrane_warn(milton, -11);
        return;
    }
    const MembraneGrid grid = {(i32)width, (i32)height, origin};
    if ( !membrane_grid_valid(grid) ) {
        membrane_warn(milton, -11);
        return;
    }
    std::vector<u8> mask = membrane_rasterize(grid, points);
    membrane_offset(grid, mask, step, grow);
    std::vector<v2l> outline;
    if ( !membrane_trace(view, grid, mask, outline, milton->gui->membrane_smoothness) ) {
        membrane_warn(milton, -11);
        return;
    }
    membrane_replace_region(milton, outline);
}

static bool
membrane_same_view(const CanvasView& a, const CanvasView& b)
{
    return a.pan_center == b.pan_center && a.zoom_center == b.zoom_center
           && a.screen_size == b.screen_size && a.scale == b.scale && a.angle == b.angle
           && a.flipped == b.flipped && a.background_color == b.background_color;
}

static void
membrane_cancel(Selection* s)
{
    if ( s->membrane_gesture || s->membrane_pending ) {
        s->membrane_gesture = s->membrane_pending = false;
        s->state = SelState_IDLE;
        reset(&s->lasso);
    }
}

static bool
membrane_tick(Milton* milton, const MiltonInput* input, bool blocked, bool released)
{
    Selection* s = milton->selection;
    PlatformState* platform = milton->platform;
    if ( blocked ) {
        membrane_cancel(s);
        return true;
    }
    if ( input->flags & MiltonInputFlags_PRIMARY_PRESS ) {
        membrane_cancel(s);
        const v2l p = input->input_count > 0 ? input->points[0] : VEC2L(platform->pointer);
        const v2i size = milton->view->screen_size;
        if ( p.x < 0 || p.y < 0 || p.x >= size.x || p.y >= size.y ) { return true; }
        s->membrane_gesture = true;
        s->membrane_has_drag = false;
        s->membrane_view = *milton->view;
        s->membrane_seed = p;
        s->membrane_last = s->membrane_seed;
        s->state = SelState_LASSO;
        s->lasso_op = SelLasso_REPLACE;
        reset(&s->lasso);
        v2l point;
        if ( !try_raster_to_canvas_with_scale(milton->view, p, milton->view->scale, &point) ) {
            membrane_cancel(s);
            membrane_warn(milton, -11);
            return true;
        }
        push(&s->lasso, point);
    }
    if ( (s->membrane_gesture || s->membrane_pending) && !membrane_same_view(*milton->view, s->membrane_view) ) {
        // The gesture is stored in canvas space. A camera change only updates
        // the raster references and the view used to sample on release.
        CanvasView* view = milton->view;
        if ( !try_canvas_to_raster_with_scale(view, s->lasso.data[0], view->scale, &s->membrane_seed)
             || !try_canvas_to_raster_with_scale(view, s->lasso.data[s->lasso.count - 1], view->scale,
                                                &s->membrane_last) ) {
            membrane_cancel(s);
            membrane_warn(milton, -11);
            return true;
        }
        s->membrane_view = *view;
    }
    if ( s->membrane_gesture ) {
        for ( i32 i = 0; i < input->input_count; ++i ) {
            const v2l p = input->points[i];
            const double dx = (double)p.x - s->membrane_seed.x;
            const double dy = (double)p.y - s->membrane_seed.y;
            s->membrane_has_drag |= dx*dx + dy*dy >= 16;
            if ( fabs((double)p.x - s->membrane_last.x) < 2 && fabs((double)p.y - s->membrane_last.y) < 2 ) { continue; }
            v2l point;
            if ( s->lasso.count >= (i64)k_membrane_max_vertices
                 || !try_raster_to_canvas_with_scale(milton->view, p, milton->view->scale, &point) ) {
                membrane_cancel(s);
                membrane_warn(milton, -11);
                return true;
            }
            push(&s->lasso, point);
            s->membrane_last = p;
        }
        if ( !released ) { return true; }
        if ( !(input->flags & MiltonInputFlags_PRIMARY_RELEASE) ) {
            membrane_cancel(s);
            return true;
        }
        s->membrane_gesture = false;
        s->membrane_pending = true;
        s->membrane_deadline = SDL_GetTicks() + 1500;
    }
    if ( !s->membrane_pending ) { return true; }

    const u8* pixels = NULL;
    CanvasView view = {};
    if ( !gpu_get_last_rendered_canvas(milton->renderer, &pixels, &view) || !membrane_same_view(view, s->membrane_view) ) {
        if ( (i32)(SDL_GetTicks() - s->membrane_deadline) >= 0 ) {
            membrane_cancel(s);
            membrane_warn(milton, -12);
        } else {
            platform->wake_after_ms = 16;
        }
        return true;
    }

    const MembraneGrid grid = {view.screen_size.x, view.screen_size.y, {}};
    std::vector<SelOverlayPoint> path;
    std::vector<u8> mask;
    std::vector<v2l> outline;
    if ( !membrane_grid_valid(grid)
         || (s->membrane_has_drag && s->lasso.count >= 3
             && !membrane_project(&view, s->lasso.data, (i32)s->lasso.count, path)) ) {
        membrane_warn(milton, -11);
    } else if ( (s->membrane_has_drag ? path.size() >= 3
                  : s->membrane_seed.x >= 0 && s->membrane_seed.x < grid.width
                    && s->membrane_seed.y >= 0 && s->membrane_seed.y < grid.height)
                && membrane_select_pixels(grid, pixels, view.background_color, VEC2I(s->membrane_seed), path,
                                          clamp(milton->gui->membrane_gap, 0, 24),
                                          clamp(milton->gui->membrane_tension, 0, 100),
                                          clamp(milton->gui->membrane_outside_pressure, 0, 100), mask) ) {
        if ( !membrane_trace(&view, grid, mask, outline, milton->gui->membrane_smoothness) ) { membrane_warn(milton, -11); }
        else if ( !outline.empty() ) { membrane_replace_region(milton, outline); }
    }
    membrane_cancel(s);
    return true;
}
