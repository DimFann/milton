// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#include "persist.h"

#include <stb_image_write.h>

#include "common.h"
#include "gui.h"
#include "memory.h"
#include "milton.h"
#include "platform.h"
#include "tiny_jpeg.h"


#define MILTON_MAGIC_NUMBER 0X11DECAF3

static constexpr i32 LEGACY_PICKER_HISTORY_COUNT = 5;
static constexpr u32 PICKER_HISTORY_FOOTER_MAGIC = 0x31545348;  // "HST1"
static constexpr u32 BACKGROUND_HISTORY_FOOTER_MAGIC = 0x31484742;  // "BGH1"
static constexpr u32 VIEW_BOOKMARKS_FOOTER_MAGIC = 0x314B4D42;  // "BMK1"; optional, older builds ignore it.
static constexpr u32 STROKE_MASKS_FOOTER_MAGIC = 0x314B534D;    // "MSK1"; optional, selection clip regions of strokes.
static constexpr u32 STROKE_MASK_CHAINS_FOOTER_MAGIC = 0x324B534D;  // "MSK2"; MSK1 plus parent index and flags.
static constexpr u32 FLIGHT_PATH_FOOTER_MAGIC = 0x31504C46;     // "FLP1"; pause-only keyframes.
static constexpr u32 FLIGHT_PATH_V2_FOOTER_MAGIC = 0x32504C46;  // "FLP2"; adds flythrough mode.
static constexpr u32 FLIGHT_PATH_V3_FOOTER_MAGIC = 0x33504C46;  // "FLP3"; adds scene snaps.
static constexpr u32 PERSPECTIVE_FOOTER_MAGIC = 0x31534E50;     // "PNS1"; legacy 1-point controls.
static constexpr u32 PERSPECTIVE_V2_FOOTER_MAGIC = 0x32534E50;  // "PNS2"; 1- and 2-point controls.
static constexpr u32 PERSPECTIVE_V3_FOOTER_MAGIC = 0x33534E50;  // "PNS3"; adds horizon-relative axis lock.
static constexpr u32 PERSPECTIVE_V4_FOOTER_MAGIC = 0x34534E50;  // "PNS4"; adds brush-only/all-tools snap.
static constexpr u32 PERSPECTIVE_V5_FOOTER_MAGIC = 0x35534E50;  // "PNS5"; adds vertical guide snap.
static constexpr u32 PERSPECTIVE_V6_FOOTER_MAGIC = 0x36534E50;  // "PNS6"; adds 2-point upward bias.
static constexpr u32 PERSPECTIVE_V7_FOOTER_MAGIC = 0x37534E50;  // "PNS7"; adds guide sample distance.
static constexpr u32 PERSPECTIVE_V8_FOOTER_MAGIC = 0x38534E50;  // "PNS8"; adds third control point.
static constexpr u32 PERSPECTIVE_V9_FOOTER_MAGIC = 0x39534E50;  // "PNS9"; adds floating modes and saved guides.
static constexpr u32 PERSPECTIVE_V10_FOOTER_MAGIC = 0x3A53504E; // "NPS:"; adds fisheye depth.
static constexpr u32 PERSPECTIVE_V11_FOOTER_MAGIC = 0x3B53504E; // "NPS;"; adds fisheye radius handle.
static constexpr u32 PERSPECTIVE_V12_FOOTER_MAGIC = 0x3C53504E; // "NPS<"; adds 5-point scalars.
static constexpr i32 MAX_STROKE_MASK_POINTS = 1 << 24;

#pragma pack(push, 1)
struct PersistPerspectiveV1
{
    b32 enabled;
    b32 snap;
    i32 mode;
    b32 initialized;
    v2l point;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PersistPerspectiveV3
{
    b32 enabled;
    b32 snap;
    i32 mode;
    b32 initialized;
    v2l points[2];
    i32 initialized_mode;
    b32 axis_horizon_lock;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PersistPerspectiveV4
{
    b32 enabled;
    b32 snap;
    i32 mode;
    b32 initialized;
    v2l points[2];
    i32 initialized_mode;
    b32 axis_horizon_lock;
    b32 snap_all_tools;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PersistPerspectiveV5
{
    b32 enabled;
    b32 snap;
    i32 mode;
    b32 initialized;
    v2l points[2];
    i32 initialized_mode;
    b32 axis_horizon_lock;
    b32 snap_all_tools;
    b32 snap_vertical;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PersistPerspectiveV6
{
    b32 enabled;
    b32 snap;
    i32 mode;
    b32 initialized;
    v2l points[2];
    i32 initialized_mode;
    b32 axis_horizon_lock;
    b32 snap_all_tools;
    b32 snap_vertical;
    float upward_bias;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PersistPerspectiveV7
{
    b32 enabled;
    b32 snap;
    i32 mode;
    b32 initialized;
    v2l points[2];
    i32 initialized_mode;
    b32 axis_horizon_lock;
    b32 snap_all_tools;
    b32 snap_vertical;
    float upward_bias;
    i32 snap_sample_index;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PersistPerspectiveV9
{
    b32 enabled;
    b32 snap;
    i32 mode;
    b32 initialized;
    v2l points[3];
    i32 initialized_mode;
    b32 axis_horizon_lock;
    b32 snap_all_tools;
    b32 snap_vertical;
    float upward_bias;
    i32 snap_sample_index;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PersistPerspectiveGuideV9
{
    char name[PERSPECTIVE_GUIDE_NAME_LEN];
    PersistPerspectiveV9 state;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PersistPerspectiveV10
{
    b32 enabled;
    b32 snap;
    i32 mode;
    b32 initialized;
    v2l points[3];
    i32 initialized_mode;
    b32 axis_horizon_lock;
    b32 snap_all_tools;
    b32 snap_vertical;
    float upward_bias;
    i32 snap_sample_index;
    float fisheye_depth;
};
struct PersistPerspectiveGuideV10
{
    char name[PERSPECTIVE_GUIDE_NAME_LEN];
    PersistPerspectiveV10 state;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PersistPerspectiveV11
{
    b32 enabled;
    b32 snap;
    i32 mode;
    b32 initialized;
    v2l points[3];
    i32 initialized_mode;
    b32 axis_horizon_lock;
    b32 snap_all_tools;
    b32 snap_vertical;
    float upward_bias;
    i32 snap_sample_index;
    float fisheye_depth;
    v2l fisheye_radius_point;
};
struct PersistPerspectiveGuideV11
{
    char name[PERSPECTIVE_GUIDE_NAME_LEN];
    PersistPerspectiveV11 state;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PersistPerspectiveV2
{
    b32 enabled;
    b32 snap;
    i32 mode;
    b32 initialized;
    v2l points[2];
    i32 initialized_mode;
};
#pragma pack(pop)

static u64 g_bytes_written = 0;

static void
perspective_state_migrate_radius(Milton* milton, PerspectiveState* state)
{
    const i64 radius = max((i64)milton->view->scale,
                           (i64)min(milton->view->screen_size.w,
                                    milton->view->screen_size.h)
                           * milton->view->scale / 4);
    if ( canvas_add_integral_offset(state->points[0].x, radius,
                                    &state->five_point_radius.x) ) {
        state->five_point_radius.y = state->points[0].y;
    } else {
        state->five_point_radius = state->points[0];
    }
}

void save_debug_log(char* message, ...)
{
    va_list args;
    va_start(args, message);
    milton_log_args(message, args);
    va_end(args);
}

#pragma pack(push, 1)
struct PersistStrokePoint
{
    v2l point;
    f32 pressure;
};
#pragma pack(pop)

struct PersistBrushV13
{
    i32 radius;
    v4f color;
    f32 alpha;
    f32 pressure_opacity_min;
    f32 hardness;
    i32 shape;
    i32 pressure_size;
    f32 pressure_size_min;
    f32 shape_aspect;
    f32 shape_angle;
    f32 shape_axis_x;
    f32 shape_axis_y;
    i32 tilt_angle;
};
static_assert(sizeof(PersistBrushV13) == 64, "Unexpected legacy brush layout");
static_assert(offsetof(PersistBrushV13, radius) == 0
              && offsetof(PersistBrushV13, color) == 4
              && offsetof(PersistBrushV13, alpha) == 20
              && offsetof(PersistBrushV13, pressure_opacity_min) == 24
              && offsetof(PersistBrushV13, hardness) == 28
              && offsetof(PersistBrushV13, shape) == 32
              && offsetof(PersistBrushV13, pressure_size) == 36
              && offsetof(PersistBrushV13, pressure_size_min) == 40
              && offsetof(PersistBrushV13, shape_aspect) == 44
              && offsetof(PersistBrushV13, shape_angle) == 48
              && offsetof(PersistBrushV13, shape_axis_x) == 52
              && offsetof(PersistBrushV13, shape_axis_y) == 56
              && offsetof(PersistBrushV13, tilt_angle) == 60,
              "Unexpected legacy brush field offsets");

#pragma pack(push, 1)
struct PersistBrushV14
{
    i64 radius;
    v4f color;
    f32 alpha;
    f32 pressure_opacity_min;
    f32 hardness;
    i32 shape;
    i32 pressure_size;
    f32 pressure_size_min;
    f32 shape_aspect;
    f32 shape_angle;
    f32 shape_axis_x;
    f32 shape_axis_y;
    i32 tilt_angle;
};
#pragma pack(pop)
static_assert(sizeof(PersistBrushV14) == 68 && offsetof(PersistBrushV14, color) == 8
              && offsetof(PersistBrushV14, tilt_angle) == 64, "Unexpected wide brush layout");

static bool write_data(void* address, size_t size, size_t count, FILE* fd);

static PersistBrushV14
persist_brush_v14(const Brush& brush)
{
    return {brush.radius, brush.color, brush.alpha, brush.pressure_opacity_min, brush.hardness,
            brush.shape, brush.pressure_size, brush.pressure_size_min, brush.shape_aspect,
            brush.shape_angle, brush.shape_axis_x, brush.shape_axis_y, brush.tilt_angle};
}

static Brush
restore_brush_v14(const PersistBrushV14& saved)
{
    Brush brush = {};
    brush.radius = saved.radius;
    brush.color = saved.color;
    brush.alpha = saved.alpha;
    brush.pressure_opacity_min = saved.pressure_opacity_min;
    brush.hardness = saved.hardness;
    brush.shape = saved.shape;
    brush.pressure_size = saved.pressure_size;
    brush.pressure_size_min = saved.pressure_size_min;
    brush.shape_aspect = saved.shape_aspect;
    brush.shape_angle = saved.shape_angle;
    brush.shape_axis_x = saved.shape_axis_x;
    brush.shape_axis_y = saved.shape_axis_y;
    brush.tilt_angle = saved.tilt_angle;
    return brush;
}

#pragma pack(push, 1)
struct PersistFlightPathKeyframeV1
{
    double time;
    v2l center;
    i64 scale;
    f32 angle;
    b32 flipped;
};

struct PersistFlightPathKeyframeV2
{
    double time;
    v2l center;
    i64 scale;
    f32 angle;
    b32 flipped;
    b32 flythrough;
};

struct PersistFlightPathKeyframeV3
{
    double time;
    v2l center;
    i64 scale;
    f32 angle;
    b32 flipped;
    b32 flythrough;
    b32 scene;
};
#pragma pack(pop)
static_assert(sizeof(PersistFlightPathKeyframeV1) == 40, "Unexpected flight path v1 layout");
static_assert(sizeof(PersistFlightPathKeyframeV2) == 44, "Unexpected flight path v2 layout");
static_assert(sizeof(PersistFlightPathKeyframeV3) == 48, "Unexpected flight path v3 layout");

static PersistFlightPathKeyframeV3
persist_flight_path_keyframe(const FlightPathKeyframe& keyframe)
{
    return {keyframe.time, keyframe.center, keyframe.scale, keyframe.angle,
            keyframe.flipped, keyframe.flythrough, keyframe.scene};
}

static FlightPathKeyframe
restore_flight_path_keyframe(const PersistFlightPathKeyframeV3& saved)
{
    return {saved.time, saved.center, saved.scale, saved.angle,
            saved.flipped, saved.flythrough, saved.scene};
}

static FlightPathKeyframe
restore_flight_path_keyframe(const PersistFlightPathKeyframeV2& saved)
{
    return {saved.time, saved.center, saved.scale, saved.angle, saved.flipped, saved.flythrough, false};
}

static FlightPathKeyframe
restore_flight_path_keyframe(const PersistFlightPathKeyframeV1& saved)
{
    return {saved.time, saved.center, saved.scale, saved.angle, saved.flipped, false, false};
}

static bool
persist_brush_v13(const Brush& brush, PersistBrushV13* saved)
{
    if ( brush.radius < INT32_MIN || brush.radius > INT32_MAX ) {
        milton_log("Cannot save brush radius outside the version-13 range.\n");
        return false;
    }
    *saved = {(i32)brush.radius, brush.color, brush.alpha, brush.pressure_opacity_min, brush.hardness,
              brush.shape, brush.pressure_size, brush.pressure_size_min, brush.shape_aspect,
              brush.shape_angle, brush.shape_axis_x, brush.shape_axis_y, brush.tilt_angle};
    return true;
}

static Brush
restore_brush_v13(const PersistBrushV13& saved)
{
    Brush brush = {};
    brush.radius = saved.radius;
    brush.color = saved.color;
    brush.alpha = saved.alpha;
    brush.pressure_opacity_min = saved.pressure_opacity_min;
    brush.hardness = saved.hardness;
    brush.shape = saved.shape;
    brush.pressure_size = saved.pressure_size;
    brush.pressure_size_min = saved.pressure_size_min;
    brush.shape_aspect = saved.shape_aspect;
    brush.shape_angle = saved.shape_angle;
    brush.shape_axis_x = saved.shape_axis_x;
    brush.shape_axis_y = saved.shape_axis_y;
    brush.tilt_angle = saved.tilt_angle;
    return brush;
}

static void
restore_brush_pre_v7(Brush* brush, const BrushPreV7& saved)
{
    brush->radius = saved.radius;
    brush->color = saved.color;
    brush->alpha = saved.alpha;
}

static void
restore_brush_pre_v8(Brush* brush, const BrushPreV8& saved)
{
    brush->radius = saved.radius;
    brush->color = saved.color;
    brush->alpha = saved.alpha;
    brush->pressure_opacity_min = saved.pressure_opacity_min;
}

static b32
fread_checked(void* dst, size_t sz, size_t count, FILE* fd)
{
    b32 ok = false;

    size_t read = fread(dst, sz, count, fd);
    if ( read == count && !ferror(fd)) {
        ok = true;
    }

    return ok;
}

void
milton_unset_last_canvas_fname()
{
    b32 del = platform_delete_file_at_config(TO_PATH_STR("saved_path"), DeleteErrorTolerance_OK_NOT_EXIST);
    if ( del == false ) {
        platform_dialog("The default canvas could not be set to open the next time you run Milton. Please contact the developers.", "Important");
    }
}

static b32
read_brushes(Brush* brushes, i32 num_brushes, FILE* fd, u32 version = MILTON_MINOR_VERSION)
{
    i32 size = 0;
    b32 ok = fread_checked(&size, sizeof(size), 1, fd);

    if ( version >= MLT_VERSION_WIDE_BRUSH ) {
        if ( !ok || size != sizeof(PersistBrushV14) ) { return false; }
        for ( i32 i = 0; i < num_brushes; ++i ) {
            PersistBrushV14 saved = {};
            if ( !fread_checked(&saved, sizeof(saved), 1, fd) || saved.radius < 0 ) { return false; }
            brushes[i] = restore_brush_v14(saved);
        }
        return true;
    }

    if (size <= 0 || size > sizeof(PersistBrushV13)) {
        ok = false;
    }

    for (i32 i = 0; i < num_brushes; ++i) {
        PersistBrushV13 saved = {};
        if ( !persist_brush_v13(default_brush(), &saved) ) { return false; }
        if (ok) { ok = fread_checked(&saved, size, 1, fd); }
        brushes[i] = restore_brush_v13(saved);
    }
    return ok;
}

static bool
write_brushes(Brush* brushes, i32 count, FILE* fd, u32 version)
{
    i32 size = version >= MLT_VERSION_WIDE_BRUSH ? sizeof(PersistBrushV14) : sizeof(PersistBrushV13);
    if ( !write_data(&size, sizeof(size), 1, fd) ) { return false; }
    for ( i32 i = 0; i < count; ++i ) {
        if ( version >= MLT_VERSION_WIDE_BRUSH ) {
            if ( brushes[i].radius < 0 ) {
                milton_log("Cannot save a negative brush radius.\n");
                return false;
            }
            PersistBrushV14 saved = persist_brush_v14(brushes[i]);
            if ( !write_data(&saved, sizeof(saved), 1, fd) ) { return false; }
        } else {
            PersistBrushV13 saved = {};
            if ( !persist_brush_v13(brushes[i], &saved) || !write_data(&saved, sizeof(saved), 1, fd) ) {
                return false;
            }
        }
    }
    return true;
}

static bool
read_layer_groups(Layer* layer, Arena* arena, FILE* fd)
{
    i32 count = 0;
    if ( !fread_checked(&count, sizeof(count), 1, fd)
         || count < 0 || count > MAX_LAYER_GROUP_COUNT ) { return false; }
    for ( i32 i = 0; i < count; ++i ) {
        LayerGroup* group = arena_alloc_elem(arena, LayerGroup);
        *group = {};
        i32 parent_id = 0;
        i64 effects = 0;
        if ( !fread_checked(&group->id, sizeof(group->id), 1, fd)
             || !fread_checked(&parent_id, sizeof(parent_id), 1, fd)
             || !fread_checked(&group->alpha, sizeof(group->alpha), 1, fd)
             || !fread_checked(&effects, sizeof(effects), 1, fd)
             || group->id <= 0 || group->id > MAX_LAYER_GROUP_COUNT
             || layer::find_group(layer->groups, group->id)
             || !(group->alpha >= 0 && group->alpha <= 1)
             || effects < 0 || effects > MAX_LAYER_GROUP_COUNT ) { return false; }
        LayerGroup** tail = &layer->groups;
        if ( parent_id ) {
            LayerGroup* parent = layer::find_group(layer->groups, parent_id);
            if ( !parent ) { return false; }
            tail = &parent->children;
        }
        while ( *tail ) { tail = &(*tail)->next; }
        *tail = group;
        if ( layer::group_depth(layer->groups) > MAX_LAYER_GROUP_DEPTH ) { return false; }
        LayerEffect** effect_tail = &group->effects;
        for ( i64 j = 0; j < effects; ++j ) {
            LayerEffect* effect = arena_alloc_elem(arena, LayerEffect);
            *effect = {};
            if ( !fread_checked(&effect->type, sizeof(effect->type), 1, fd)
                 || !fread_checked(&effect->enabled, sizeof(effect->enabled), 1, fd)
                 || effect->type != LayerEffectType_BLUR
                 || !fread_checked(&effect->blur.original_scale, sizeof(i32), 1, fd)
                 || !fread_checked(&effect->blur.kernel_size, sizeof(i32), 1, fd)
                 || effect->blur.original_scale <= 0 || effect->blur.kernel_size < 0 ) { return false; }
            *effect_tail = effect;
            effect_tail = &effect->next;
        }
    }
    for ( i64 i = 0; i < layer->strokes.count; ++i ) {
        Stroke* stroke = get(&layer->strokes, i);
        if ( !fread_checked(&stroke->group_id, sizeof(stroke->group_id), 1, fd)
             || (stroke->group_id && !layer::find_group(layer->groups, stroke->group_id)) ) { return false; }
    }
    return true;
}

static constexpr i64 LEGACY_RESOLUTION_FACTOR = MLT_RESOLUTION_DEEP;

enum LegacyResolutionResult
{
    LegacyResolution_OK,
    LegacyResolution_OUT_OF_RANGE,
    LegacyResolution_NOT_FRESHLY_LOADED,
};

static bool
legacy_resolution_fits(i64 value)
{
    return value >= INT64_MIN / LEGACY_RESOLUTION_FACTOR
           && value <= INT64_MAX / LEGACY_RESOLUTION_FACTOR;
}

static LegacyResolutionResult
rescale_legacy_effects(LayerEffect* effects, bool apply)
{
    for ( LayerEffect* effect = effects; effect; effect = effect->next ) {
        if ( effect->type != LayerEffectType_BLUR
             || effect->blur.original_scale <= 0
             || effect->blur.original_scale > INT32_MAX / LEGACY_RESOLUTION_FACTOR ) {
            return LegacyResolution_OUT_OF_RANGE;
        }
        if ( apply ) { effect->blur.original_scale *= (i32)LEGACY_RESOLUTION_FACTOR; }
    }
    return LegacyResolution_OK;
}

static LegacyResolutionResult
rescale_legacy_groups(LayerGroup* groups, bool apply, int depth = 1)
{
    if ( groups && depth > MAX_LAYER_GROUP_DEPTH ) { return LegacyResolution_OUT_OF_RANGE; }
    for ( LayerGroup* group = groups; group; group = group->next ) {
        LegacyResolutionResult result = rescale_legacy_effects(group->effects, apply);
        if ( result != LegacyResolution_OK ) { return result; }
        result = rescale_legacy_groups(group->children, apply, depth + 1);
        if ( result != LegacyResolution_OK ) { return result; }
    }
    return LegacyResolution_OK;
}

// Only call during loading, before any render handles or selection/redo state exist.
// With apply == false, only checks whether the conversion can succeed.
static LegacyResolutionResult
rescale_loaded_legacy_canvas(CanvasState* canvas, CanvasView* view, Brush* brushes, int brush_count, bool apply = true)
{
    if ( !canvas || !view || brush_count < 0 || (brush_count && !brushes)
         || canvas->redo_stack.count || canvas->stroke_graveyard.count ) {
        return LegacyResolution_NOT_FRESHLY_LOADED;
    }
    if ( view->scale <= 0 || view->scale > INT32_MAX / LEGACY_RESOLUTION_FACTOR
         || !legacy_resolution_fits(view->pan_center.x)
         || !legacy_resolution_fits(view->pan_center.y) ) {
        return LegacyResolution_OUT_OF_RANGE;
    }
    for ( int i = 0; i < brush_count; ++i ) {
        if ( brushes[i].radius < 0 || !legacy_resolution_fits(brushes[i].radius) ) {
            return LegacyResolution_OUT_OF_RANGE;
        }
    }
    for ( i64 i = 0; i < canvas->bookmarks.count; ++i ) {
        const ViewBookmark& bookmark = canvas->bookmarks[i];
        if ( !legacy_resolution_fits(bookmark.center.x) || !legacy_resolution_fits(bookmark.center.y) ) {
            return LegacyResolution_OUT_OF_RANGE;
        }
    }
    for ( i64 i = 0; i < canvas->flight_path.count; ++i ) {
        const FlightPathKeyframe& keyframe = canvas->flight_path[i];
        if ( !legacy_resolution_fits(keyframe.center.x) || !legacy_resolution_fits(keyframe.center.y) ) {
            return LegacyResolution_OUT_OF_RANGE;
        }
    }
    for ( i64 i = 0; i < canvas->masks.count; ++i ) {
        const StrokeMask* mask = canvas->masks[i];
        for ( i32 p = 0; p < mask->count; ++p ) {
            if ( !legacy_resolution_fits(mask->points[p].x) || !legacy_resolution_fits(mask->points[p].y) ) {
                return LegacyResolution_OUT_OF_RANGE;
            }
        }
    }
    for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) {
        LegacyResolutionResult result = rescale_legacy_effects(layer->effects, false);
        if ( result != LegacyResolution_OK ) { return result; }
        result = rescale_legacy_groups(layer->groups, false);
        if ( result != LegacyResolution_OK ) { return result; }
        i64 remaining = layer->strokes.count;
        if ( remaining < 0 ) { return LegacyResolution_NOT_FRESHLY_LOADED; }
        for ( StrokeBucket* bucket = &layer->strokes.root; bucket && remaining; bucket = bucket->next ) {
            i64 count = min(remaining, (i64)STROKELIST_BUCKET_COUNT);
            for ( i64 s = 0; s < count; ++s ) {
                Stroke* stroke = &bucket->data[s];
                if ( stroke->render_handle ) { return LegacyResolution_NOT_FRESHLY_LOADED; }
                if ( stroke->num_points <= 0 || !stroke->points || stroke->brush.radius < 0
                     || !legacy_resolution_fits(stroke->brush.radius) ) {
                    return LegacyResolution_OUT_OF_RANGE;
                }
                i64 radius = stroke->brush.radius * LEGACY_RESOLUTION_FACTOR;
                for ( i32 i = 0; i < stroke->num_points; ++i ) {
                    v2l point = stroke->points[i];
                    if ( !legacy_resolution_fits(point.x) || !legacy_resolution_fits(point.y) ) {
                        return LegacyResolution_OUT_OF_RANGE;
                    }
                    point.x *= LEGACY_RESOLUTION_FACTOR;
                    point.y *= LEGACY_RESOLUTION_FACTOR;
                    if ( point.x < INT64_MIN + radius || point.x > INT64_MAX - radius
                         || point.y < INT64_MIN + radius || point.y > INT64_MAX - radius ) {
                        return LegacyResolution_OUT_OF_RANGE;
                    }
                }
            }
            remaining -= count;
        }
        if ( remaining ) { return LegacyResolution_NOT_FRESHLY_LOADED; }
    }
    if ( !apply ) { return LegacyResolution_OK; }

    view->scale *= LEGACY_RESOLUTION_FACTOR;
    view->pan_center.x *= LEGACY_RESOLUTION_FACTOR;
    view->pan_center.y *= LEGACY_RESOLUTION_FACTOR;
    for ( int i = 0; i < brush_count; ++i ) { brushes[i].radius *= LEGACY_RESOLUTION_FACTOR; }
    for ( i64 i = 0; i < canvas->bookmarks.count; ++i ) {
        ViewBookmark& bookmark = canvas->bookmarks[i];
        bookmark.center.x *= LEGACY_RESOLUTION_FACTOR;
        bookmark.center.y *= LEGACY_RESOLUTION_FACTOR;
        // Out-of-range scales are clamped when the bookmark is used.
        if ( bookmark.scale > 0 && bookmark.scale <= INT64_MAX / LEGACY_RESOLUTION_FACTOR ) {
            bookmark.scale *= LEGACY_RESOLUTION_FACTOR;
        }
    }
    for ( i64 i = 0; i < canvas->flight_path.count; ++i ) {
        FlightPathKeyframe& keyframe = canvas->flight_path[i];
        keyframe.center.x *= LEGACY_RESOLUTION_FACTOR;
        keyframe.center.y *= LEGACY_RESOLUTION_FACTOR;
        if ( keyframe.scale > 0 && keyframe.scale <= INT64_MAX / LEGACY_RESOLUTION_FACTOR ) {
            keyframe.scale *= LEGACY_RESOLUTION_FACTOR;
        }
    }
    for ( i64 i = 0; i < canvas->masks.count; ++i ) {
        // Masks are only shared by freshly loaded strokes here, so rescaling in place is safe.
        StrokeMask* mask = canvas->masks[i];
        for ( i32 p = 0; p < mask->count; ++p ) {
            mask->points[p].x *= LEGACY_RESOLUTION_FACTOR;
            mask->points[p].y *= LEGACY_RESOLUTION_FACTOR;
        }
        mask->bounds.left *= LEGACY_RESOLUTION_FACTOR;
        mask->bounds.right *= LEGACY_RESOLUTION_FACTOR;
        mask->bounds.top *= LEGACY_RESOLUTION_FACTOR;
        mask->bounds.bottom *= LEGACY_RESOLUTION_FACTOR;
    }
    for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) {
        rescale_legacy_effects(layer->effects, true);
        rescale_legacy_groups(layer->groups, true);
        i64 remaining = layer->strokes.count;
        for ( StrokeBucket* bucket = &layer->strokes.root; bucket; bucket = bucket->next ) {
            bucket->bounding_rect = rect_without_size();
            i64 count = min(remaining, (i64)STROKELIST_BUCKET_COUNT);
            for ( i64 i = 0; i < count; ++i ) {
                Stroke* stroke = &bucket->data[i];
                stroke->brush.radius *= LEGACY_RESOLUTION_FACTOR;
                for ( i32 p = 0; p < stroke->num_points; ++p ) {
                    stroke->points[p].x *= LEGACY_RESOLUTION_FACTOR;
                    stroke->points[p].y *= LEGACY_RESOLUTION_FACTOR;
                }
                stroke->bounding_rect = bounding_box_for_stroke(stroke);
                bucket->bounding_rect = rect_union(bucket->bounding_rect, stroke->bounding_rect);
            }
            remaining -= count;
        }
    }
    return LegacyResolution_OK;
}

static bool
persist_files_equal(PATH_CHAR* a, PATH_CHAR* b)
{
    FILE* fa = platform_fopen(a, TO_PATH_STR("rb"));
    FILE* fb = platform_fopen(b, TO_PATH_STR("rb"));
    bool equal = fa && fb;
    static u8 buffer_a[1 << 16];
    static u8 buffer_b[1 << 16];
    while ( equal ) {
        size_t na = fread(buffer_a, 1, sizeof(buffer_a), fa);
        size_t nb = fread(buffer_b, 1, sizeof(buffer_b), fb);
        if ( na != nb || memcmp(buffer_a, buffer_b, na) != 0 || ferror(fa) || ferror(fb) ) { equal = false; }
        if ( na == 0 ) { break; }
    }
    if ( fa ) { fclose(fa); }
    if ( fb ) { fclose(fb); }
    return equal;
}

static void
persist_remove_file(PATH_CHAR* path)
{
#if defined(_WIN32)
    _wremove(path);
#else
    remove(path);
#endif
}

static bool
persist_copy_file(PATH_CHAR* src, PATH_CHAR* dest)
{
    PATH_CHAR tmp[MAX_PATH] = {};
    PATH_SNPRINTF(tmp, MAX_PATH, TO_PATH_STR("%s.tmp_%d"), dest, (int)getpid());
    FILE* in = platform_fopen(src, TO_PATH_STR("rb"));
    FILE* out = in ? platform_fopen(tmp, TO_PATH_STR("wb")) : NULL;
    bool ok = in && out;
    static u8 buffer[1 << 16];
    while ( ok ) {
        size_t n = fread(buffer, 1, sizeof(buffer), in);
        if ( ferror(in) || (n && fwrite(buffer, 1, n, out) != n) ) { ok = false; }
        if ( n == 0 ) { break; }
    }
    if ( in ) { fclose(in); }
    if ( out && fclose(out) != 0 ) { ok = false; }
    if ( out && !ok ) { persist_remove_file(tmp); }
    return ok && platform_move_file(tmp, dest);
}

static bool
persist_path_exists(PATH_CHAR* path)
{
    FILE* f = platform_fopen(path, TO_PATH_STR("rb"));
    if ( f ) { fclose(f); }
    return f != NULL;
}

// Copies the legacy file next to itself before upgrading. Reuses an identical existing backup.
static bool
backup_legacy_resolution_file(PATH_CHAR* path, PATH_CHAR* backup)
{
    size_t len = PATH_STRLEN(path);
    if ( len + 32 >= MAX_PATH ) { return false; }
    PATH_CHAR base[MAX_PATH] = {};
    PATH_STRNCPY(base, path, MAX_PATH - 1);
    if ( len > 4 && base[len - 4] == '.' && PATH_TOLOWER(base[len - 3]) == 'm'
         && PATH_TOLOWER(base[len - 2]) == 'l' && PATH_TOLOWER(base[len - 1]) == 't' ) {
        base[len - 4] = 0;
    }
    for ( int i = 1; i < 100; ++i ) {
        if ( i == 1 ) { PATH_SNPRINTF(backup, MAX_PATH, TO_PATH_STR("%s.pre-deep-zoom.mlt"), base); }
        else { PATH_SNPRINTF(backup, MAX_PATH, TO_PATH_STR("%s.pre-deep-zoom-%d.mlt"), base, i); }
        backup[MAX_PATH - 1] = 0;
        if ( persist_path_exists(backup) ) {
            if ( persist_files_equal(path, backup) ) { return true; }
            continue;
        }
        return persist_copy_file(path, backup) && persist_files_equal(path, backup);
    }
    return false;
}

static void
open_in_legacy_resolution(b32 interactive, char const* reason)
{
    milton_log("Opening canvas in legacy zoom mode: %s\n", reason);
    if ( interactive ) {
        char msg[1024];
        snprintf(msg, sizeof(msg),
                 "%s\n\nThe drawing will open in legacy zoom mode. It keeps its previous zoom limit "
                 "and file format, and its artwork is unchanged.", reason);
        platform_dialog(msg, "Legacy zoom");
    }
}

// Converts a freshly loaded legacy-resolution canvas to deep resolution, or leaves it in legacy mode.
static void
upgrade_loaded_legacy_resolution(Milton* milton, b32 interactive)
{
    if ( interactive
         && !platform_dialog_yesno("This drawing uses Milton's previous coordinate resolution.\n\n"
                                   "Upgrade it to allow zooming 256x closer? A backup copy of the original "
                                   "file is saved next to it first. Older versions of Milton won't be able "
                                   "to open the upgraded drawing.\n\n"
                                   "Choose No to keep it in legacy zoom mode.",
                                   "Deep zoom upgrade") ) {
        milton_log("Deep zoom upgrade declined; using legacy zoom mode.\n");
        return;
    }
    LegacyResolutionResult check = rescale_loaded_legacy_canvas(milton->canvas, milton->view,
                                                                milton->brushes, BrushEnum_COUNT, false);
    if ( check != LegacyResolution_OK ) {
        open_in_legacy_resolution(interactive, "This drawing has coordinates or sizes too large to upgrade for deep zoom.");
        return;
    }
    PATH_CHAR backup[MAX_PATH] = {};
    if ( !backup_legacy_resolution_file(milton->persist->mlt_file_path, backup) ) {
        open_in_legacy_resolution(interactive, "A backup of the original drawing could not be saved, so it was not upgraded for deep zoom.");
        return;
    }
    LegacyResolutionResult result = rescale_loaded_legacy_canvas(milton->canvas, milton->view,
                                                                 milton->brushes, BrushEnum_COUNT);
    mlt_assert(result == LegacyResolution_OK);
    if ( result != LegacyResolution_OK ) {
        open_in_legacy_resolution(interactive, "The drawing could not be upgraded for deep zoom.");
        return;
    }
    milton->persist->coordinate_resolution = MLT_RESOLUTION_DEEP;
    milton->persist->mlt_binary_version = MLT_VERSION_WIDE_BRUSH;
    milton_log("Upgraded canvas to deep zoom resolution.\n");
}

static bool
read_stroke_masks_footer(CanvasState* canvas, FILE* fd, b32 chained)
{
    i32 mask_count = 0;
    if ( !fread_checked(&mask_count, sizeof(mask_count), 1, fd) || mask_count <= 0 || mask_count > (1 << 20) ) {
        return false;
    }
    i64 first = canvas->masks.count;
    for ( i32 m = 0; m < mask_count; ++m ) {
        i32 count = 0;
        i32 parent = -1;
        u32 flags = 0;
        if ( !fread_checked(&count, sizeof(count), 1, fd) || count < 3 || count > MAX_STROKE_MASK_POINTS ) {
            return false;
        }
        if ( chained && (!fread_checked(&parent, sizeof(parent), 1, fd) || !fread_checked(&flags, sizeof(flags), 1, fd)
                         || parent < -1 || parent >= m || (flags & ~1u)) ) {
            return false;
        }
        StrokeMask* parent_mask = parent >= 0 ? canvas->masks[first + parent] : NULL;
        if ( parent_mask && parent_mask->depth >= STROKE_MASK_MAX_DEPTH ) { return false; }
        v2l* points = (v2l*)mlt_calloc((size_t)count, sizeof(v2l), "Persist");
        if ( !points ) { return false; }
        bool read = fread_checked(points, sizeof(v2l), (size_t)count, fd);
        StrokeMask* mask = read ? stroke_mask_create(points, count) : NULL;
        mlt_free(points, "Persist");
        if ( !mask ) { return false; }
        mask->inverted = (flags & 1u) != 0;
        mask->parent = parent_mask;
        mask->depth = parent_mask ? parent_mask->depth + 1 : 1;
        push(&canvas->masks, mask);
    }
    i64 entry_count = 0;
    if ( !fread_checked(&entry_count, sizeof(entry_count), 1, fd) || entry_count < 0 ) { return false; }
    Layer* layer = NULL;
    for ( i64 e = 0; e < entry_count; ++e ) {
        i32 layer_id = 0;
        i64 stroke_index = 0;
        i32 mask_index = 0;
        if ( !fread_checked(&layer_id, sizeof(layer_id), 1, fd)
             || !fread_checked(&stroke_index, sizeof(stroke_index), 1, fd)
             || !fread_checked(&mask_index, sizeof(mask_index), 1, fd)
             || mask_index < 0 || mask_index >= mask_count ) {
            return false;
        }
        if ( !layer || layer->id != layer_id ) {
            for ( layer = canvas->root_layer; layer && layer->id != layer_id; layer = layer->next ) {}
        }
        if ( !layer || stroke_index < 0 || stroke_index >= layer->strokes.count ) { return false; }
        get(&layer->strokes, stroke_index)->mask = canvas->masks[first + mask_index];
    }
    return true;
}

void
milton_load(Milton* milton, b32 confirm_upgrade, b32 upgrade_resolution)
{
    // Declare variables here to silence compiler warnings about using GOTO.
    i32 history_count = 0;
    i32 num_layers = 0;
    i32 saved_working_layer_id = 0;
    int err = 0;

    i32 layer_guid = 0;
    ColorButton* btn = NULL;
    MiltonGui* gui = NULL;
    auto saved_size = milton->view->screen_size;

    milton_log("Loading file %s\n", milton->persist->mlt_file_path);
    // Reset the canvas.
    milton_reset_canvas(milton);
    // Files without a resolution tag use legacy coordinates.
    milton->persist->coordinate_resolution = MLT_RESOLUTION_LEGACY;

    CanvasState* canvas = milton->canvas;
#define READ(address, size, num, fd) do { ok = fread_checked(address,size,num,fd); if (!ok){ goto END; } } while(0)

    // Unload gpu data if the strokes have been cooked.
    gpu_free_strokes(milton->renderer, milton->canvas);
    mlt_assert(milton->persist->mlt_file_path);
    FILE* fd = platform_fopen(milton->persist->mlt_file_path, TO_PATH_STR("rb"));
    b32 ok = true;  // fread check
    b32 handled = false;  // when ok==false but we don't need to prompt a scary message.

    if ( fd ) {
        u32 milton_binary_version = (u32)-1;
        u32 milton_magic = (u32)-1;
        READ(&milton_magic, sizeof(u32), 1, fd);
        READ(&milton_binary_version, sizeof(u32), 1, fd);

        if (ok) {
            if ( milton_binary_version < MILTON_MINOR_VERSION ) {
                if ( !confirm_upgrade || platform_dialog_yesno ("This file will be updated to the new version of Milton. Older versions won't be able to open it. Is this OK?", "File format change") ) {
                    milton->persist->mlt_binary_version = MILTON_MINOR_VERSION;
                    milton_log("Updating this file to latest mlt version.\n");
                } else {
                    ok = false;
                    handled = true;
                    goto END;
                }
            } else {
                milton->persist->mlt_binary_version = milton_binary_version;
            }
        }

        if ( milton_binary_version > MLT_VERSION_WIDE_BRUSH ) {
            platform_dialog("This file was created with a newer version of Milton.", "Could not open.");

            // Stop loading, but exit without prompting.
            ok = false;
            handled = true;
            goto END;
        }

        if ( milton_binary_version >= MLT_VERSION_WIDE_BRUSH ) {
            u32 resolution = 0;
            READ(&resolution, sizeof(resolution), 1, fd);
            if ( resolution != MLT_RESOLUTION_LEGACY && resolution != MLT_RESOLUTION_DEEP ) {
                milton_log("Unsupported canvas coordinate resolution %u.\n", resolution);
                platform_dialog("This canvas uses an unsupported coordinate resolution.", "Could not open.");
                ok = false;
                handled = true;
                goto END;
            }
            milton->persist->coordinate_resolution = resolution;
        }

        if ( milton_binary_version >= 9 ) {
            // Defaults
            *milton->view = {};

            READ(&milton->view->size, sizeof(u32), 1, fd); // Read size.
            if (milton->view->size > sizeof(CanvasView)) {
                ok = false;
                handled = true;
                goto END;
            }
            READ((u8*)milton->view + offsetof(CanvasView, screen_size),
                milton->view->size - sizeof(u32),
                1,
                fd);  // Rest of the struct.

            milton->view->size = sizeof(CanvasView);
        }
        else if ( milton_binary_version >= 4 && milton_binary_version < 9) {
            init_view(milton->view, milton->settings->background_color, milton->view->screen_size.x, milton->view->screen_size.y, MILTON_DEFAULT_SCALE); // defaults

            size_t bytes_offset = offsetof(CanvasView, screen_size);

            READ((u8*)milton->view + bytes_offset, sizeof(CanvasViewPreV9), 1, fd);

            // Patch angle, which was stomped by the old num_layers member, which we don't use anymore.
            milton->view->angle = 0.0f;
        } else {
            CanvasViewPreV4 legacy_view = {};
            READ(&legacy_view, sizeof(CanvasViewPreV4), 1, fd);
            milton->view->screen_size = legacy_view.screen_size;
            milton->view->scale = legacy_view.scale;
            milton->view->zoom_center = legacy_view.zoom_center;
            milton->view->pan_center = VEC2L(legacy_view.pan_center * -1);
            milton->view->background_color = legacy_view.background_color;
            milton->view->working_layer_id = legacy_view.working_layer_id;
            milton->view->angle = 0.0f;
        }

        // The screen size might hurt us.
        milton->view->screen_size = saved_size;

        // The process of loading changes state. working_layer_id changes when creating layers.
        saved_working_layer_id = milton->view->working_layer_id;

        if ( milton_magic != MILTON_MAGIC_NUMBER ) {
            platform_dialog("MLT file could not be loaded. Magic number mismatch.", "Problem");
            milton_unset_last_canvas_fname();
            ok = false;
            goto END;
        }

        num_layers = 0;
        READ(&num_layers, sizeof(i32), 1, fd);
        READ(&layer_guid, sizeof(i32), 1, fd);

        for ( int layer_i = 0; ok && layer_i < num_layers; ++layer_i ) {
            i32 len = 0;
            READ(&len, sizeof(i32), 1, fd);

            if ( len > MAX_LAYER_NAME_LEN ) {
                milton_log("Corrupt file. Layer name is too long.\n");
                ok = false;
                goto END;
            }

            if (ok) { milton_new_layer(milton); }

            Layer* layer = milton->canvas->working_layer;

            READ(layer->name, sizeof(char), (size_t)len, fd);

            READ(&layer->id, sizeof(i32), 1, fd);
            READ(&layer->flags, sizeof(layer->flags), 1, fd);

            if ( ok ) {
                i32 num_strokes = 0;
                READ(&num_strokes, sizeof(i32), 1, fd);

                for ( i32 stroke_i = 0; ok && stroke_i < num_strokes; ++stroke_i ) {
                    Stroke stroke = {};

                    stroke.id = milton->canvas->stroke_id_count++;

                    if ( milton_binary_version < 7 ) {
                        BrushPreV7 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        restore_brush_pre_v7(&stroke.brush, saved);

                        // Previous versions used a magic value for the eraser.
                        v4f k_eraser_color = {23,34,45,56};

                        if (stroke.brush.color == k_eraser_color) {
                            stroke.flags |= StrokeFlag_ERASER;
                        }
                        stroke.brush.hardness = 10.0f;
                    }
                    else if ( milton_binary_version < 8 ) {
                        BrushPreV8 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        restore_brush_pre_v8(&stroke.brush, saved);
                        READ(&stroke.flags, sizeof(stroke.flags), 1, fd);
                        stroke.brush.hardness = 2.0f;
                    }
                    else {
                        if (!read_brushes(&stroke.brush, 1, fd, milton_binary_version)) {
                            ok = false;
                            goto END;
                        }
                        READ(&stroke.flags, sizeof(stroke.flags), 1, fd);
                    }

                    READ(&stroke.num_points, sizeof(i32), 1, fd);

                    if ( stroke.num_points > STROKE_MAX_POINTS || stroke.num_points <= 0 ) {
                        milton_log("ERROR: File has a stroke with %d points\n",
                                   stroke.num_points);
                        // Older versions have a possible off-by-one bug here.
                        if (stroke.num_points == STROKE_MAX_POINTS)  {
                            stroke.points = arena_alloc_array(&canvas->arena, stroke.num_points, v2l);
                            READ(stroke.points, sizeof(v2l), (size_t)stroke.num_points, fd);
                            stroke.pressures = arena_alloc_array(&canvas->arena, stroke.num_points, f32);
                            READ(stroke.pressures, sizeof(f32), (size_t)stroke.num_points, fd);
                            READ(&stroke.layer_id, sizeof(i32), 1, fd);
#if STROKE_DEBUG_VIZ
                            stroke.debug_flags = arena_alloc_array(&canvas->arena, stroke.num_points, int);
#endif

                            stroke.bounding_rect = bounding_box_for_stroke(&stroke);

                            layer::layer_push_stroke(layer, stroke);
                        } else {
                            ok = false;
                            goto END;
                        }
                    } else {
                        if ( milton_binary_version >= 4 ) {
                            stroke.points = arena_alloc_array(&canvas->arena, stroke.num_points, v2l);
                            READ(stroke.points, sizeof(v2l), (size_t)stroke.num_points, fd);
                        } else {
                            stroke.points = arena_alloc_array(&canvas->arena, stroke.num_points, v2l);
                            v2i* points_32bit = (v2i*)mlt_calloc((size_t)stroke.num_points, sizeof(v2i), "Persist");

                            READ(points_32bit, sizeof(v2i), (size_t)stroke.num_points, fd);
                            for (int i = 0; i < stroke.num_points; ++i) {
                                stroke.points[i] = VEC2L(points_32bit[i]);
                            }
                        }
#if STROKE_DEBUG_VIZ
                        stroke.debug_flags = arena_alloc_array(&canvas->arena, stroke.num_points, int);
#endif
                        stroke.pressures = arena_alloc_array(&canvas->arena, stroke.num_points, f32);
                        READ(stroke.pressures, sizeof(f32), (size_t)stroke.num_points, fd);
                        READ(&stroke.layer_id, sizeof(i32), 1, fd);
                        if ( milton_binary_version >= 13 ) {
                            i32 angle_count = 0;
                            READ(&angle_count, sizeof(angle_count), 1, fd);
                            if ( angle_count != 0 && angle_count != stroke.num_points ) {
                                milton_log("ERROR: Invalid stroke angle count %d\n", angle_count);
                                ok = false;
                                goto END;
                            }
                            if ( angle_count ) {
                                stroke.angles = arena_alloc_array(&canvas->arena, angle_count, f32);
                                READ(stroke.angles, sizeof(f32), (size_t)angle_count, fd);
                                for ( i32 ai = 0; ai < angle_count; ++ai ) {
                                    f32 angle = stroke.angles[ai];
                                    if ( angle != angle || angle < -1000.0f || angle > 1000.0f ) {
                                        milton_log("ERROR: Invalid stroke angle\n");
                                        ok = false;
                                        goto END;
                                    }
                                }
                            }
                        }
                        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
                        layer::layer_push_stroke(layer, stroke);
                    }
                }

                // Pressure opacity is a live tool option, not a property to inherit from saved paint.
                if (layer->id == saved_working_layer_id) {
                    i64 stroke_count = count(&layer->strokes);
                    if (stroke_count > 0) {
                        u32 pressure_flag = milton->working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY;
                        milton->working_stroke.flags = (layer->strokes[ stroke_count - 1]->flags
                                                       & ~(StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_FILL)) | pressure_flag;
                    }
                }
            }

            if ( milton_binary_version >= 4 ) {
                i64 num_effects = 0;
                READ(&num_effects, sizeof(num_effects), 1, fd);
                if ( num_effects > 0 ) {
                    LayerEffect** e = &layer->effects;
                    for ( i64 i = 0; i < num_effects; ++i ) {
                        mlt_assert(*e == NULL);
                        *e = arena_alloc_elem(&canvas->arena, LayerEffect);
                        READ(&(*e)->type, sizeof((*e)->type), 1, fd);
                        READ(&(*e)->enabled, sizeof((*e)->enabled), 1, fd);
                        switch ((*e)->type) {
                            case LayerEffectType_BLUR: {
                                READ(&(*e)->blur.original_scale, sizeof((*e)->blur.original_scale), 1, fd);
                                READ(&(*e)->blur.kernel_size, sizeof((*e)->blur.kernel_size), 1, fd);
                            } break;
                        }
                        e = &(*e)->next;
                    }
                }
            }
            if ( milton_binary_version >= 11 && !read_layer_groups(layer, &canvas->arena, fd) ) {
                milton_log("Corrupt isolated layer groups in canvas.\n");
                ok = false;
                goto END;
            }
        }
        milton->view->working_layer_id = saved_working_layer_id;

        if ( milton_binary_version >= 5 ) {
            v3f rgb;
            READ(&rgb, sizeof(v3f), 1, fd);
            gui_picker_from_rgb(&milton->gui->picker, rgb);
        } else {
            READ(&milton->gui->picker.data, sizeof(PickerData), 1, fd);
        }


        // Buttons
        {
            i32 button_count = 0;
            gui = milton->gui;
            btn = gui->picker.color_buttons;

            READ(&button_count, sizeof(i32), 1, fd);
            for ( i32 i = 0; i < button_count; ++i ) {
                v4f rgba;
                READ(&rgba, sizeof(rgba), 1, fd);
                if ( btn ) {
                    btn->rgba = rgba;
                    btn = btn->next;
                }
            }
            for ( ColorButton* clear = btn; clear; clear = clear->next ) {
                clear->rgba = {};
            }
        }

        // Brush
        if ( milton_binary_version >= 2 && milton_binary_version <= 5  ) {
            // PEN, ERASER
            for (int i = 0; i < 2; ++i) {
                BrushPreV7 saved = {};
                READ(&saved, sizeof(saved), 1, fd);
                restore_brush_pre_v7(&milton->brushes[i], saved);
            }
            // Sizes
            READ(&milton->brush_sizes, sizeof(i32), 2, fd);
        }
        else if ( milton_binary_version > 5 ) {
            u16 num_brushes = 0;
            READ(&num_brushes, sizeof(u16), 1, fd);
            if ( num_brushes > BrushEnum_COUNT
                 || (milton_binary_version >= MLT_VERSION_WIDE_BRUSH && num_brushes != BrushEnum_COUNT) ) {
                milton_log("Error loading file: invalid brush count: %d\n", num_brushes);
                ok = false;
                goto END;
            }
            if ( milton_binary_version < 7 ) {
                for (int i = 0; i < num_brushes; ++i) {
                    milton->brushes[i] = default_brush();
                    BrushPreV7 saved = {};
                    READ(&saved, sizeof(saved), 1, fd);
                    restore_brush_pre_v7(&milton->brushes[i], saved);
                }
            }
            else if (milton_binary_version < 8) {
                for (int i = 0; i < num_brushes; ++i) {
                    milton->brushes[i] = default_brush();
                    BrushPreV8 saved = {};
                    READ(&saved, sizeof(saved), 1, fd);
                    restore_brush_pre_v8(&milton->brushes[i], saved);
                }
            }
            else {
                if (!read_brushes(milton->brushes, num_brushes, fd, milton_binary_version)) {
                    ok = false;
                    goto END;
                }

            }

            READ(&milton->brush_sizes, sizeof(i32), num_brushes, fd);
        }

        history_count = 0;
        READ(&history_count, sizeof(history_count), 1, fd);
        reset(&milton->canvas->history);
        reserve(&milton->canvas->history, history_count);
        READ(milton->canvas->history.data, sizeof(*milton->canvas->history.data), (size_t)history_count, fd);
        milton->canvas->history.count = history_count;

        // MLT 3
        // Layer alpha
        if ( milton_binary_version >= 3 ) {
            Layer* l = milton->canvas->root_layer;
            for ( i64 i = 0; ok && i < num_layers; ++i ) {
                mlt_assert(l != NULL);
                READ(&l->alpha, sizeof(l->alpha), 1, fd);
                l = l->next;
            }
        } else {
            for ( Layer* l = milton->canvas->root_layer; l != NULL; l = l->next ) {
                l->alpha = 1.0f;
            }
        }

        // MLT 10
        // Grid sizes
        if ( milton_binary_version >= 10 ) {
          READ(&milton->grid_rows, sizeof(milton->grid_rows), 1, fd);
          READ(&milton->grid_columns, sizeof(milton->grid_columns), 1, fd);
        }

        // Keep the five original swatches in place so older builds can still open the canvas.
        {
            u32 magic = 0;
            size_t read = fread(&magic, 1, sizeof(magic), fd);
            if ( read == sizeof(magic) && magic == PICKER_HISTORY_FOOTER_MAGIC ) {
                ColorButton* extra = milton->gui->picker.color_buttons;
                for ( i32 i = 0; i < LEGACY_PICKER_HISTORY_COUNT; ++i ) { extra = extra->next; }
                for ( ; extra; extra = extra->next ) {
                    READ(&extra->rgba, sizeof(v4f), 1, fd);
                }
            } else if ( ferror(fd) ) {
                ok = false;
            }
        }
        if ( milton_binary_version >= 12 ) {
            u32 magic = 0;
            i32 count = 0;
            READ(&magic, sizeof(magic), 1, fd);
            READ(&count, sizeof(count), 1, fd);
            if ( magic != BACKGROUND_HISTORY_FOOTER_MAGIC || count < 0 || count > MAX_BACKGROUND_HISTORY ) {
                milton_log("Invalid background color history footer.\n");
                ok = false;
                goto END;
            }
            reserve(&canvas->background_changes, count);
            READ(canvas->background_changes.data, sizeof(BackgroundColorChange), (size_t)count, fd);
            canvas->background_changes.count = count;
            for ( i32 i = 0; i < count; ++i ) {
                BackgroundColorChange& change = canvas->background_changes[i];
                for ( int channel = 0; channel < 3; ++channel ) {
                    if ( !(change.before.d[channel] >= 0 && change.before.d[channel] <= 1)
                         || !(change.after.d[channel] >= 0 && change.after.d[channel] <= 1) ) {
                        milton_log("Invalid background color history value.\n");
                        ok = false;
                        goto END;
                    }
                }
            }
            for ( i64 i = 0; i < canvas->history.count; ++i ) {
                HistoryElement& entry = canvas->history[i];
                if ( entry.type == HistoryElement_BACKGROUND_COLOR
                     && (entry.layer_id < 0 || entry.layer_id >= count) ) {
                    milton_log("Invalid background color history index.\n");
                    ok = false;
                    goto END;
                }
            }

            reset(&canvas->bookmarks);
            u32 footer_magic = 0;
            while ( ok && fread(&footer_magic, 1, sizeof(footer_magic), fd) == sizeof(footer_magic) ) {
              if ( footer_magic == VIEW_BOOKMARKS_FOOTER_MAGIC ) {
                i32 bookmark_count = 0;
                READ(&bookmark_count, sizeof(bookmark_count), 1, fd);
                if ( bookmark_count < 0 || bookmark_count > MAX_VIEW_BOOKMARKS ) {
                    milton_log("Invalid view bookmark footer.\n");
                    ok = false;
                    goto END;
                }
                reserve(&canvas->bookmarks, bookmark_count);
                READ(canvas->bookmarks.data, sizeof(ViewBookmark), (size_t)bookmark_count, fd);
                canvas->bookmarks.count = bookmark_count;
                for ( i32 i = 0; i < bookmark_count; ++i ) {
                    canvas->bookmarks[i].name[VIEW_BOOKMARK_NAME_LEN - 1] = 0;
                }
              } else if ( footer_magic == STROKE_MASKS_FOOTER_MAGIC || footer_magic == STROKE_MASK_CHAINS_FOOTER_MAGIC ) {
                ok = read_stroke_masks_footer(canvas, fd, footer_magic == STROKE_MASK_CHAINS_FOOTER_MAGIC);
                if ( !ok ) {
                    milton_log("Invalid stroke mask footer.\n");
                    goto END;
                }
              } else if ( footer_magic == FLIGHT_PATH_FOOTER_MAGIC
                          || footer_magic == FLIGHT_PATH_V2_FOOTER_MAGIC
                          || footer_magic == FLIGHT_PATH_V3_FOOTER_MAGIC ) {
                i32 keyframe_count = 0;
                double duration = 0.0;
                b32 loop = false;
                READ(&keyframe_count, sizeof(keyframe_count), 1, fd);
                READ(&duration, sizeof(duration), 1, fd);
                READ(&loop, sizeof(loop), 1, fd);
                if ( keyframe_count < 0 || keyframe_count > MAX_FLIGHT_PATH_KEYFRAMES
                     || !(duration >= 0.0 && duration <= 3600.0) || (loop != 0 && loop != 1) ) {
                    milton_log("Invalid flight path footer.\n");
                    ok = false;
                    goto END;
                }
                reserve(&canvas->flight_path, keyframe_count);
                reset(&canvas->flight_path);
                double previous_time = -1.0;
                for ( i32 i = 0; ok && i < keyframe_count; ++i ) {
                    FlightPathKeyframe keyframe = {};
                    if ( footer_magic == FLIGHT_PATH_V3_FOOTER_MAGIC ) {
                        PersistFlightPathKeyframeV3 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        keyframe = restore_flight_path_keyframe(saved);
                    } else if ( footer_magic == FLIGHT_PATH_V2_FOOTER_MAGIC ) {
                        PersistFlightPathKeyframeV2 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        keyframe = restore_flight_path_keyframe(saved);
                    } else {
                        PersistFlightPathKeyframeV1 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        keyframe = restore_flight_path_keyframe(saved);
                    }
                    if ( !isfinite(keyframe.time) || keyframe.time < 0.0 || keyframe.time > 3600.0
                         || keyframe.time < previous_time || keyframe.scale <= 0
                         || !isfinite(keyframe.angle) || (keyframe.flipped != 0 && keyframe.flipped != 1)
                         || (keyframe.flythrough != 0 && keyframe.flythrough != 1)
                         || (keyframe.scene != 0 && keyframe.scene != 1)
                         || (keyframe.flythrough && keyframe.scene) ) {
                        milton_log("Invalid flight path keyframe.\n");
                        ok = false;
                        goto END;
                    }
                    previous_time = keyframe.time;
                    push(&canvas->flight_path, keyframe);
                }
                milton->flight_path->duration = max(duration, 0.1);
                milton->flight_path->loop = loop;
                milton->flight_path->playhead = 0.0;
                milton->flight_path->playing = false;
                milton->flight_path->selected_keyframe = -1;
              } else if ( footer_magic == PERSPECTIVE_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V2_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V3_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V4_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V5_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V6_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V7_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V8_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V9_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V10_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V11_FOOTER_MAGIC
                          || footer_magic == PERSPECTIVE_V12_FOOTER_MAGIC ) {
                PerspectiveState state = {};
                if ( footer_magic == PERSPECTIVE_FOOTER_MAGIC ) {
                    PersistPerspectiveV1 saved = {};
                    READ(&saved, sizeof(saved), 1, fd);
                    state.enabled = saved.enabled;
                    state.snap = saved.snap;
                    state.mode = saved.mode;
                    state.initialized = saved.initialized;
                    state.points[0] = state.points[1] = saved.point;
                    state.initialized_mode = saved.mode;
                } else if ( footer_magic == PERSPECTIVE_V12_FOOTER_MAGIC ) {
                    READ(&state, sizeof(state), 1, fd);
                } else {
                    if ( footer_magic == PERSPECTIVE_V2_FOOTER_MAGIC ) {
                        PersistPerspectiveV2 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                    } else if ( footer_magic == PERSPECTIVE_V3_FOOTER_MAGIC ) {
                        PersistPerspectiveV3 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                    } else if ( footer_magic == PERSPECTIVE_V4_FOOTER_MAGIC ) {
                        PersistPerspectiveV4 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                    } else if ( footer_magic == PERSPECTIVE_V5_FOOTER_MAGIC ) {
                        PersistPerspectiveV5 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                        state.snap_vertical = saved.snap_vertical;
                    } else if ( footer_magic == PERSPECTIVE_V6_FOOTER_MAGIC ) {
                        PersistPerspectiveV6 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                        state.snap_vertical = saved.snap_vertical;
                        state.upward_bias = saved.upward_bias;
                    } else if ( footer_magic == PERSPECTIVE_V7_FOOTER_MAGIC ) {
                        PersistPerspectiveV7 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        state.points[0] = saved.points[0];
                        state.points[1] = saved.points[1];
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                        state.snap_vertical = saved.snap_vertical;
                        state.upward_bias = saved.upward_bias;
                        state.snap_sample_index = saved.snap_sample_index;
                    } else if ( footer_magic == PERSPECTIVE_V8_FOOTER_MAGIC
                                || footer_magic == PERSPECTIVE_V9_FOOTER_MAGIC
                                || footer_magic == PERSPECTIVE_V10_FOOTER_MAGIC ) {
                        PersistPerspectiveV9 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        memcpy(state.points, saved.points, sizeof(saved.points));
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                        state.snap_vertical = saved.snap_vertical;
                        state.upward_bias = saved.upward_bias;
                        state.snap_sample_index = saved.snap_sample_index;
                        if ( footer_magic == PERSPECTIVE_V10_FOOTER_MAGIC ) {
                            float old_depth = 0.75f;
                            READ(&old_depth, sizeof(old_depth), 1, fd);
                        }
                    } else if ( footer_magic == PERSPECTIVE_V11_FOOTER_MAGIC ) {
                        PersistPerspectiveV11 saved = {};
                        READ(&saved, sizeof(saved), 1, fd);
                        state.enabled = saved.enabled;
                        state.snap = saved.snap;
                        state.mode = saved.mode;
                        state.initialized = saved.initialized;
                        memcpy(state.points, saved.points, sizeof(saved.points));
                        state.initialized_mode = saved.initialized_mode;
                        state.axis_horizon_lock = saved.axis_horizon_lock;
                        state.snap_all_tools = saved.snap_all_tools;
                        state.snap_vertical = saved.snap_vertical;
                        state.upward_bias = saved.upward_bias;
                        state.snap_sample_index = saved.snap_sample_index;
                        state.five_point_radius = saved.fisheye_radius_point;
                    } else {
                        READ(&state, sizeof(state), 1, fd);
                    }
                }
                if ( (state.enabled != 0 && state.enabled != 1)
                     || (state.snap != 0 && state.snap != 1)
                     || state.mode < PerspectiveMode_1_POINT
                     || state.mode >= PerspectiveMode_COUNT
                     || (state.initialized != 0 && state.initialized != 1)
                     || (state.axis_horizon_lock != 0 && state.axis_horizon_lock != 1)
                     || (state.snap_all_tools != 0 && state.snap_all_tools != 1)
                     || (state.snap_vertical != 0 && state.snap_vertical != 1)
                     || !(state.upward_bias >= 0.0f && state.upward_bias <= 1.0f)
                     || state.snap_sample_index < 0 || state.snap_sample_index > 3
                     || !(state.horizontal_scalar >= -1.0f && state.horizontal_scalar <= 1.0f)
                     || !(state.vertical_scalar >= -1.0f && state.vertical_scalar <= 1.0f)
                     || (state.initialized_mode < PerspectiveMode_1_POINT
                         || state.initialized_mode >= PerspectiveMode_COUNT) ) {
                    milton_log("Invalid perspective footer.\n");
                    ok = false;
                    goto END;
                }
                if ( footer_magic < PERSPECTIVE_V6_FOOTER_MAGIC ) {
                    state.upward_bias = 0.5f;
                }
                if ( footer_magic < PERSPECTIVE_V7_FOOTER_MAGIC ) {
                    state.snap_sample_index = 1;
                }
                if ( footer_magic < PERSPECTIVE_V12_FOOTER_MAGIC ) {
                    state.horizontal_scalar = state.vertical_scalar = 0.0f;
                    const i64 radius = max((i64)milton->view->scale,
                                            (i64)milton->view->screen_size.w
                                            * milton->view->scale / 4);
                    if ( footer_magic < PERSPECTIVE_V11_FOOTER_MAGIC ) {
                        canvas_add_integral_offset(state.points[0].x, radius,
                                                   &state.five_point_radius.x);
                        state.five_point_radius.y = state.points[0].y;
                    }
                }
                if ( footer_magic < PERSPECTIVE_V8_FOOTER_MAGIC
                     && state.mode == PerspectiveMode_3_POINT ) {
                    state.initialized = false;
                }
                canvas->perspective = state;
                if ( footer_magic >= PERSPECTIVE_V9_FOOTER_MAGIC ) {
                    i32 guide_count = 0;
                    if ( footer_magic == PERSPECTIVE_V9_FOOTER_MAGIC ) {
                        PersistPerspectiveV9 saved_modes[PerspectiveMode_COUNT] = {};
                        READ(saved_modes, sizeof(PersistPerspectiveV9),
                             PerspectiveMode_COUNT, fd);
                        for ( i32 i = 0; i < PerspectiveMode_COUNT; ++i ) {
                            PerspectiveState& target = canvas->perspective_mode_states[i];
                            target = {};
                            target.enabled = saved_modes[i].enabled;
                            target.snap = saved_modes[i].snap;
                            target.mode = saved_modes[i].mode;
                            target.initialized = saved_modes[i].initialized;
                            memcpy(target.points, saved_modes[i].points,
                                   sizeof(saved_modes[i].points));
                            target.initialized_mode = saved_modes[i].initialized_mode;
                            target.axis_horizon_lock = saved_modes[i].axis_horizon_lock;
                            target.snap_all_tools = saved_modes[i].snap_all_tools;
                            target.snap_vertical = saved_modes[i].snap_vertical;
                            target.upward_bias = saved_modes[i].upward_bias;
                            target.snap_sample_index = saved_modes[i].snap_sample_index;
                            target.horizontal_scalar = target.vertical_scalar = 0.0f;
                            perspective_state_migrate_radius(milton, &target);
                        }
                    } else if ( footer_magic == PERSPECTIVE_V10_FOOTER_MAGIC ) {
                        PersistPerspectiveV10 saved_modes[PerspectiveMode_COUNT] = {};
                        READ(saved_modes, sizeof(PersistPerspectiveV10),
                             PerspectiveMode_COUNT, fd);
                        for ( i32 i = 0; i < PerspectiveMode_COUNT; ++i ) {
                            PerspectiveState& target = canvas->perspective_mode_states[i];
                            target = {};
                            memcpy(&target, &saved_modes[i], sizeof(saved_modes[i]));
                            target.horizontal_scalar = target.vertical_scalar = 0.0f;
                            perspective_state_migrate_radius(milton, &target);
                        }
                    } else if ( footer_magic == PERSPECTIVE_V11_FOOTER_MAGIC ) {
                        PersistPerspectiveV11 saved_modes[PerspectiveMode_COUNT] = {};
                        READ(saved_modes, sizeof(PersistPerspectiveV11),
                             PerspectiveMode_COUNT, fd);
                        for ( i32 i = 0; i < PerspectiveMode_COUNT; ++i ) {
                            PerspectiveState& target = canvas->perspective_mode_states[i];
                            target = {};
                            target.enabled = saved_modes[i].enabled;
                            target.snap = saved_modes[i].snap;
                            target.mode = saved_modes[i].mode;
                            target.initialized = saved_modes[i].initialized;
                            memcpy(target.points, saved_modes[i].points, sizeof(target.points));
                            target.initialized_mode = saved_modes[i].initialized_mode;
                            target.axis_horizon_lock = saved_modes[i].axis_horizon_lock;
                            target.snap_all_tools = saved_modes[i].snap_all_tools;
                            target.snap_vertical = saved_modes[i].snap_vertical;
                            target.upward_bias = saved_modes[i].upward_bias;
                            target.snap_sample_index = saved_modes[i].snap_sample_index;
                            target.horizontal_scalar = target.vertical_scalar = 0.0f;
                            target.five_point_radius = saved_modes[i].fisheye_radius_point;
                        }
                    } else {
                        READ(canvas->perspective_mode_states, sizeof(PerspectiveState),
                             PerspectiveMode_COUNT, fd);
                    }
                    READ(&guide_count, sizeof(guide_count), 1, fd);
                    if ( guide_count < 0 || guide_count > MAX_PERSPECTIVE_GUIDES ) {
                        milton_log("Invalid saved perspective guide footer.\n");
                        ok = false;
                        goto END;
                    }
                    reserve(&canvas->perspective_guides, guide_count);
                    canvas->perspective_guides.count = guide_count;
                    if ( footer_magic == PERSPECTIVE_V9_FOOTER_MAGIC ) {
                        PersistPerspectiveGuideV9 saved_guides[MAX_PERSPECTIVE_GUIDES] = {};
                        READ(saved_guides, sizeof(PersistPerspectiveGuideV9),
                             (size_t)guide_count, fd);
                        for ( i32 i = 0; i < guide_count; ++i ) {
                            PerspectiveGuide& guide = canvas->perspective_guides[i];
                            memcpy(guide.name, saved_guides[i].name,
                                   PERSPECTIVE_GUIDE_NAME_LEN);
                            guide.state = {};
                            guide.state.enabled = saved_guides[i].state.enabled;
                            guide.state.snap = saved_guides[i].state.snap;
                            guide.state.mode = saved_guides[i].state.mode;
                            guide.state.initialized = saved_guides[i].state.initialized;
                            memcpy(guide.state.points, saved_guides[i].state.points,
                                   sizeof(saved_guides[i].state.points));
                            guide.state.initialized_mode = saved_guides[i].state.initialized_mode;
                            guide.state.axis_horizon_lock = saved_guides[i].state.axis_horizon_lock;
                            guide.state.snap_all_tools = saved_guides[i].state.snap_all_tools;
                            guide.state.snap_vertical = saved_guides[i].state.snap_vertical;
                            guide.state.upward_bias = saved_guides[i].state.upward_bias;
                            guide.state.snap_sample_index = saved_guides[i].state.snap_sample_index;
                            guide.state.horizontal_scalar = guide.state.vertical_scalar = 0.0f;
                            perspective_state_migrate_radius(milton, &guide.state);
                        }
                    } else if ( footer_magic == PERSPECTIVE_V10_FOOTER_MAGIC ) {
                        PersistPerspectiveGuideV10* saved_guides =
                            (PersistPerspectiveGuideV10*)mlt_calloc(
                                (size_t)guide_count, sizeof(PersistPerspectiveGuideV10), "Persist");
                        READ(saved_guides, sizeof(PersistPerspectiveGuideV10),
                             (size_t)guide_count, fd);
                        for ( i32 i = 0; i < guide_count; ++i ) {
                            PerspectiveGuide& guide = canvas->perspective_guides[i];
                            memcpy(guide.name, saved_guides[i].name,
                                   PERSPECTIVE_GUIDE_NAME_LEN);
                            guide.state = {};
                            memcpy(&guide.state, &saved_guides[i].state,
                                   sizeof(saved_guides[i].state));
                            guide.state.horizontal_scalar = guide.state.vertical_scalar = 0.0f;
                            perspective_state_migrate_radius(milton, &guide.state);
                        }
                        mlt_free(saved_guides, "Persist");
                    } else if ( footer_magic == PERSPECTIVE_V11_FOOTER_MAGIC ) {
                        PersistPerspectiveGuideV11* saved_guides =
                            (PersistPerspectiveGuideV11*)mlt_calloc(
                                (size_t)guide_count, sizeof(PersistPerspectiveGuideV11), "Persist");
                        READ(saved_guides, sizeof(PersistPerspectiveGuideV11),
                             (size_t)guide_count, fd);
                        for ( i32 i = 0; i < guide_count; ++i ) {
                            PerspectiveGuide& guide = canvas->perspective_guides[i];
                            memcpy(guide.name, saved_guides[i].name,
                                   PERSPECTIVE_GUIDE_NAME_LEN);
                            guide.state = {};
                            guide.state.enabled = saved_guides[i].state.enabled;
                            guide.state.snap = saved_guides[i].state.snap;
                            guide.state.mode = saved_guides[i].state.mode;
                            guide.state.initialized = saved_guides[i].state.initialized;
                            memcpy(guide.state.points, saved_guides[i].state.points,
                                   sizeof(guide.state.points));
                            guide.state.initialized_mode = saved_guides[i].state.initialized_mode;
                            guide.state.axis_horizon_lock = saved_guides[i].state.axis_horizon_lock;
                            guide.state.snap_all_tools = saved_guides[i].state.snap_all_tools;
                            guide.state.snap_vertical = saved_guides[i].state.snap_vertical;
                            guide.state.upward_bias = saved_guides[i].state.upward_bias;
                            guide.state.snap_sample_index = saved_guides[i].state.snap_sample_index;
                            guide.state.horizontal_scalar = guide.state.vertical_scalar = 0.0f;
                            guide.state.five_point_radius =
                                saved_guides[i].state.fisheye_radius_point;
                        }
                        mlt_free(saved_guides, "Persist");
                    } else {
                        READ(canvas->perspective_guides.data, sizeof(PerspectiveGuide),
                             (size_t)guide_count, fd);
                    }
                    for ( i32 i = 0; i < guide_count; ++i ) {
                        PerspectiveGuide* guide = &canvas->perspective_guides[i];
                        guide->name[PERSPECTIVE_GUIDE_NAME_LEN - 1] = 0;
                        if ( guide->state.mode < 0 || guide->state.mode >= PerspectiveMode_COUNT
                             || (guide->state.snap_sample_index < 0
                                 || guide->state.snap_sample_index > 3)
                             || !(guide->state.horizontal_scalar >= -1.0f
                                  && guide->state.horizontal_scalar <= 1.0f)
                             || !(guide->state.vertical_scalar >= -1.0f
                                  && guide->state.vertical_scalar <= 1.0f) ) {
                            milton_log("Invalid saved perspective guide configuration.\n");
                            ok = false;
                            goto END;
                        }
                    }
                }
                canvas->perspective_mode_states[canvas->perspective.mode] = canvas->perspective;
              } else {
                milton_log("Ignoring unknown file footer 0x%08x.\n", footer_magic);
                break;
              }
            }
            if ( ferror(fd) ) {
                ok = false;
            }
        }

END:
        err = fclose(fd);
        if ( err != 0 ) { ok = false; }
        if ( ok && milton->persist->coordinate_resolution == MLT_RESOLUTION_DEEP
             && (milton->view->scale < MINIMUM_SCALE || milton->view->scale > INT32_MAX) ) {
            milton_log("Invalid deep-resolution view scale %lld.\n", (long long)milton->view->scale);
            ok = false;
        }
        // Finished loading
        if ( !ok ) {
            if ( !handled ) {
                platform_dialog("Tried to load a corrupt Milton file or there was an error reading from disk.", "Error");
            }
            milton_reset_canvas_and_set_default(milton);
        } else {
            i32 id = milton->view->working_layer_id;
            {  // Use working_layer_id to make working_layer point to the correct thing
                Layer* layer = milton->canvas->root_layer;
                while ( layer ) {
                    if ( layer->id == id ) {
                        milton->canvas->working_layer = layer;
                        break;
                    }
                    layer = layer->next;
                }
            }
            milton->canvas->layer_guid = layer_guid;

            if ( upgrade_resolution && milton->persist->coordinate_resolution == MLT_RESOLUTION_LEGACY ) {
                upgrade_loaded_legacy_resolution(milton, confirm_upgrade);
            }

            // Update GPU
            milton->flags |= MiltonStateFlags_JUST_SAVED;
        }
    } else {
        milton_log("milton_load: Could not open file!\n");
        milton_reset_canvas_and_set_default(milton);
    }
#undef READ
}

static bool
write_data(void* address, size_t size, size_t count, FILE* fd)
{
    bool ok = true;
    size_t written = fwrite(address, size, count, fd);
    if ( written != count ) {
        ok = false;
    }
    else {
        g_bytes_written += written * size;
    }
    return ok;
}

static bool
write_layer_groups(LayerGroup* groups, i32 parent_id, FILE* fd)
{
    for ( LayerGroup* group = groups; group; group = group->next ) {
        i64 count = 0;
        for ( LayerEffect* effect = group->effects; effect; effect = effect->next ) { ++count; }
        if ( !write_data(&group->id, sizeof(group->id), 1, fd)
             || !write_data(&parent_id, sizeof(parent_id), 1, fd)
             || !write_data(&group->alpha, sizeof(group->alpha), 1, fd)
             || !write_data(&count, sizeof(count), 1, fd) ) { return false; }
        for ( LayerEffect* effect = group->effects; effect; effect = effect->next ) {
            if ( !write_data(&effect->type, sizeof(effect->type), 1, fd)
                 || !write_data(&effect->enabled, sizeof(effect->enabled), 1, fd)
                 || effect->type != LayerEffectType_BLUR
                 || !write_data(&effect->blur.original_scale, sizeof(i32), 1, fd)
                 || !write_data(&effect->blur.kernel_size, sizeof(i32), 1, fd) ) { return false; }
        }
        if ( !write_layer_groups(group->children, group->id, fd) ) { return false; }
    }
    return true;
}

static void
stroke_masks_add_unique(DArray<StrokeMask*>* unique, StrokeMask* mask)
{
    for ( i64 u = 0; u < unique->count; ++u ) { if ( (*unique)[u] == mask ) { return; } }
    // Parents come first so the reader can resolve them by index.
    if ( mask->parent ) { stroke_masks_add_unique(unique, mask->parent); }
    push(unique, mask);
}

static i32
stroke_masks_index(DArray<StrokeMask*>* unique, StrokeMask* mask)
{
    i32 index = 0;
    while ( (*unique)[index] != mask ) { ++index; }
    return index;
}

// MSK2: unique masks (point count, parent index or -1, flags (1 = inverted), points),
// then (layer id, stroke index, mask index) per masked stroke.
static bool
write_stroke_masks_footer(CanvasState* canvas, FILE* fd)
{
    DArray<StrokeMask*> unique = {};
    i64 entry_count = 0;
    for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) {
        StrokeMask* last = NULL;
        for ( i64 i = 0; i < layer->strokes.count; ++i ) {
            StrokeMask* mask = get(&layer->strokes, i)->mask;
            if ( !mask ) { continue; }
            ++entry_count;
            if ( mask == last ) { continue; }
            last = mask;
            stroke_masks_add_unique(&unique, mask);
        }
    }
    bool ok = true;
    if ( entry_count > 0 ) {
        u32 magic = STROKE_MASK_CHAINS_FOOTER_MAGIC;
        i32 mask_count = (i32)unique.count;
        ok = write_data(&magic, sizeof(magic), 1, fd) && write_data(&mask_count, sizeof(mask_count), 1, fd);
        for ( i64 u = 0; ok && u < unique.count; ++u ) {
            StrokeMask* mask = unique[u];
            i32 parent = mask->parent ? stroke_masks_index(&unique, mask->parent) : -1;
            u32 flags = mask->inverted ? 1u : 0u;
            ok = write_data(&mask->count, sizeof(i32), 1, fd)
                && write_data(&parent, sizeof(parent), 1, fd)
                && write_data(&flags, sizeof(flags), 1, fd)
                && write_data(mask->points, sizeof(v2l), (size_t)mask->count, fd);
        }
        ok = ok && write_data(&entry_count, sizeof(entry_count), 1, fd);
        for ( Layer* layer = canvas->root_layer; ok && layer; layer = layer->next ) {
            StrokeMask* last = NULL;
            i32 index = 0;
            for ( i64 i = 0; ok && i < layer->strokes.count; ++i ) {
                StrokeMask* mask = get(&layer->strokes, i)->mask;
                if ( !mask ) { continue; }
                if ( mask != last ) { index = stroke_masks_index(&unique, mask); last = mask; }
                ok = write_data(&layer->id, sizeof(layer->id), 1, fd)
                    && write_data(&i, sizeof(i), 1, fd)
                    && write_data(&index, sizeof(index), 1, fd);
            }
        }
    }
    release(&unique);
    return ok;
}

void
begin_data_tracking()
{
    g_bytes_written = 0;
}

u64
end_data_tracking()
{
    return g_bytes_written;
}

u64
milton_save(Milton* milton)
{
    begin_data_tracking();
    // Declaring variables here to silence compiler warnings about GOTO jumping declarations.
    i32 history_count = 0;
    u32 milton_binary_version = 0;
    milton->flags |= MiltonStateFlags_LAST_SAVE_FAILED;  // Assume failure. Remove flag on success.

    if ( milton->persist->mlt_binary_version > MLT_VERSION_WIDE_BRUSH
         || (milton->persist->coordinate_resolution != MLT_RESOLUTION_LEGACY
             && !(milton->persist->coordinate_resolution == MLT_RESOLUTION_DEEP
                  && milton->persist->mlt_binary_version == MLT_VERSION_WIDE_BRUSH)) ) {
        milton_log("Cannot save an unsupported canvas version or coordinate resolution.\n");
        platform_dialog("This canvas has an unsupported coordinate resolution or file version.", "Save error.");
        return end_data_tracking();
    }

    int pid = (int)getpid();
    PATH_CHAR tmp_fname[MAX_PATH] = {};
    PATH_SNPRINTF(tmp_fname, MAX_PATH, TO_PATH_STR("%s.mlt_tmp_%d"), milton->persist->mlt_file_path, pid);

    FILE* fd = platform_fopen(tmp_fname, TO_PATH_STR("wb"));

    b32 could_write_milton_state = false;

    if ( fd ) {
        u32 milton_magic = MILTON_MAGIC_NUMBER;

        if ( write_data(&milton_magic, sizeof(u32), 1, fd) ) {
            milton_binary_version = milton->persist->mlt_binary_version;
            i32 num_layers = layer::number_of_layers(milton->canvas->root_layer);

            mlt_assert(sizeof(CanvasView) == milton->view->size);

            if ( write_data(&milton_binary_version, sizeof(u32), 1, fd) &&
                 (milton_binary_version < MLT_VERSION_WIDE_BRUSH
                  || write_data(&milton->persist->coordinate_resolution, sizeof(u32), 1, fd)) &&
                 write_data(milton->view, sizeof(CanvasView), 1, fd) &&
                 write_data(&num_layers, sizeof(i32), 1, fd) &&
                 write_data(&milton->canvas->layer_guid, sizeof(i32), 1, fd) ) {

                //
                // Layer contents
                //

                bool could_write_layer_contents = true;

                for ( Layer* layer = milton->canvas->root_layer;
                      could_write_layer_contents && layer;
                      layer=layer->next  ) {
                    if ( layer->strokes.count > INT_MAX ) {
                        milton_die_gracefully("FATAL. Number of strokes in layer greater than can be stored in file format. ");
                    }
                    i32 num_strokes = (i32)layer->strokes.count;
                    char* name = layer->name;
                    i32 len = (i32)(strlen(name) + 1);

                    bool could_write_strokes = true;
                    bool could_write_effects = true;

                    if ( write_data(&len, sizeof(i32), 1, fd) &&
                         write_data(name, sizeof(char), (size_t)len, fd) &&
                         write_data(&layer->id, sizeof(i32), 1, fd) &&
                         write_data(&layer->flags, sizeof(layer->flags), 1, fd) &&
                         write_data(&num_strokes, sizeof(i32), 1, fd) ) {
                        for ( i32 stroke_i = 0;
                              could_write_strokes && stroke_i < num_strokes;
                              ++stroke_i ) {
                            Stroke* stroke = get(&layer->strokes, stroke_i);
                            mlt_assert(stroke->num_points > 0);
                            if ( stroke->num_points > 0 && stroke->num_points <= STROKE_MAX_POINTS ) {
                                if ( !write_brushes(&stroke->brush, 1, fd, milton_binary_version) ||
                                     !write_data(&stroke->flags, sizeof(stroke->flags), 1, fd) ||
                                     !write_data(&stroke->num_points, sizeof(i32), 1, fd) ||
                                     !write_data(stroke->points, sizeof(v2l), (size_t)stroke->num_points, fd) ||
                                     !write_data(stroke->pressures, sizeof(f32), (size_t)stroke->num_points, fd) ||
                                     !write_data(&stroke->layer_id, sizeof(i32), 1, fd) ) {
                                    could_write_strokes = false;
                                    break;
                                }
                                if ( milton_binary_version >= 13 ) {
                                    i32 angle_count = stroke->angles ? stroke->num_points : 0;
                                    if ( !write_data(&angle_count, sizeof(angle_count), 1, fd)
                                         || (angle_count && !write_data(stroke->angles, sizeof(f32), (size_t)angle_count, fd)) ) {
                                        could_write_strokes = false;
                                        break;
                                    }
                                }
                            } else {
                                milton_log("WARNING: Trying to write a stroke of size %d\n", stroke->num_points);
                            }
                        }
                    } else {
                        could_write_strokes = false;
                    }

                    if ( !could_write_strokes ) {
                        could_write_effects = false;
                    }
                    else {
                        i64 num_effects = 0;
                        for ( LayerEffect* e = layer->effects; e != NULL; e = e->next ) {
                            ++num_effects;
                        }
                        if ( write_data(&num_effects, sizeof(num_effects), 1, fd) ) {
                            for ( LayerEffect* e = layer->effects; e != NULL; e = e->next ) {
                                if ( write_data(&e->type, sizeof(e->type), 1, fd) &&
                                     write_data(&e->enabled, sizeof(e->enabled), 1, fd) ) {
                                    switch (e->type) {
                                        case LayerEffectType_BLUR: {
                                            if ( !write_data(&e->blur.original_scale, sizeof(e->blur.original_scale), 1, fd) ||
                                                 !write_data(&e->blur.kernel_size, sizeof(e->blur.kernel_size), 1, fd) ) {
                                                could_write_effects = false;
                                            }
                                        } break;
                                    }
                                }
                                else {
                                    could_write_effects = false;
                                }
                            }
                        }
                    }
                    if ( could_write_strokes && could_write_effects && milton_binary_version >= 11 ) {
                        i32 count = layer::group_count(layer->groups);
                        could_write_effects = write_data(&count, sizeof(count), 1, fd)
                                              && write_layer_groups(layer->groups, 0, fd);
                        for ( i64 i = 0; could_write_effects && i < layer->strokes.count; ++i ) {
                            Stroke* stroke = get(&layer->strokes, i);
                            could_write_effects = write_data(&stroke->group_id, sizeof(stroke->group_id), 1, fd);
                        }
                    }
                    if (!could_write_strokes || !could_write_effects) {
                        could_write_layer_contents = false;
                    }
                }

                if ( could_write_layer_contents ) {
                    b32 could_write_picker = true;
                    if ( milton_binary_version >= 5 ) {
                        v3f rgb = gui_get_picker_rgb(milton->gui);
                        could_write_picker = write_data(&rgb, sizeof(rgb), 1, fd);
                    }
                    else {
                        could_write_picker = write_data(&milton->gui->picker.data, sizeof(PickerData), 1, fd);
                    }

                    //
                    // Buttons
                    //
                    b32 could_write_buttons = true;

                    if ( could_write_picker ) {
                        i32 button_count = LEGACY_PICKER_HISTORY_COUNT;
                        MiltonGui* gui = milton->gui;
                        // Write
                        could_write_buttons = write_data(&button_count, sizeof(i32), 1, fd);
                        ColorButton* b = gui->picker.color_buttons;
                        for ( i32 i = 0; could_write_buttons && i < button_count; ++i, b = b->next ) {
                            could_write_buttons = write_data(&b->rgba, sizeof(v4f), 1, fd);
                        }
                    }
                    else {
                        could_write_buttons = false;
                    }

                    if ( could_write_buttons ) {

                        //
                        // Brush
                        //
                        b32 could_write_brushes = true;

                        u16 num_brushes = milton_binary_version >= MLT_VERSION_WIDE_BRUSH ? BrushEnum_COUNT : 3;
                        if ( !write_data(&num_brushes, sizeof(num_brushes), 1, fd) ||
                             !write_brushes(milton->brushes, num_brushes, fd, milton_binary_version) ) {
                            could_write_brushes = false;
                        }
                        if ( could_write_brushes && !write_data(&milton->brush_sizes, sizeof(i32), num_brushes, fd) ) {
                            could_write_brushes = false;
                        }

                        if ( could_write_brushes ) {
                            history_count = (i32)milton->canvas->history.count;
                            if ( milton->canvas->history.count > INT_MAX ) {
                                history_count = 0;
                            }

                            //
                            // Undo history
                            //

                            if ( write_data(&history_count, sizeof(history_count), 1, fd) &&
                                 write_data(milton->canvas->history.data, sizeof(*milton->canvas->history.data), (size_t)history_count, fd) ) {

                                //
                                // Layer alpha
                                //
                                b32 could_write_layer_alpha = true;

                                if ( milton_binary_version >= 3 ) {
                                    Layer* l = milton->canvas->root_layer;
                                    for ( i64 i = 0;
                                          could_write_layer_alpha && i < num_layers;
                                          ++i ) {
                                        mlt_assert(l);
                                        if ( !write_data(&l->alpha, sizeof(l->alpha), 1, fd) ) {
                                            could_write_layer_alpha = false;
                                        }
                                        l = l->next;
                                    }
                                }

                                if ( could_write_layer_alpha ) {

                                  //
                                  // Grid Sizes
                                  //

                                  b32 could_write_grid_sizes = true;

                                  if ( milton_binary_version >= 10 ) {
                                    if ( !write_data(&milton->grid_rows, sizeof(milton->grid_rows), 1, fd) ||
                                         !write_data(&milton->grid_columns, sizeof(milton->grid_columns), 1, fd) ) {
                                      could_write_grid_sizes = false;
                                    }
                                  }

                                  //
                                  // Done.
                                  //
                                  if ( could_write_grid_sizes ) {
                                    u32 magic = PICKER_HISTORY_FOOTER_MAGIC;
                                    bool wrote_history = write_data(&magic, sizeof(magic), 1, fd);
                                    ColorButton* extra = milton->gui->picker.color_buttons;
                                    for ( i32 i = 0; i < LEGACY_PICKER_HISTORY_COUNT; ++i ) { extra = extra->next; }
                                    for ( ; wrote_history && extra; extra = extra->next ) {
                                        wrote_history = write_data(&extra->rgba, sizeof(v4f), 1, fd);
                                    }
                                    if ( wrote_history && milton_binary_version >= 12 ) {
                                        u32 background_magic = BACKGROUND_HISTORY_FOOTER_MAGIC;
                                        if ( milton->canvas->background_changes.count > MAX_BACKGROUND_HISTORY ) {
                                            milton_log("Too many background color history entries to save.\n");
                                            wrote_history = false;
                                        } else {
                                            i32 count = (i32)milton->canvas->background_changes.count;
                                            wrote_history = write_data(&background_magic, sizeof(background_magic), 1, fd)
                                                && write_data(&count, sizeof(count), 1, fd)
                                                && write_data(milton->canvas->background_changes.data,
                                                              sizeof(BackgroundColorChange), (size_t)count, fd);
                                        }
                                        i64 bookmark_count = milton->canvas->bookmarks.count;
                                        if ( wrote_history && bookmark_count > 0 ) {
                                            u32 bookmark_magic = VIEW_BOOKMARKS_FOOTER_MAGIC;
                                            i32 n = (i32)min(bookmark_count, (i64)MAX_VIEW_BOOKMARKS);
                                            wrote_history = write_data(&bookmark_magic, sizeof(bookmark_magic), 1, fd)
                                                && write_data(&n, sizeof(n), 1, fd)
                                                && write_data(milton->canvas->bookmarks.data,
                                                              sizeof(ViewBookmark), (size_t)n, fd);
                                        }
                                        if ( wrote_history ) {
                                            wrote_history = write_stroke_masks_footer(milton->canvas, fd);
                                        }
                                        if ( wrote_history && milton->canvas->flight_path.count > 0 ) {
                                            if ( milton->canvas->flight_path.count > MAX_FLIGHT_PATH_KEYFRAMES
                                                 || !isfinite(milton->flight_path->duration)
                                                 || milton->flight_path->duration < 0.0
                                                 || milton->flight_path->duration > 3600.0 ) {
                                                milton_log("Invalid flight path state while saving.\n");
                                                wrote_history = false;
                                            } else {
                                                u32 flight_path_magic = FLIGHT_PATH_V3_FOOTER_MAGIC;
                                                i32 count = (i32)milton->canvas->flight_path.count;
                                                wrote_history = write_data(&flight_path_magic, sizeof(flight_path_magic), 1, fd)
                                                    && write_data(&count, sizeof(count), 1, fd)
                                                    && write_data(&milton->flight_path->duration,
                                                                  sizeof(milton->flight_path->duration), 1, fd)
                                                    && write_data(&milton->flight_path->loop,
                                                                  sizeof(milton->flight_path->loop), 1, fd);
                                                for ( i32 i = 0; wrote_history && i < count; ++i ) {
                                                    PersistFlightPathKeyframeV3 saved =
                                                        persist_flight_path_keyframe(
                                                            milton->canvas->flight_path[i]);
                                                    wrote_history = write_data(&saved, sizeof(saved), 1, fd);
                                                }
                                            }
                                        }
                                        if ( wrote_history ) {
                                            u32 perspective_magic = PERSPECTIVE_V12_FOOTER_MAGIC;
                                            PerspectiveState mode_states[PerspectiveMode_COUNT];
                                            memcpy(mode_states, milton->canvas->perspective_mode_states,
                                                   sizeof(mode_states));
                                            mode_states[milton->canvas->perspective.mode] =
                                                milton->canvas->perspective;
                                            i32 guide_count =
                                                (i32)min(milton->canvas->perspective_guides.count,
                                                         (i64)MAX_PERSPECTIVE_GUIDES);
                                            wrote_history = write_data(&perspective_magic,
                                                                       sizeof(perspective_magic), 1, fd)
                                                && write_data(&milton->canvas->perspective,
                                                              sizeof(milton->canvas->perspective), 1, fd)
                                                && write_data(mode_states, sizeof(PerspectiveState),
                                                              PerspectiveMode_COUNT, fd)
                                                && write_data(&guide_count, sizeof(guide_count), 1, fd)
                                                && write_data(milton->canvas->perspective_guides.data,
                                                              sizeof(PerspectiveGuide),
                                                              (size_t)guide_count, fd);
                                        }
                                    }
                                    could_write_milton_state = wrote_history;
                                  }
                                }
                            }
                        }
                    }
                }
            }
        }

        int file_error = ferror(fd);
        if ( file_error == 0 ) {
            int close_ret = fclose(fd);
            if ( close_ret == 0 ) {
                if ( !could_write_milton_state ) {
                    platform_dialog("Milton failed to write to the file!", "Save error.");
                }
                else {
                    if ( platform_move_file(tmp_fname, milton->persist->mlt_file_path) ) {
                        //  \o/
                        milton_save_postlude(milton);
                    }
                    else {
                        milton_log("Could not move file. Moving on. Avoiding this save.\n");
                        milton->flags |= MiltonStateFlags_MOVE_FILE_FAILED;
                    }
                }
            }
            else {
                milton_log("File error when closing handle. Error code %d. \n", close_ret);
            }
        }
        else {
            milton_log("File IO error. Error code %d. \n", file_error);
        }


    }
    else {
        milton_die_gracefully("Could not create file for saving! ");
    }
    u64 bytes_written = end_data_tracking();
    return bytes_written;
}

PATH_CHAR*
milton_get_last_canvas_fname()
{
    PATH_CHAR* last_fname = (PATH_CHAR*)mlt_calloc(MAX_PATH, sizeof(PATH_CHAR), "Strings");

    PATH_CHAR full[MAX_PATH] = {};

    PATH_STRCPY(full, TO_PATH_STR("saved_path"));
    platform_fname_at_config(full, MAX_PATH);
    FILE* fd = platform_fopen(full, TO_PATH_STR("rb+"));

    if ( fd ) {
        u64 len = 0;
        fread(&len, sizeof(len), 1, fd);
        if ( len < MAX_PATH ) {
            fread(last_fname, sizeof(PATH_CHAR), len, fd);
            // If the read fails, or if the file doesn't exist, milton_load
            // will fail gracefully and load a default canvas.
            fclose(fd);
        }
    } else {
        mlt_free(last_fname, "Strings");
    }

    return last_fname;

}

void
milton_set_last_canvas_fname(PATH_CHAR* last_fname)
{
    //PATH_CHAR* full = (PATH_CHAR*)mlt_calloc(MAX_PATH, sizeof(char));
    //wcscpy(full, "last_canvas_fname");
    PATH_CHAR full[MAX_PATH] = { TO_PATH_STR("saved_path") };
    platform_fname_at_config(full, MAX_PATH);
    FILE* fd = platform_fopen(full, TO_PATH_STR("wb"));
    if ( fd ) {
        u64 len = PATH_STRLEN(last_fname)+1;
        fwrite(&len, sizeof(len), 1, fd);
        fwrite(last_fname, sizeof(*last_fname), len, fd);
        fclose(fd);
    }
}

// Called by stb_image
static void
write_func(void* context, void* data, int size)
{
    FILE* fd = *(FILE**)context;

    if ( fd ) {
        size_t written = fwrite(data, (size_t)size, 1, fd);
        if ( written != 1 ) {
            fclose(fd);
            *(FILE**)context = NULL;
        }
    }
}

void
milton_save_buffer_to_file(PATH_CHAR* fname, u8* buffer, i32 w, i32 h)
{
    int len = 0;
    {
        size_t sz = PATH_STRLEN(fname);
        if ( sz > ((1u << 31) -1) ) {
            milton_die_gracefully("A really, really long file name. This shouldn't happen.");
        }
        len = (int)sz;
    }
    size_t ext_sz = ( len+1 ) * sizeof(PATH_CHAR);
    PATH_CHAR* fname_copy = (PATH_CHAR*)mlt_calloc(ext_sz, 1, "Strings");
    fname_copy[0] = '\0';
    PATH_STRCPY(fname_copy, fname);

    // NOTE: This should work with unicode.
    int ext_len = 0;
    PATH_CHAR* ext = fname_copy + len;
    b32 found = false;
    {
        int safety = len;
        while ( *--ext != '.' ) {
            if( safety-- == 0 ) {
                break;
            }
        }
        if ( safety > 0 ) {
            found = true;
            ext_len = len - safety;
            ++ext;
        }
    }

    if ( found ) {
        for ( int i = 0; i < ext_len; ++i ) {
            PATH_CHAR c = ext[i];
            ext[i] = PATH_TOLOWER(c);
        }

        FILE* fd = NULL;

        fd = platform_fopen(fname, TO_PATH_STR("wb"));

        if ( fd ) {
            if ( !PATH_STRCMP(ext, TO_PATH_STR("png")) ) {
                stbi_write_png_to_func(write_func, &fd, w, h, 4, buffer, 0);
            }
            else if ( !PATH_STRCMP(ext, TO_PATH_STR("jpg")) || !PATH_STRCMP(ext, TO_PATH_STR("jpeg")) ) {
                tje_encode_with_func(write_func, &fd, 3, w, h, 4, buffer);
            }
            else {
                platform_dialog("File extension not handled by Milton\n", "Info");
            }

            // !! fd might have been set to NULL if write_func failed.
            if ( fd ) {
                if ( ferror(fd) ) {
                    platform_dialog("Unknown error when writing to file :(", "Unknown error");
                }
                else {
                    platform_dialog("Image exported successfully!", "Success");
                }
                fclose(fd);
            }
            else {
                platform_dialog("File created, but there was an error writing to it.", "Error");
            }
        }
        else {
            platform_dialog ( "Could not open file", "Error" );
        }
    }
    else {
        platform_dialog("File name missing extension!\n", "Error");
    }
    mlt_free(fname_copy, "Strings");
}

b32
platform_settings_load(PlatformSettings* prefs)
{
    b32 loaded = false;
    PATH_CHAR fname[MAX_PATH] = TO_PATH_STR("platform_settings.bin");
    platform_fname_at_config(fname, MAX_PATH);

    milton_log("Prefs file: %s\n", fname);

    *prefs = {};

    if ( FILE* fd = platform_fopen(fname, TO_PATH_STR("rb")) ) {
        if ( !ferror(fd) ) {
            u16 prefs_size = 0;
            fread(&prefs_size, sizeof(u16), 1, fd);

            if (prefs_size <= sizeof(*prefs)) {
                loaded = fread(prefs, prefs_size, 1, fd);
                if ( prefs->layout_version != 3 ) {
                    prefs->brush_window_left = prefs->brush_window_top = 0;
                    prefs->brush_window_width = prefs->brush_window_height = 0;
                    prefs->layer_window_left = prefs->layer_window_top = 0;
                    prefs->layer_window_width = prefs->layer_window_height = 0;
                    prefs->layout_version = 3;
                }
            }
        }
        else {
            milton_log("Error writing to prefs file...\n");
        }
        fclose(fd);
    }
    else {
        milton_log("Could not open file for writing prefs\n");
    }

    return loaded;
}

void
platform_settings_save(PlatformSettings* prefs)
{
    PATH_CHAR fname[MAX_PATH] = TO_PATH_STR("platform_settings.bin");
    platform_fname_at_config(fname, MAX_PATH);
    FILE* fd = platform_fopen(fname, TO_PATH_STR("wb"));
    if ( fd && !ferror(fd) ) {
        prefs->layout_version = 3;
        u16 prefs_size = sizeof(PlatformSettings);
        fwrite(&prefs_size, sizeof(u16), 1, fd);
        fwrite(prefs, sizeof(*prefs), 1, fd);
        fclose(fd);
    }
    else {
        milton_log("Could not open file for writing prefs :(\n");
    }
}

static bool
read_milton_settings(MiltonSettings* settings, FILE* fd)
{
    u16 struct_size = 0;
    if ( fread(&struct_size, sizeof(struct_size), 1, fd) != 1 ) { return false; }

    // Historical binding-layout cutoffs must not grow with appended settings.
    // TOGGLE_PRESERVE_OPACITY, MODE_BLUR, MODE_FILL and the contextual blur-mode
    // toggle were added in that order as the last press actions.
    constexpr size_t pre_fill_max_size = offsetof(MiltonSettings, fill_opacity) - sizeof(Binding);
    constexpr size_t pre_blur_max_size = offsetof(MiltonSettings, navigation_cache_mb) - 2 * sizeof(Binding);
    constexpr size_t legacy_max_size = pre_blur_max_size - sizeof(Binding);
    constexpr size_t bindings_end = offsetof(MiltonSettings, pressure_smoothing);
    int missing = struct_size < legacy_max_size ? 3
                : struct_size < pre_blur_max_size ? 2
                : struct_size < pre_fill_max_size ? 1 : 0;
    // The newest action was appended after MODE_FILL, so every older settings
    // layout omits one additional Binding.
    constexpr size_t pre_gradient_size = offsetof(MiltonSettings, perspective_gradient_transparency);
    if ( struct_size <= pre_gradient_size - sizeof(Binding) ) { ++missing; }
    const BindableAction first_new = (BindableAction)(Action_COUNT - missing);
    const size_t new_binding_offset = offsetof(MiltonSettings, bindings) + first_new * sizeof(Binding);
    if ( struct_size < bindings_end - missing * sizeof(Binding) ) { return false; }

    MiltonSettings loaded = *settings;
    if ( missing ) {
        // Press actions are inserted before the sentinel and release bindings.
        auto* bytes = reinterpret_cast<u8*>(&loaded);
        if ( fread(bytes, 1, new_binding_offset, fd) != new_binding_offset ||
             fread(bytes + new_binding_offset + missing * sizeof(Binding), 1, struct_size - new_binding_offset, fd)
                 != struct_size - new_binding_offset ) {
            return false;
        }
        for ( int i = ActionRelease_PEEK_OUT; i < Action_COUNT_WITH_RELEASE; ++i ) {
            Binding& release = loaded.bindings.bindings[i];
            if ( release.action == i - missing ) { release.action = (BindableAction)i; }
        }

        for ( int action = first_new; action < Action_COUNT; ++action ) {
            if ( action == Action_TOGGLE_BLUR_OPACITY_SMOOTHING ) {
                binding(&loaded.bindings, Modifier_NONE, 'a',
                        Action_TOGGLE_BLUR_OPACITY_SMOOTHING);
                continue;
            }
            if ( action == Action_TOGGLE_PRESERVE_OPACITY ) {
                loaded.bindings.bindings[action] = {};  // Assigned below.
                continue;
            }
            i8 key = 'f';
            if ( action == Action_MODE_FILL ) {
                // Fill always gets Shift+F; an older action on that chord loses it.
                for ( int i = Action_FIRST; i < Action_COUNT; ++i ) {
                    Binding& existing = loaded.bindings.bindings[i];
                    if ( i != Action_MODE_FILL && existing.bound_key == key && existing.modifiers == Modifier_SHIFT ) {
                        existing.bound_key = Binding::UNBOUND;
                    }
                }
                binding(&loaded.bindings, Modifier_SHIFT, key, Action_MODE_FILL);
                continue;
            }
            ModifierFlags mods = Modifier_NONE;
            bool in_use = loaded.rotate_key == key;
            for ( int i = Action_FIRST; i < first_new; ++i ) {
                const Binding& existing = loaded.bindings.bindings[i];
                in_use |= existing.bound_key == key && existing.modifiers == mods;
            }
            binding(&loaded.bindings, mods, in_use ? (i8)Binding::UNBOUND : key, (BindableAction)action);
        }
    } else {
        size_t n = min((size_t)struct_size, sizeof(loaded));
        if ( fread(&loaded, 1, n, fd) != n ) { return false; }
    }
    // Settings saved while Preserve opacity was retired left its slot cleared; restore A when free.
    if ( loaded.bindings.bindings[Action_TOGGLE_PRESERVE_OPACITY].action != Action_TOGGLE_PRESERVE_OPACITY ) {
        bool in_use = loaded.rotate_key == 'a';
        for ( int i = Action_FIRST; i < Action_COUNT; ++i ) {
            const Binding& existing = loaded.bindings.bindings[i];
            in_use |= i != Action_TOGGLE_PRESERVE_OPACITY
                   && i != Action_TOGGLE_BLUR_OPACITY_SMOOTHING
                   && existing.bound_key == 'a' && existing.modifiers == Modifier_NONE;
        }
        binding(&loaded.bindings, Modifier_NONE, in_use ? (i8)Binding::UNBOUND : 'a', Action_TOGGLE_PRESERVE_OPACITY);
    }
    if ( loaded.bindings.bindings[Action_TOGGLE_BLUR_OPACITY_SMOOTHING].action
         != Action_TOGGLE_BLUR_OPACITY_SMOOTHING ) {
        bool in_use = loaded.rotate_key == 'a';
        for ( int i = Action_FIRST; i < Action_COUNT; ++i ) {
            const Binding& existing = loaded.bindings.bindings[i];
            in_use |= i != Action_TOGGLE_PRESERVE_OPACITY
                   && i != Action_TOGGLE_BLUR_OPACITY_SMOOTHING
                   && existing.bound_key == 'a' && existing.modifiers == Modifier_NONE;
        }
        binding(&loaded.bindings, Modifier_NONE, in_use ? (i8)Binding::UNBOUND : 'a',
                Action_TOGGLE_BLUR_OPACITY_SMOOTHING);
    }
    int valid_binding_actions = 0;
    for ( int action = Action_FIRST; action < Action_COUNT; ++action ) {
        valid_binding_actions +=
            loaded.bindings.bindings[action].action == (BindableAction)action;
    }
    if ( valid_binding_actions < Action_COUNT - Action_FIRST - 4 ) {
        milton_log("Rejecting settings with an invalid binding layout.\n");
        return false;
    }
    loaded.ffmpeg_path[array_count(loaded.ffmpeg_path) - 1] = 0;
    if ( !(loaded.perspective_gradient_transparency >= 0.0f
           && loaded.perspective_gradient_transparency <= 1.0f) ) {
        loaded.perspective_gradient_transparency = 0.125f;
    }
    *settings = loaded;
    return true;
}

b32
milton_settings_load(MiltonSettings* settings)
{
    PATH_CHAR settings_fname[MAX_PATH] = TO_PATH_STR("user_settings.bin"); {
        platform_fname_at_config(settings_fname, MAX_PATH);
    }

    b32 ok = false;
    auto* fd = platform_fopen(settings_fname, TO_PATH_STR("rb"));
    if ( fd ) {
        ok = read_milton_settings(settings, fd);
        fclose(fd);
    }
    if ( !ok ) {
        milton_log("Warning: Failed to read settings file\n");
    }

    return ok;
}

void milton_settings_save(MiltonSettings* settings)
{
    PATH_CHAR settings_fname[MAX_PATH] = TO_PATH_STR("user_settings.bin"); {
        platform_fname_at_config(settings_fname, MAX_PATH);
    }

    b32 ok = false;
    auto* fd = platform_fopen(settings_fname, TO_PATH_STR("wb"));
    if ( fd ) {
        mlt_assert( sizeof(*settings) < 1<<16 );
        u16 sz = sizeof(*settings);
        if ( fwrite(&sz, sizeof(sz), 1, fd) ) {
            if ( fwrite(settings, sizeof(*settings), 1, fd) ) {
                ok = true;
            }
        }
        if ( fclose(fd) != 0 ) { ok = false; }
    }
    if ( !ok ) {
        milton_log("Warning: could not correctly save settings file\n");
    }
}
