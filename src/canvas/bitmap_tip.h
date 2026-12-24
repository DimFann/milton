#pragma once

#include "utils.h"
#include <SDL3/SDL_atomic.h>

struct CanvasState;

static constexpr u32 BITMAP_TIP_MAX_DIMENSION = 2048;
static constexpr u32 BITMAP_TIP_MAX_COUNT = 4096;
static constexpr size_t BITMAP_TIP_MAX_BYTES = 256 * 1024 * 1024;

struct BitmapTip
{
    SDL_AtomicInt refs;
    u32 serial;
    u32 width;
    u32 height;
    const u8* pixels;
};

size_t bitmap_tip_size(u32 width, u32 height);

static constexpr f32 BITMAP_SPACING_DEFAULT = 18.75f;
static constexpr f32 BITMAP_SPACING_MIN = 1.0f;
static constexpr f32 BITMAP_SPACING_MAX = 200.0f;

static inline bool bitmap_spacing_valid(f32 percent)
{
    return percent >= BITMAP_SPACING_MIN && percent <= BITMAP_SPACING_MAX;
}

// Most spacing values are a percentage of the full-pressure brush diameter.
static inline double bitmap_dab_spacing(i64 radius, f32 percent, i64 draw_scale)
{
    percent = bitmap_spacing_valid(percent) ? percent : BITMAP_SPACING_DEFAULT;
    const double spacing = 0.02 * percent * radius;
    if ( percent >= 3.0f ) { return max(1.0, spacing); }

    const double mix = (percent - 1.0) * 0.5;
    const double pixel_spacing = min(spacing, (double)draw_scale);
    // Bound the dab work for tips that cover thousands of pixels at the drawing zoom.
    return max(max(1.0, (double)radius / 2048.0), pixel_spacing + mix * (spacing - pixel_spacing));
}

static inline f32 bitmap_angle_delta(f32 from, f32 to)
{
    return remainderf(to - from, 6.28318530718f);
}

static inline double bitmap_dab_phase(double phase, double distance, double spacing)
{
    return fmod(phase + fmod(distance, spacing) / spacing, 1.0);
}

BitmapTip* canvas_bitmap_tip(CanvasState* canvas, u32 width, u32 height, const u8* pixels);
void bitmap_tip_retain(BitmapTip* tip);
void bitmap_tip_release(BitmapTip* tip);
