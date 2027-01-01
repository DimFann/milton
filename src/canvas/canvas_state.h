// Portions from upstream src/milton.h. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#pragma once

#include "canvas.h"
#include "DArray.h"

enum HistoryElementType
{
    HistoryElement_STROKE_ADD,
    HistoryElement_SELECTION_OP,  // layer_id is -1. Details live in the selection op stacks.
    HistoryElement_BACKGROUND_COLOR,  // layer_id indexes background_changes.
    HistoryElement_STROKE_ADD_JOINED,  // Stroke add undone and redone together with the entry before it.
    HistoryElement_ANIMATION_RANGE,    // Previous start and exclusive end, 16 bits each.
    HistoryElement_ANIMATION_ROW,      // layer_id owns the corresponding timeline row.
    HistoryElement_ANIMATION_TYPE,     // Exchange row and toggle the layer type.
    //HistoryElement_LAYER_DELETE,
};

static inline bool animation_row_history(int type)
{
    return type == HistoryElement_ANIMATION_ROW || type == HistoryElement_ANIMATION_TYPE;
}

struct BackgroundColorChange
{
    v3f before;
    v3f after;
};
static constexpr i32 MAX_BACKGROUND_HISTORY = 1000000;

// A saved view. `center` is the canvas point at the middle of the screen, so a bookmark
// restores the same framing regardless of the window size.
#define VIEW_BOOKMARK_NAME_LEN 32
static constexpr i32 MAX_VIEW_BOOKMARKS = 10000;
#pragma pack(push, 1)
struct ViewBookmark
{
    char name[VIEW_BOOKMARK_NAME_LEN];
    v2l  center;
    i64  scale;
    f32  angle;
    u8   flipped;
    u8   reserved[3];
};
#pragma pack(pop)

static constexpr i32 MAX_FLIGHT_PATH_KEYFRAMES = 4096;

struct FlightPathKeyframe
{
    double time;
    v2l center;
    i64 scale;
    f32 angle;
    b32 flipped;
    b32 flythrough;
    b32 stop; // A Scene has both mode flags clear.
    u32 frame_id;
    // Interpolated samples can use a finer origin without allocating a frame.
    bool transient;
    i32 sampled_level;
    v2l sampled_origin;
};

struct HistoryElement
{
    int type;
    i32 layer_id;  // HistoryElement_STROKE_ADD
};

enum PerspectiveMode
{
    PerspectiveMode_1_POINT,
    PerspectiveMode_2_POINT,
    PerspectiveMode_3_POINT,
    PerspectiveMode_5_POINT,

    PerspectiveMode_COUNT,
};

#pragma pack(push, 1)
struct PerspectiveState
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
    float horizontal_scalar; // -1 = center, 0 = radius, 1 = one diameter beyond radius
    float vertical_scalar;
    v2l five_point_radius;
    // Runtime coordinates travel with mode switches and saved presets.
    u32 source_frame;
    b32 have_source;
    v2l original[4], displayed[4];
};
#pragma pack(pop)

#define PERSPECTIVE_GUIDE_NAME_LEN 32
static constexpr i32 MAX_PERSPECTIVE_GUIDES = 256;
#pragma pack(push, 1)
struct PerspectiveGuide
{
    char name[PERSPECTIVE_GUIDE_NAME_LEN];
    PerspectiveState state;
};
#pragma pack(pop)

static bool canvas_has_animation(const struct CanvasState* canvas);

// Stuff than can be reset when unloading a canvas
struct CanvasState
{
    Arena  arena;
    struct AnimationTimeline* animation;
    struct InfiniteCanvas* infinite;
    bool infinite_requested; // Per-document overrides reset on close.
    bool infinite_disabled;
    bool loaded_drawing;
    double continuous_units;

    i32         layer_guid;  // to create unique ids;
    Layer*      root_layer;
    Layer*      working_layer;
    Layer*      merged_free; // Reuse detached layer buckets within this document.

    DArray<HistoryElement> history;
    DArray<HistoryElement> redo_stack;
    DArray<BackgroundColorChange> background_changes;
    bool background_color_set;  // A loaded or explicitly edited canvas keeps its own color.
    DArray<ViewBookmark>   bookmarks;
    DArray<FlightPathKeyframe> flight_path;
    DArray<const SpeckleMap*> speckle_maps;
    DArray<StrokeMask*>    masks;  // Owns every mask referenced by strokes, history or the selection.
    //Layer**         layer_graveyard;
    DArray<Stroke>         stroke_graveyard;

    PerspectiveState       perspective;
    PerspectiveState       perspective_mode_states[PerspectiveMode_COUNT];
    DArray<PerspectiveGuide> perspective_guides;

    i32         stroke_id_count;
};
