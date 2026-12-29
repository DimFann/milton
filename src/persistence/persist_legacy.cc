// Portions from upstream src/persist.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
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
static constexpr u32 PERSPECTIVE_CURRENT_FOOTER_MAGIC = 0x3D534E50; // "PNS="; length-delimited.
static constexpr u32 PERSPECTIVE_CURRENT_FORMAT_VERSION = 1;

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
struct PersistPerspectiveV12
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
    float horizontal_scalar;
    float vertical_scalar;
    v2l five_point_radius;
};
struct PersistPerspectiveGuideV12
{
    char name[PERSPECTIVE_GUIDE_NAME_LEN];
    PersistPerspectiveV12 state;
};

struct PersistPerspectiveCurrent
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
    float horizontal_scalar;
    float vertical_scalar;
    v2l five_point_radius;
};
struct PersistPerspectiveGuideCurrent
{
    char name[PERSPECTIVE_GUIDE_NAME_LEN];
    PersistPerspectiveCurrent state;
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

static PersistPerspectiveCurrent
persist_perspective(const PerspectiveState& state)
{
    PersistPerspectiveCurrent saved = {};
    saved.enabled = state.enabled;
    saved.snap = state.snap;
    saved.mode = state.mode;
    saved.initialized = state.initialized;
    memcpy(saved.points, state.points, sizeof(saved.points));
    saved.initialized_mode = state.initialized_mode;
    saved.axis_horizon_lock = state.axis_horizon_lock;
    saved.snap_all_tools = state.snap_all_tools;
    saved.snap_vertical = state.snap_vertical;
    saved.horizontal_scalar = state.horizontal_scalar;
    saved.vertical_scalar = state.vertical_scalar;
    saved.five_point_radius = state.five_point_radius;
    if (InfiniteCanvas::guide_unchanged(state)) {
        memcpy(saved.points,state.original,sizeof(saved.points));
        saved.five_point_radius=state.original[3];
    }
    return saved;
}

static PerspectiveState
restore_perspective(const PersistPerspectiveCurrent& saved)
{
    PerspectiveState state = {};
    state.enabled = saved.enabled;
    state.snap = saved.snap;
    state.mode = saved.mode;
    state.initialized = saved.initialized;
    memcpy(state.points, saved.points, sizeof(state.points));
    state.initialized_mode = saved.initialized_mode;
    state.axis_horizon_lock = saved.axis_horizon_lock;
    state.snap_all_tools = saved.snap_all_tools;
    state.snap_vertical = saved.snap_vertical;
    state.horizontal_scalar = saved.horizontal_scalar;
    state.vertical_scalar = saved.vertical_scalar;
    state.five_point_radius = saved.five_point_radius;
    return state;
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

static bool write_data(const void* address, size_t size, size_t count, FILE* fd);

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
            keyframe.flipped, keyframe.flythrough, keyframe.stop};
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
        platform_dialog(loc(TXT_dialog_the_default_canvas_could_not_be_set_to), loc(TXT_dialog_important));
    }
}

static b32
read_brushes(Brush* brushes, i32 num_brushes, FILE* fd, u32 version = MILTON_MINOR_VERSION)
{
    i32 size = 0;
    b32 ok = fread_checked(&size, sizeof(size), 1, fd);

    if ( version >= MLT_VERSION_WIDE_BRUSH ) {
        const bool rounded_rect = version >= MLT_VERSION_ROUNDED_RECT;
        const size_t expected = sizeof(PersistBrushV14) + (rounded_rect ? sizeof(f32) : 0);
        if ( !ok || size < 0 || (size_t)size != expected ) { return false; }
        for ( i32 i = 0; i < num_brushes; ++i ) {
            PersistBrushV14 saved = {};
            if ( !fread_checked(&saved, sizeof(saved), 1, fd) || saved.radius < 0 ) { return false; }
            brushes[i] = restore_brush_v14(saved);
            if ( rounded_rect ) {
                f32 corner;
                if ( !fread_checked(&corner, sizeof(corner), 1, fd) || !(corner >= 0 && corner <= 1) ) {
                    return false;
                }
                brushes[i].corner_radius = corner;
            }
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
    const bool rounded_rect = version >= MLT_VERSION_ROUNDED_RECT;
    i32 size = version >= MLT_VERSION_WIDE_BRUSH ? sizeof(PersistBrushV14) : sizeof(PersistBrushV13);
    if ( rounded_rect ) { size += sizeof(f32); }
    if ( !write_data(&size, sizeof(size), 1, fd) ) { return false; }
    for ( i32 i = 0; i < count; ++i ) {
        if ( version >= MLT_VERSION_WIDE_BRUSH ) {
            if ( brushes[i].radius < 0 ) {
                milton_log("Cannot save a negative brush radius.\n");
                return false;
            }
            PersistBrushV14 saved = persist_brush_v14(brushes[i]);
            if ( !write_data(&saved, sizeof(saved), 1, fd)
                 || (rounded_rect && !write_data(&brushes[i].corner_radius, sizeof(f32), 1, fd)) ) { return false; }
        } else {
            PersistBrushV13 saved = {};
            if ( !persist_brush_v13(brushes[i], &saved) || !write_data(&saved, sizeof(saved), 1, fd) ) {
                return false;
            }
        }
    }
    return true;
}

// A postfix operation can consume only whole, adjacent previous results.
// Use the same check before writing a replacement and while importing one.
static bool
validate_merge_record(const LayerGroup& op, int index, std::vector<int>& starts)
{
    if (op.id != index+1 || op.span < 0 || op.span > index ||
        !(op.alpha >= 0 && op.alpha <= 1)) return false;
    int start = index-op.span;
    while (!starts.empty() && starts.back()>start) starts.pop_back();
    if (op.span) return !starts.empty() && starts.back()==start;
    starts.push_back(start);
    return true;
}

static bool
read_layer_groups(Layer* layer, Arena* arena, FILE* fd, u32 version)
{
    i32 count = 0;
    if ( !fread_checked(&count, sizeof(count), 1, fd)
         || count < 0 ) return false;
    constexpr int MAX_LAYER_GROUP_DEPTH = 64;
    constexpr int MAX_LAYER_GROUP_COUNT = 4096;
    const bool flat = version >= MLT_VERSION_MERGE_PROGRAM;
    if (!flat && count > MAX_LAYER_GROUP_COUNT) return false;
    // Grow only after reading each record. A bogus count must never
    // cause a speculative allocation proportional to the declared size.
    struct LegacyOp {
        LayerGroup* op;
        int depth;
        std::vector<int> children;
    };
    std::vector<LegacyOp> legacy(flat || !count ? 1 : MAX_LAYER_GROUP_COUNT+1);
    std::vector<int> starts;
    LayerGroup** tail = &layer->groups;
    for ( i32 i = 0; i < count; ++i ) {
        LayerGroup* group = arena_alloc_elem(arena, LayerGroup);
        *group = {};
        i32 parent_id = 0;
        i64 effects = 0;
        if ( !fread_checked(&group->id, sizeof(group->id), 1, fd)
             || !fread_checked(&parent_id, sizeof(parent_id), 1, fd)
             || !fread_checked(&group->alpha, sizeof(group->alpha), 1, fd)
             || !fread_checked(&effects, sizeof(effects), 1, fd)
             || !(group->alpha >= 0 && group->alpha <= 1)
             || effects < 0 || (!flat && effects > MAX_LAYER_GROUP_COUNT)) return false;
        if (flat) {
            group->span = parent_id;
            if (!validate_merge_record(*group,i,starts)) return false;
            *tail = group;
            tail = &group->next;
        } else {
            if (group->id <= 0 || group->id > MAX_LAYER_GROUP_COUNT || legacy[group->id].op
                || parent_id < 0 || parent_id > MAX_LAYER_GROUP_COUNT
                || (parent_id && !legacy[parent_id].op)) return false;
            auto& entry = legacy[group->id];
            entry.depth = legacy[parent_id].depth+1;
            if (entry.depth > MAX_LAYER_GROUP_DEPTH) return false;
            entry.op = group;
            legacy[parent_id].children.push_back(group->id);
        }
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
            if (version>=MLT_VERSION_FRAMES &&
                (!fread_checked(&effect->source_level,4,1,fd) ||
                 !fread_checked(&effect->source_scale,4,1,fd) || effect->source_scale<0)) return false;
            *effect_tail = effect;
            effect_tail = &effect->next;
        }
    }
    if (!flat && count) {
        std::vector<int> pending{0};
        int emitted = 0;
        while (!pending.empty()) {
            int id = pending.back();
            pending.pop_back();
            if (id < 0) {
                auto* g = legacy[-id].op;
                g->span = emitted++ - g->span;
                *tail = g;
                tail = &g->next;
            } else {
                auto& entry = legacy[id];
                if (id) {
                    entry.op->span = emitted;
                    pending.push_back(-id);
                }
                pending.insert(pending.end(),entry.children.rbegin(),entry.children.rend());
            }
        }
    }
    StrokeIterator it = {};
    for (auto* s = stroke_iter_init(&layer->strokes,&it); s; s = stroke_iter_next(&it)) {
        if (!fread_checked(&s->group_id,sizeof(s->group_id),1,fd) || s->group_id < 0) return false;
        if (flat ? s->group_id > count :
            (s->group_id && (size_t(s->group_id) >= legacy.size() || !legacy[s->group_id].op))) return false;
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
rescale_legacy_groups(LayerGroup* groups, bool apply)
{
    for ( LayerGroup* group = groups; group; group = group->next ) {
        LegacyResolutionResult result = rescale_legacy_effects(group->effects, apply);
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
backup_legacy_resolution_file(PATH_CHAR* path, PATH_CHAR* backup, bool frames = false, bool compact = false)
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
        if (compact && i==1) { PATH_SNPRINTF(backup, MAX_PATH, TO_PATH_STR("%s.pre-compact.mlt"), base); }
        else if (compact) { PATH_SNPRINTF(backup, MAX_PATH, TO_PATH_STR("%s.pre-compact-%d.mlt"), base, i); }
        else if (frames && i==1) { PATH_SNPRINTF(backup, MAX_PATH, TO_PATH_STR("%s.pre-frames.mlt"), base); }
        else if (frames) { PATH_SNPRINTF(backup, MAX_PATH, TO_PATH_STR("%s.pre-frames-%d.mlt"), base, i); }
        else if ( i == 1 ) { PATH_SNPRINTF(backup, MAX_PATH, TO_PATH_STR("%s.pre-deep-zoom.mlt"), base); }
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
                 loc(TXT_legacy_reason), reason);
        platform_dialog(msg, loc(TXT_dialog_legacy_zoom));
    }
}

// Converts a freshly loaded legacy-resolution canvas to deep resolution, or leaves it in legacy mode.
static void
upgrade_loaded_legacy_resolution(Milton* milton, b32 interactive)
{
    if ( interactive
         && !platform_dialog_yesno(loc(TXT_deep_upgrade),
                                   loc(TXT_deep_title)) ) {
        milton_log("Deep zoom upgrade declined; using legacy zoom mode.\n");
        return;
    }
    LegacyResolutionResult check = rescale_loaded_legacy_canvas(milton->canvas, milton->view,
                                                                milton->brushes, BrushEnum_COUNT, false);
    if ( check != LegacyResolution_OK ) {
        open_in_legacy_resolution(interactive, loc(TXT_deep_large));
        return;
    }
    PATH_CHAR backup[MAX_PATH] = {};
    if ( !backup_legacy_resolution_file(milton->persist->mlt_file_path, backup) ) {
        open_in_legacy_resolution(interactive, loc(TXT_deep_backup));
        return;
    }
    LegacyResolutionResult result = rescale_loaded_legacy_canvas(milton->canvas, milton->view,
                                                                 milton->brushes, BrushEnum_COUNT);
    mlt_assert(result == LegacyResolution_OK);
    if ( result != LegacyResolution_OK ) {
        open_in_legacy_resolution(interactive, loc(TXT_deep_failed));
        return;
    }
    milton->persist->coordinate_resolution = MLT_RESOLUTION_DEEP;
    milton->persist->mlt_binary_version = MLT_VERSION_WIDE_BRUSH;
    milton_log("Upgraded canvas to deep zoom resolution.\n");
}
