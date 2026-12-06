#pragma once

#include "utils.h"
#include "SDL_atomic.h"

struct CanvasState;

static constexpr u32 BITMAP_TIP_MAX_DIMENSION = 2048;
static constexpr u32 BITMAP_TIP_MAX_COUNT = 4096;
static constexpr size_t BITMAP_TIP_MAX_BYTES = 256 * 1024 * 1024;

struct BitmapTip
{
    SDL_atomic_t refs;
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

// Spacing is measured as a percentage of the full-pressure brush diameter.
static inline double bitmap_dab_spacing(i64 radius, f32 percent)
{
    return max(1.0, 0.02 * (bitmap_spacing_valid(percent) ? percent : BITMAP_SPACING_DEFAULT) * radius);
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
