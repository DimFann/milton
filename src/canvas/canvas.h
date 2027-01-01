// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license


#pragma once

#include "vector.h"
#include "StrokeList.h"

#define MAX_LAYER_NAME_LEN          64
static constexpr i64 CANVAS_LOCAL_TRANSFORM_LIMIT = (i64)1 << 40;

struct LayerEffect
{
    i32 type;  // LayerEffectType enum
    b32 enabled;

    union {
        struct {  // Blur
            // In order for the blur to be resolution independent, we
            // save the zoom level at the time of creation and always
            // multiply the kernel size by original_scale / CURRENT_SCALE
            i32 original_scale;
            i32 kernel_size;
        } blur;
    };

    LayerEffect* next;
    i32 source_level, source_scale; // Preserve blur width across scale frames.
};

enum LayerFlags
{
    LayerFlags_VISIBLE = (1<<0),
    LayerFlags_ANIMATION = (1<<1), // Static by default, independent of the frame count.
};

struct LayerGroup
{
    i32 id;
    float alpha;
    LayerEffect* effects;
    // Postfix operation. Consume the preceding span records, then paint
    // this id's strokes and apply effects and opacity once.
    i32 span;
    LayerGroup* next;
};

struct Layer
{
    i32 id;

    StrokeList strokes;
    char    name[MAX_LAYER_NAME_LEN];

    i32     flags;  // LayerFlags

    float alpha;

    LayerEffect* effects;
    LayerGroup* groups;

    Layer* prev;
    Layer* next;

    i32 static_cel;
    i32 active_cel; // -1 in gaps between animation blocks.
    bool shows(const Stroke& stroke) const { return stroke.cel == active_cel; }
    bool animated() const { return (flags & LayerFlags_ANIMATION) != 0; }
};

enum LayerEffectType
{
    LayerEffectType_BLUR,

    LayerEffectType_COUNT,
};

#pragma pack (push, 1)

// IMPORTANT: CanvasView needs to be a flat structure
//            because the whole struct is saved to the mlt file.
//            It should only grow down.
struct PerspectiveFisheyeCurve
{
    v2f center;
    float radius;
    float start_angle;
    float sweep;
    v2f p0;
    v2f p1;
};

struct CanvasView
{
    u32 size;                   // Size of struct
    v2i screen_size;            // Size in pixels
    i64 scale;                  // Zoom
    v2i zoom_center;            // In pixels
    v2l pan_center;             // In canvas scale
    v3f background_color;
    i32 working_layer_id;
    f32 angle;                  // Rotation
    i32 flipped;                // Non-zero: canvas mirrored horizontally (applied before rotation)
};

// Used to load older MLT files.
struct CanvasViewPreV9
{
    v2i screen_size;            // Size in pixels
    i64 scale;                  // Zoom
    v2i zoom_center;            // In pixels
    v2l pan_center;             // In canvas scale
    v3f background_color;
    i32 working_layer_id;
    i32 num_layers;
    u8 padding[4];
};
struct CanvasViewPreV4
{
    v2i screen_size;            // Size in pixels
    i32 scale;                  // Zoom
    v2i zoom_center;            // In pixels
    v2i pan_center;             // In canvas scale
    i32 downsampling_factor;
    i32 canvas_radius_limit;
    v3f background_color;
    i32 working_layer_id;
    i32 num_layers;
};

#pragma pack(pop)


v2l     canvas_to_raster (CanvasView* view, v2l canvas_point);
v2l     raster_to_canvas (CanvasView* view, v2l raster_point);

double  canvas_coordinate_difference (i64 a, i64 b);
b32     canvas_add_integral_offset (i64 origin, double offset, i64* result);
b32     try_raster_to_canvas_with_scale (CanvasView* view, v2l raster_point, i64 scale, v2l* result);
b32     try_canvas_to_raster_with_scale (CanvasView* view, v2l canvas_point, i64 scale, v2l* result);
double  perspective_motion_alignment(v2l control, v2l origin, v2l point);
double  perspective_motion_axis_alignment(v2f axis, v2l origin, v2l point);
b32     perspective_horizon_normal(v2l a, v2l b, v2f* result);
b32     perspective_fixture_center(v2l a, v2l b, v2l* result);
b32     perspective_project_to_axis(v2l origin, v2f axis, v2l point, v2l* result);
b32     perspective_fisheye_curve(CanvasView* view, v2l center, v2l radius_point, v2l origin,
                                  i32 curve, float horizontal_scalar, float vertical_scalar,
                                  PerspectiveFisheyeCurve* result);
v2f     perspective_fisheye_curve_point(PerspectiveFisheyeCurve curve, double parameter);
v2f     perspective_fisheye_curve_tangent(PerspectiveFisheyeCurve curve, double parameter);
b32     perspective_project_to_fisheye(CanvasView* view, v2l center, v2l radius_point, v2l origin, v2l point,
                                       i32 curve, float horizontal_scalar, float vertical_scalar,
                                       v2l* result);
b32     perspective_project_to_fisheye_curve(CanvasView* view, PerspectiveFisheyeCurve curve,
                                             v2l point, double preferred_parameter, v2l* result);
double  perspective_fisheye_alignment(CanvasView* view, v2l center, v2l radius_point, v2l origin, v2l point,
                                      i32 curve, float horizontal_scalar, float vertical_scalar);
b32     perspective_motion_snaps(v2l control, v2l origin, v2l point, double minimum_motion);
i32     perspective_select_snap_point(const v2l* controls, i32 control_count, v2l origin, v2l point,
                                     double minimum_motion, float upward_bias = 0.5f,
                                     CanvasView* view = NULL);
b32     perspective_project_to_line(v2l control, v2l origin, v2l point, v2l* result);
b32     stroke_point_contains_point (v2l p0, i64 r0, v2l p1, i64 r1);  // Does point p0 with radius r0 contain point p1 with radius r1?
Rect    bounding_box_for_stroke (Stroke* stroke);
Rect    bounding_box_for_last_n_points (Stroke* stroke, i32 last_n);

Rect    raster_to_canvas_bounding_rect(CanvasView* view, i32 x, i32 y, i32 w, i32 h, i64 scale);
b32     try_raster_to_canvas_bounding_rect(CanvasView* view, i32 x, i32 y, i32 w, i32 h, i64 scale, Rect* result);
b32     try_canvas_to_raster_bounding_rect(CanvasView* view, Rect rect, Rect* result);
Rect    canvas_to_raster_bounding_rect(CanvasView* view, Rect rect);

void    reset_transform_at_origin(v2l* pan_center, i64* scale, f32* angle);

// ---- Layer functions.


namespace layer {
    Layer*  get_topmost (Layer* root);
    Layer*  get_by_id (Layer* root_layer, i32 id);
    void    layer_toggle_visibility (Layer* layer);
    b32     layer_has_blur_effect (Layer* layer);
    Stroke* layer_push_stroke (Layer* layer, Stroke stroke);
    i32     number_of_layers (Layer* root);
    void    free_layers (Layer* root);
    i64     count_strokes (Layer* root);
    i64     count_clipped_strokes (Layer* root, i32 num_workers);
    LayerGroup* find_group (LayerGroup* groups, i32 id);
    i32     group_count (LayerGroup* groups);
}
