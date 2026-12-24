#pragma once

#include "canvas/raster.h"

namespace mlt::membrane {

struct Seed { int x,y; };
struct Grid {
    int width, height;
    std::size_t size() const { return std::size_t(width)*height; }
    std::size_t index(int x,int y) const { return std::size_t(y)*width+x; }
    bool contains(int x,int y) const { return x>=0 && x<width && y>=0 && y<height; }
};

// Separable square dilation (grow) or erosion (shrink) in viewport pixels.
template<class Grid> inline void
membrane_offset(const Grid& grid, std::vector<std::uint8_t>& mask, int radius, bool grow)
{
    if (radius <= 0 || radius > 32768 || mask.size() != grid.size()) return;
    std::vector<std::uint8_t> rows(grid.size());
    auto pass = [&](const std::vector<std::uint8_t>& source, std::vector<std::uint8_t>& dest, int line_count,
                    int line_length, std::size_t line_step, std::size_t pixel_step) {
        for ( int line = 0; line < line_count; ++line ) {
            const std::size_t base = (std::size_t)line*line_step;
            int count = 0;
            for ( int i = 0; i <= radius && i < line_length; ++i ) { count += source[base + i*pixel_step]; }
            for ( int i = 0; i < line_length; ++i ) {
                dest[base + i*pixel_step] = grow ? count > 0 : count == 2*radius + 1;
                if ( i >= radius ) { count -= source[base + (i - radius)*pixel_step]; }
                if ( i + radius + 1 < line_length ) { count += source[base + (i + radius + 1)*pixel_step]; }
            }
        }
    };
    pass(mask, rows, grid.height, grid.width, grid.width, 1);
    pass(rows, mask, grid.width, grid.height, 1, grid.width);
}

template<class Grid> inline void
membrane_close_gaps(const Grid& grid, std::vector<std::uint8_t>& mask, int radius)
{
    if (radius <= 0 || radius > 32768 || mask.size() != grid.size()) return;
    std::vector<std::uint8_t> closed = mask;
    membrane_offset(grid, closed, radius, true);
    membrane_offset(grid, closed, radius, false);
    // Preserve walls and artwork that meet the cropped edge.
    for ( std::size_t i = 0; i < mask.size(); ++i ) { mask[i] |= closed[i]; }
}

// In a mask with solid pixels marked 1, mark reachable empty pixels 2. Four-neighbor
// connectivity keeps diagonally adjacent wall pixels from leaking into an enclosure.
template<class Grid> inline bool
membrane_flood(const Grid& grid, std::vector<std::uint8_t>& mask, const Seed* seed)
{
    if (mask.size() != grid.size() || !grid.size() || (seed && !grid.contains(seed->x,seed->y))) return true;
    std::vector<int> queue;
    auto visit = [&](int x, int y) {
        const std::size_t index = grid.index(x, y);
        if ( mask[index] == 0 ) {
            mask[index] = 2;
            queue.push_back((int)index);
        }
    };
    if ( seed ) {
        visit(seed->x, seed->y);
    } else {
        for ( int x = 0; x < grid.width; ++x ) {
            visit(x, 0);
            visit(x, grid.height - 1);
        }
        for ( int y = 0; y < grid.height; ++y ) {
            visit(0, y);
            visit(grid.width - 1, y);
        }
    }
    for ( std::size_t i = 0; i < queue.size(); ++i ) {
        const int x = queue[i] % grid.width;
        const int y = queue[i] / grid.width;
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

inline bool pick(const Frame& frame, Seed seed, std::uint32_t& rgba)
{
    Grid grid{frame.width,frame.height};
    if (!grid.contains(seed.x,seed.y) || frame.pixels.size()!=4*grid.size()) return false;
    auto p = frame.pixels.data()+4*grid.index(seed.x,seed.y);
    rgba = std::uint32_t(p[0])<<24 | std::uint32_t(p[1])<<16 | std::uint32_t(p[2])<<8 | p[3];
    return true;
}

// Reject open regions touching the viewport edge. The caller can apply
// grow/shrink to the resulting binary mask before tracing it.
inline bool select(const Frame& frame, Seed seed, std::vector<std::uint8_t>& out,
                   int tolerance=24, int gap=0)
{
    Grid grid{frame.width,frame.height};
    std::uint32_t rgba;
    if (!pick(frame,seed,rgba) || grid.size()>32*1024*1024 || gap<0 || gap>24) return false;
    const auto* ref = &frame.pixels[4*grid.index(seed.x,seed.y)];
    std::vector<std::uint8_t> mask(grid.size());
    for (std::size_t i=0; i<grid.size(); ++i)
        for (int j=0; j<4; ++j) if (std::abs(int(frame.pixels[4*i+j])-ref[j])>tolerance) {
            mask[i] = 1;
            break;
        }
    membrane_close_gaps(grid,mask,gap);
    if (mask[grid.index(seed.x,seed.y)] || membrane_flood(grid,mask,&seed)) return false;
    for (auto& x : mask) x = x == 2;
    out.swap(mask);
    return true;
}

} // namespace mlt::membrane
