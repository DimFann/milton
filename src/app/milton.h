// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license


#pragma once

#include "memory.h"
#include "system_includes.h"
#include "canvas.h"
#include "DArray.h"
#include "profiler.h"

#define STROKE_MAX_POINTS           2048
// Geometric middle of [MINIMUM_SCALE, VIEW_SCALE_LIMIT] = [4, 65536], so zoom in/out headroom is equal.
// Legacy-resolution value; see milton_default_scale().
#define MILTON_DEFAULT_SCALE        (1 << 9)
#define NO_PRESSURE_INFO            -1.0f
#define MAX_INPUT_BUFFER_ELEMS      256
#define MILTON_MAX_BRUSH_SIZE       300
#define MILTON_MAX_GRID_SIZE        32
#define HOVER_FLASH_THRESHOLD_MS    500  // How long does the hidden brush hover show when it has changed size.
#define MODE_STACK_MAX 64

struct MiltonGLState
{
    GLuint quad_program;
    GLuint texture;
    GLuint vbo;
};

enum class MiltonMode
{
    PEN,
    ERASER,
    PRIMITIVE_LINE,
    PRIMITIVE_RECTANGLE,
    PRIMITIVE_GRID,
    EXPORTING,
    EYEDROPPER,
    HISTORY,
    PEEK_OUT,
    DRAG_BRUSH_SIZE,
    DRAG_ZOOM,
    TRANSFORM,  // Scale and rotate
    BLUR,
    FILL,       // Fill the selection area. Canvas input does nothing.
    MEMBRANE, // Select an area from visible pixels.

    LIQUEFY,
    MODE_COUNT,
};

enum BrushEnum
{
    BrushEnum_PEN,
    BrushEnum_ERASER,
    BrushEnum_PRIMITIVE,

    BrushEnum_NOBRUSH,  // Non-painting modes
    BrushEnum_BLUR,

    BrushEnum_COUNT,
};

enum HistoryElementType
{
    HistoryElement_STROKE_ADD,
    HistoryElement_SELECTION_OP,  // layer_id is -1. Details live in the selection op stacks.
    HistoryElement_BACKGROUND_COLOR,  // layer_id indexes background_changes.
    HistoryElement_STROKE_ADD_JOINED,  // Stroke add undone and redone together with the entry before it.
    //HistoryElement_LAYER_DELETE,
};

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
    b32 scene;
};

struct FlightPath
{
    b32 playing;
    b32 loop;
    b32 snap_to_keyframes;
    b32 render_during_playback;
    b32 show_path;
    double playhead;
    double duration;
    f32 pixels_per_second;
    u32 last_tick_ms;
    u32 last_preview_ms;
    b32 preview_frame_pending;
    i32 selected_keyframe;
    i32 selected_count;
    u8  selected_frames[MAX_FLIGHT_PATH_KEYFRAMES];
};

enum FlightVideoResolution
{
    FlightVideoResolution_360P,
    FlightVideoResolution_480P,
    FlightVideoResolution_720P,
    FlightVideoResolution_1080P,
    FlightVideoResolution_1440P,
    FlightVideoResolution_2160P,

    FlightVideoResolution_COUNT,
};

enum FlightVideoFormat
{
    FlightVideoFormat_PNG_SEQUENCE,
    FlightVideoFormat_JPEG_SEQUENCE,
    FlightVideoFormat_MJPEG_AVI,
    FlightVideoFormat_MP4,
    FlightVideoFormat_WEBM,

    FlightVideoFormat_COUNT,
};

struct FlightVideoIndex
{
    u32 offset;
    u32 size;
};

struct FlightVideoExport
{
    b32 dialog_open;
    b32 active;
    b32 ffmpeg_verified;
    b32 custom_command;
    b32 ffmpeg_running;
    b32 output_selected;
    i32 resolution;
    i32 fps_index;
    i32 format;
    i32 quality_index;
    i32 frame;
    i32 total_frames;
    i32 width;
    i32 height;
    double endpoint;
    PATH_CHAR output_path[MAX_PATH];
    PATH_CHAR temp_directory[MAX_PATH];
    char command[8192];
    char ffmpeg_version[256];
    FILE* file;
    void* process;
    long movi_size_offset;
    long movi_data_offset;
    CanvasView saved_view;
    u8* pixels;
    DArray<FlightVideoIndex> indices;
};

struct HistoryElement
{
    int type;
    i32 layer_id;  // HistoryElement_STROKE_ADD
};

struct MiltonGui;
struct RenderBackend;
struct CanvasView;
struct Layer;
struct MiltonPersist;
struct MiltonBindings;
struct Selection;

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

// Stuff than can be reset when unloading a canvas
struct CanvasState
{
    Arena  arena;

    i32         layer_guid;  // to create unique ids;
    Layer*      root_layer;
    Layer*      working_layer;

    DArray<HistoryElement> history;
    DArray<HistoryElement> redo_stack;
    DArray<BackgroundColorChange> background_changes;
    bool background_color_set;  // A loaded or explicitly edited canvas keeps its own color.
    DArray<ViewBookmark>   bookmarks;
    DArray<FlightPathKeyframe> flight_path;
    DArray<BitmapTip*>      bitmap_tips;
    DArray<const SpeckleMap*> speckle_maps;
    size_t                  bitmap_tip_bytes;
    DArray<StrokeMask*>    masks;  // Owns every mask referenced by strokes, history or the selection.
    //Layer**         layer_graveyard;
    DArray<Stroke>         stroke_graveyard;

    PerspectiveState       perspective;
    PerspectiveState       perspective_mode_states[PerspectiveMode_COUNT];
    DArray<PerspectiveGuide> perspective_guides;

    i32         stroke_id_count;
};

enum PrimitiveFSM
{
    Primitive_WAITING,
    Primitive_DRAWING,
    Primitive_DONE,
};

static constexpr i32 BRUSH_PREVIEW_FIT = 32; // Reuse the former 32px setting in existing files.

#pragma pack(push, 1)
struct MiltonSettings
{
    v3f background_color;
    float peek_out_increment;

    MiltonBindings bindings;

    // Appended fields: older settings files are loaded partially, defaults remain.
    float pressure_smoothing;   // 0..1, 1 = raw pressure
    float pressure_min;         // Minimum pressure mapped from 0 input
    float position_smoothing;   // 0..1 alpha of the position filter, 1 = raw
    float brush_scrub_speed;    // Brush size change per pixel of Alt+RMB scrub
    float zoom_drag_speed;      // Exponential zoom per pixel of Ctrl+Space drag
    char  rotate_key;           // Hold + LMB drag rotates the canvas. Lowercase ASCII.
    u8    shift_drag_unbound_migrated;  // Shift+drag brush resize was unbound by default in a later version.
    u8    unbound_prims_migrated;  // Rectangle/grid hotkeys were unbound by default in a later version.
    float hardness_min_percent;    // Real hardness (0-100) shown as 0% on the brush hardness slider.
    u8    light_theme;             // 0 = dark UI theme (default), 1 = light.
    u8    picker_triangle_rotates; // 0 = colour triangle keeps a fixed orientation (default).
    u8    brush_scrub_trigger;     // 0 = Alt+RMB hover scrub, 1 = Ctrl+Alt+pen tip drag, 2 = both (default).
    u8    pressure_curve_count;    // Control points of the pressure response curve (2..PRESSURE_CURVE_MAX).
    float pressure_curve_x[8];     // Input pressure of each point, ascending, first = 0, last = 1.
    float pressure_curve_y[8];     // Output pressure of each point.
    u8    show_perf_stats;         // Faint resource readout in the corner (default off).
    u8    eraser_cut;              // Eraser cuts strokes apart instead of erasing pixels.
    u8    lasso_whole;             // 1 = selection picks whole strokes; 0 (default) clips strokes exactly at its edge.
    u8    vsync_off;               // 1 = swap interval 0 (relies on the Max FPS cap).
    u8    max_fps;                 // Frame rate cap; 0 = monitor refresh rate.
    u8    auto_cleanup_erased;     // Drop strokes that an opaque eraser stroke fully covers (default off).
    u8    preserve_opacity;
    i32   navigation_cache_mb;
    float default_zoom_level;      // Zoom readout value used by new documents and Reset Zoom.
    float fill_opacity;            // 0.01..1 opacity of selection fills.
    u8    fill_preserve_opacity;   // Selection fills use Preserve opacity compositing.
    u8    blur_continuous;         // Blur keeps building up where the tip lingers.
    float blur_continuous_rate;    // Extra blur applications per second while lingering.
    u8    brush_resize_by_distance; // Ctrl+Alt drag: brush diameter = screen distance from the start point (SAI style).
    char  ffmpeg_path[MAX_PATH];   // UTF-8 path to an FFmpeg executable.
    u8    blur_opacity_smoothing;  // Blur tool normalizes nearby opacity instead of softening edges.
    float perspective_gradient_transparency;  // 0..1 alpha reduction for perspective horizon gradients.
    float perspective_upward_bias; // Guide selection bias, 0 = down, 1 = up.
    i32   perspective_snap_sample_index;
    u8    high_precision_canvas;
    u8    enable_bitmap_brushes;
    u8    liquefy_fast_preview;
    u8    show_tile_boundaries;
    char  rotate_alt_key;       // Alternate hold-to-rotate key. Lowercase ASCII.
    u8    tilt_smoothing_percent;
    u8    custom_background_color;
    u8    blur_spectral_mixing;
    i32   brush_preview_size; // 0 hides stamps, BRUSH_PREVIEW_FIT follows the controls, otherwise UI pixels.
    u8    blur_smoothing_unbound_migrated;
    i32   stroke_buffer_mb;
    u8    minimum_open_animation;
};
#pragma pack(pop)

#define PRESSURE_CURVE_MAX 8
float pressure_curve_eval(const MiltonSettings* s, float x);
void  pressure_curve_reset(MiltonSettings* s);

struct Eyedropper
{
    u8* buffer;
    CanvasView sample_view;
    bool waiting;
};

struct SmoothFilter
{
    b32 first;
    v2f prediction;
    v2f last_raw;
    f32 speed;      // Averaged pointer speed in pixels per sample.
    v2l center;
};

enum PeekOutFlags
{
    PeekOut_CLICK_TO_EXIT = (1<<0),
};

struct PeekOut
{
    WallTime begin_anim_time;
    b32 peek_out_ended;

    i64 high_scale;
    i64 low_scale;

    v2l begin_pan;
    v2l end_pan;

    int flags /*PeekOutFlags*/;
};

struct RenderSettings
{
    b32 do_full_redraw;
    b32 dirty_bounds_precision_limited;
    CanvasView previous_view;
    bool have_previous_view;
    bool navigation_preview;
    u32 navigation_changed_at;
    bool brush_resize_pending;
    u32 brush_resize_changed_at;
};

struct MiltonDragBrush
{
    i32 start_size;
    i32 brush_idx;
    v2i start_point;    // Size reference and cursor restore point.
    v2i outline_point;  // Where the outline is drawn; a pen scrub keeps it across re-touches.
    b32 by_distance;    // Size follows the distance dragged from outline_point instead of the x offset.
    b32 distance_engaged;
};

struct MiltonDragZoom
{
    i64 start_size;
    v2i start_point;
    v2i new_zoom_center;
};

enum class TransformModeFSM
{
    START,
    ROTATING,
};

struct TransformMode
{
    TransformModeFSM fsm;
    v2f last_point;
};

struct BrushLibrary;

struct SaveFrame
{
    CanvasView view;
    v2i size;
    u8* pixels;
    bool pending;
};

struct Milton
{
    SaveFrame save_frame;
    BrushLibrary* brush_library;
    u32 flags;  // See MiltonStateFlags

    i32 max_width;
    i32 max_height;

#if MILTON_SAVE_ASYNC
    SDL_mutex*  save_mutex;
    i64         save_flag;   // See SaveEnum
    SDL_cond*   save_cond;
    SDL_Thread* save_thread;
#endif
    PlatformState* platform;

    // ---- The Painting
    CanvasState*    canvas;
    CanvasView*     view;

    Eyedropper* eyedropper;

    Brush       brushes[BrushEnum_COUNT];
    i32 liquefy_radius;  // Screen pixels, independent of paint brush sizes.
    bool liquefy_all_layers;
    i32 liquefy_strength;  // Percentage of drag displacement at the center.
    i32         brush_sizes[BrushEnum_COUNT];  // In screen pixels
    // Canvas-relative brushes: the canvas-space radius to preserve across zooms, and the pixel size
    // it last produced (a different brush_sizes value means the user changed it).
    double      brush_ref_radius[BrushEnum_COUNT];
    i32         brush_ref_size[BrushEnum_COUNT];

    Stroke      working_stroke;
    f32*        working_angles;
    // The pressure-to-opacity flag is per tool; the eraser's lives here while the pen's is stashed.
    bool        eraser_pressure_opacity;
    bool        pen_pressure_opacity_stash;
    bool        flags_in_eraser_mode;
    bool        blur_pressure_opacity;
    bool        flags_in_blur_mode;
    // Continuous blur: repeat dabs committed while the tip lingers during the working stroke.
    u32         blur_repeat_due_ms;  // 0 until the stroke's first repeat interval starts.
    v2l         blur_repeat_anchor;
    i32         blur_repeat_count;
    // ----  // gui->picker.info also stored

    // Read only
    // Set these with milton_switch_mode and milton_leave_mode
    MiltonMode current_mode;
    MiltonMode mode_stack[MODE_STACK_MAX];
    sz n_mode_stack;

    enum GuiVisibleCategory {
        GuiVisibleCategory_DRAWING,
        GuiVisibleCategory_EXPORTING,
        GuiVisibleCategory_OTHER,

        GuiVisibleCategory_COUNT,
    };
    bool mode_gui_visibility[GuiVisibleCategory_COUNT];

    PrimitiveFSM primitive_fsm;

    SmoothFilter* smooth_filter;
    bool working_tilt_initialized;
    bool drawing_interaction_active;
    bool drawing_interaction_contact;  // Block the rest of a navigation or eyedropper contact.

    RenderSettings render_settings;
    RenderBackend* renderer;

    // Heap
    Arena       root_arena;     // Lives forever
    Arena       canvas_arena;   // Gets reset every canvas.

    // Subsystems
    MiltonGLState* gl;
    MiltonGui* gui;
    MiltonSettings* settings;  // User settings
    MiltonPersist* persist;
    MiltonDragBrush* drag_brush;
    MiltonDragZoom* drag_zoom;
    PeekOut* peek_out;
    TransformMode* transform;
    Selection* selection;
    FlightPath* flight_path;
    FlightVideoExport* flight_video;

    // Primitives
    i32 grid_rows;
    i32 grid_columns;

#if MILTON_ENABLE_PROFILING
    b32 viz_window_visible;
    GraphData graph_frame;
#endif
};

enum MiltonStateFlags
{
    MiltonStateFlags_RUNNING                = 1 << 0,
    MiltonStateFlags_FINISH_CURRENT_STROKE  = 1 << 1,
                                            // 1 << 2 unused
    MiltonStateFlags_JUST_SAVED             = 1 << 3,
    MiltonStateFlags_NEW_CANVAS             = 1 << 4,
    MiltonStateFlags_DEFAULT_CANVAS         = 1 << 5,
    MiltonStateFlags_AUTOSAVE_BLOCKED       = 1 << 6,  // After an irreversible edit: nothing is written until the user saves.
                                            // 1 << 7 unused
                                            // 1 << 8 unused
    MiltonStateFlags_LAST_SAVE_FAILED       = 1 << 9,
    MiltonStateFlags_MOVE_FILE_FAILED       = 1 << 10,
    MiltonStateFlags_BRUSH_SMOOTHING        = 1 << 11,
    MiltonStateFlags_STROKE_INPUT_ERROR     = 1 << 12,
};

enum MiltonInputFlags
{
    MiltonInputFlags_NONE = 0,

    MiltonInputFlags_FULL_REFRESH        = 1 << 0,
    MiltonInputFlags_END_STROKE          = 1 << 1,
    MiltonInputFlags_UNDO                = 1 << 2,
    MiltonInputFlags_REDO                = 1 << 3,
    MiltonInputFlags_BACKGROUND_CHANGED  = 1 << 4,
    MiltonInputFlags_TRANSFORM_INPUT     = 1 << 5,
    MiltonInputFlags_BOOKMARKS_CHANGED   = 1 << 6,  // Autosave without un-pausing autosave.
    MiltonInputFlags_PANNING             = 1 << 7,
    MiltonInputFlags_IMGUI_GRABBED_INPUT = 1 << 8,
    MiltonInputFlags_SAVE_FILE           = 1 << 9,
    MiltonInputFlags_OPEN_FILE           = 1 << 10,
    MiltonInputFlags_PERSPECTIVE_CHANGED = 1 << 11,
    MiltonInputFlags_CLICKUP             = 1 << 12,
    MiltonInputFlags_PRIMARY_PRESS       = 1 << 13,
    MiltonInputFlags_PRIMARY_RELEASE     = 1 << 14,
    MiltonInputFlags_FOCUS_LOST          = 1 << 15,
};

struct MiltonInput
{
    int flags;  // MiltonInputFlags
    MiltonMode mode_to_set;

    v2l  points[MAX_INPUT_BUFFER_ELEMS];
    f32  pressures[MAX_INPUT_BUFFER_ELEMS];
    f32  tilt_angles[MAX_INPUT_BUFFER_ELEMS];
    b32  tilt_valid[MAX_INPUT_BUFFER_ELEMS];
    i32  input_count;

    v2i  click;
    i32  scale;
    v2l  pan_delta;
    b32  ctrl_down;
    b32  shift_down;
};


enum SaveEnum
{
    SaveEnum_WAITING,
    SaveEnum_SAVE_REQUESTED,
    SaveEnum_KILL,
};

enum MiltonInitFlags
{
    MiltonInit_DEFAULT = 0,
    MiltonInit_FOR_TEST = 1<<0,  // No graphics layer. No reading from disk
};
void milton_init(Milton* milton, i32 width, i32 height, f32 ui_scale, PATH_CHAR* file_to_open, MiltonInitFlags init_flags = MiltonInit_DEFAULT);

// Expects absolute path
void milton_set_canvas_file(Milton* milton, PATH_CHAR* fname);
void milton_set_default_canvas_file(Milton* milton);
void milton_set_last_canvas_fname(PATH_CHAR* last_fname);
void milton_unset_last_canvas_fname();

void milton_save_postlude(Milton* milton);


void milton_reset_canvas(Milton* milton);
void milton_reset_canvas_and_set_default(Milton* milton);

b32 milton_flight_path_add_keyframe(Milton* milton);
b32 milton_flight_path_update_keyframe(Milton* milton, i64 index);
void milton_flight_path_delete_keyframe(Milton* milton, i64 index);
void milton_flight_path_clear_selection(Milton* milton);
void milton_flight_path_select(Milton* milton, i64 index, b32 additive, b32 toggle);
b32  milton_flight_path_is_selected(Milton const* milton, i64 index);
double milton_flight_path_move_selection(Milton* milton, i64 anchor, double delta, b32 ripple);
void milton_flight_path_delete_all(Milton* milton);
void milton_flight_path_seek(Milton* milton, double time);
void milton_flight_path_play(Milton* milton, b32 loop);
void milton_flight_path_stop(Milton* milton);
void milton_flight_path_tick(Milton* milton, u32 now);
b32 milton_flight_path_sample(Milton const* milton, double time, FlightPathKeyframe* result);
void milton_flight_video_start(Milton* milton, PATH_CHAR* output_path);
void milton_flight_video_cancel(Milton* milton);
void milton_flight_video_tick(Milton* milton);
b32  milton_flight_video_build_ffmpeg_command(Milton* milton, PATH_CHAR* output_path);

void milton_gl_backend_draw(Milton* milton);

b32 current_mode_is_for_drawing(Milton const* milton);

b32 mode_is_for_primitives(MiltonMode milton);

void milton_toggle_gui_visibility(Milton* milton);
void milton_set_gui_visibility(Milton* milton, b32 visible);

// Zoom limits depend on the document's coordinate resolution.
i64     milton_coordinate_resolution(Milton const* milton);
i64     milton_min_scale(Milton const* milton);
i64     milton_default_scale(Milton const* milton);
double  milton_zoom_level(Milton const* milton, i64 scale);
i64     milton_initial_scale(Milton const* milton);
i64     milton_max_scale(Milton const* milton);

int     milton_get_brush_enum(Milton const* milton);
i32     milton_get_brush_radius(Milton const* milton);   // Between 0 and k_max_brush_size
void    milton_set_brush_size(Milton* milton, i32 size);
void    milton_increase_brush_size(Milton* milton);
void    milton_decrease_brush_size(Milton* milton);
float   milton_get_brush_alpha(Milton const* milton);
void    milton_set_brush_alpha(Milton* milton, float alpha);

void milton_resize_and_pan(Milton* milton, v2l pan_delta, v2i new_screen_size);

MiltonMode milton_leave_mode(Milton* milton);
void milton_enter_mode(Milton* milton, MiltonMode mode);

// Our "game loop" inner function.
void milton_update_and_render(Milton* milton, MiltonInput const* input);

void milton_try_quit(Milton* milton);

void milton_new_layer(Milton* milton);
void milton_new_layer_with_id(Milton* milton, i32 new_id);
void milton_set_working_layer(Milton* milton, Layer* layer);
void milton_delete_working_layer(Milton* milton);
void milton_set_background_color(Milton* milton, v3f background_color);
void milton_commit_background_color(Milton* milton, v3f background_color);
v3f milton_default_background_color(const MiltonSettings* settings);

// Set the center of the zoom
b32 milton_set_zoom_at_point(Milton* milton, v2i zoom_center);
b32 milton_set_zoom_at_screen_center(Milton* milton);
b32 milton_perspective_control_hovered(Milton* milton, v2i point);

b32  milton_brush_smoothing_enabled(Milton* milton);
void milton_toggle_brush_smoothing(Milton* milton);


void peek_out_trigger_start(Milton* milton, int flags/* PeekOutFlags*/ = 0);
void peek_out_trigger_stop(Milton* milton);

void transform_start(Milton* milton, v2i pointer);
void transform_stop(Milton* milton);

void drag_brush_size_start(Milton* milton, v2i pointer);
void drag_brush_size_stop(Milton* milton);

void milton_flip_canvas_horizontal(Milton* milton);
void milton_reset_rotation(Milton* milton);
void milton_reset_zoom(Milton* milton);
void milton_go_home(Milton* milton);
b32  milton_find_nearest_stroke_point(Milton* milton, v2l centre, v2l* result,
                                      i32* layer_id = NULL, i32* stroke_id = NULL);
b32  milton_center_on_nearest_stroke(Milton* milton);
b32  milton_bookmark_add(Milton* milton);
b32  milton_bookmark_overwrite(Milton* milton, i64 index);
void milton_bookmark_delete(Milton* milton, i64 index);
b32  milton_bookmark_go(Milton* milton, i64 index);
void drag_zoom_start(Milton* milton, v2i pointer);
void drag_zoom_stop(Milton* milton);

#include "selection.h"
