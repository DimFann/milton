// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#pragma once

#include "utils.h"
#include "renderer.h"  // TODO: Stroke has a RenderElement
                       // member. Refactor to eliminate this
                       // dependency

static const f32 k_max_hardness = 10.0f;


struct BitmapTip;

struct Brush
{
    i64 radius;  // Canvas units. See milton->brush_sizes for screen-space sizes.
    v4f color;
    f32 alpha;
    f32 pressure_opacity_min;  // Opacity from pressure.
    f32 hardness;
    i32 shape;          // BrushShape
    i32 pressure_size;  // Non-zero: pen pressure scales the brush size.
    f32 pressure_size_min;  // Size fraction (0-1) at zero pressure.
    f32 corner_radius;  // Fraction of the short half-extent, for rectangular tips.
    f32 shape_aspect;   // Short / long extent of the rectangle.
    f32 shape_angle;    // Degrees, relative to the screen. Set in the UI.
    f32 shape_axis_x;   // Canvas-space direction of the long axis for fixed-angle strokes.
    f32 shape_axis_y;
    i32 tilt_angle;     // Non-zero: pen tilt direction rotates the rectangle tip.
    BitmapTip* bitmap;  // Immutable tip owned by the canvas.
    f32 bitmap_spacing;  // Percentage of the full-pressure diameter.
    i64 bitmap_draw_scale;  // Canvas units per screen pixel at pen-down.
    double bitmap_phase;  // Fraction of one dab interval elapsed at the start of this stroke.
};

static inline bool
brush_equal(const Brush& a, const Brush& b)
{
    return a.radius == b.radius
        && a.color.r == b.color.r && a.color.g == b.color.g
        && a.color.b == b.color.b && a.color.a == b.color.a
        && a.alpha == b.alpha && a.pressure_opacity_min == b.pressure_opacity_min
        && a.hardness == b.hardness && a.shape == b.shape && a.pressure_size == b.pressure_size
        && a.pressure_size_min == b.pressure_size_min && a.shape_aspect == b.shape_aspect
        && a.corner_radius == b.corner_radius
        && a.shape_angle == b.shape_angle && a.shape_axis_x == b.shape_axis_x
        && a.shape_axis_y == b.shape_axis_y && a.tilt_angle == b.tilt_angle
        && a.bitmap == b.bitmap && a.bitmap_spacing == b.bitmap_spacing && a.bitmap_phase == b.bitmap_phase
        && a.bitmap_draw_scale == b.bitmap_draw_scale;
}

enum BrushShape
{
    BrushShape_ROUND = 0,
    BrushShape_RECTANGLE = 1,
    BrushShape_BRISTLE = 2,
    BrushShape_COUNT,
    BrushShape_ELLIPSE = 3, // Internal render geometry, not a selectable brush.
};


// TODO: These should be brush flags. Probably want to do it when we add a new member to the Brush struct..
enum StrokeFlag
{
    StrokeFlag_PRESSURE_TO_OPACITY  = (1<<0),
    StrokeFlag_DISTANCE_TO_OPACITY  = (1<<1),
    StrokeFlag_ERASER               = (1<<2),
    StrokeFlag_RELATIVE_TO_CANVAS   = (1<<3),
    StrokeFlag_CUT                  = (1<<4),  // Working stroke only: a cutting eraser path. Never stored or rendered.
    StrokeFlag_PRESERVE_OPACITY           = (1<<5),  // Layer opacity becomes max(existing, stroke); colors still mix normally.
    StrokeFlag_BLUR                 = (1<<6),
    StrokeFlag_FILL                 = (1<<7),  // Selection fill: a capsule covering its mask's outline.
    StrokeFlag_OPACITY_SMOOTH       = (1<<8),
    StrokeFlag_SPECTRAL_BLUR        = (1<<10), // Modifier for StrokeFlag_BLUR.
    StrokeFlag_BRISTLE_ISOLATED     = (1<<11), // Resolve tips together before painting the layer. Older strokes retain buildup.
};

static constexpr i32 MAX_STROKE_MASK_POINTS = 1 << 24;
enum { STROKE_MASK_MAX_DEPTH = 8 };  // One stencil bit per chain level.

// Immutable canvas-space selection polygon that clips a stroke's pixels (even-odd fill).
// A pixel passes when it is inside the polygon (outside when inverted) and passes the parent chain.
struct StrokeMask
{
    u64         serial;  // Unique for the process lifetime; identifies the mask chain in render caches.
    u64         shape;   // Masks with equal shape have identical polygons (e.g. a region and its inverse).
    i32         count;
    Rect        bounds;
    v2l*        points;
    b32         inverted;
    i32         depth;   // Levels in the chain, including this one.
    StrokeMask* parent;
    b32         owns_parent;  // Only set on standalone copies made for other threads.
};

StrokeMask* stroke_mask_create(const v2l* points, i32 count);
// Same polygon as shape, optionally inverted, intersected with parent. NULL if the chain would be too deep.
StrokeMask* stroke_mask_chain(const StrokeMask* shape, b32 inverted, StrokeMask* parent);
StrokeMask* stroke_mask_copy(const StrokeMask* mask);  // Deep copy of the whole chain.
void        stroke_mask_free(StrokeMask* mask);

struct Stroke
{
    const struct SpeckleMap* bristles; // Immutable map owned by the canvas.
    i32             id;

    Brush           brush;
    v2l*            points;
    f32*            pressures;
    f32*            angles;  // Optional per-point canvas-space tip angles in radians.
    i32             num_points;
    i32             layer_id;
    i32             group_id;  // Zero: new strokes acting on the complete layer.
    Rect            bounding_rect;
    RenderHandle    render_handle;
    u64             content_revision;  // Runtime only; independent of GPU geometry eviction.
    StrokeMask*     mask;  // Optional clip region, owned by CanvasState::masks.

    u32 flags; // StrokeFlag

#if STROKE_DEBUG_VIZ
    enum DebugFlags
    {
        NONE = (0),
        INTERPOLATED  = (1<<0),
    };
    int* debug_flags;
#endif
};

// ==== Old versions ====

struct BrushPreV8
{
    i32 radius;
    v4f color;
    f32 alpha;
    f32 pressure_opacity_min;  // Opacity from pressure.
};

struct BrushPreV7
{
    i32 radius;
    v4f color;
    f32 alpha;
};

static inline Brush default_brush()
{
    Brush brush = {};
    brush.radius = 10240;
    brush.alpha = 1.0f;
    brush.hardness = 10.0f;
    brush.shape = BrushShape_ROUND;
    brush.pressure_size = 1;
    brush.shape_aspect = 0.4f;
    brush.shape_angle = 45.0f;
    brush.shape_axis_x = 1.0f;
    brush.shape_axis_y = 0.0f;
    return brush;
}