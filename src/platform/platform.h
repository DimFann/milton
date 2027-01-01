// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license


#pragma once

#include "common.h"
#include "memory.h"

#include "system_includes.h"
#include "utils.h"
#include "vector.h"
#include "input/sdl3_pen.h"
#include "input/shortcuts.h"

#if defined(__cplusplus)
extern "C" {
#endif


// EasyTab for drawing tablet support

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable:4668)
#endif

#include "easytab.h"

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

enum LayoutType
{
    LayoutType_QWERTY,
    LayoutType_AZERTY,
    LayoutType_QWERTZ,
    LayoutType_DVORAK,
    LayoutType_COLEMAK,
};

struct SDL_Cursor;

struct PlatformSpecific;

struct PlatformState
{
    i32 width;
    i32 height;

    v2i pointer;

    b32 is_space_down;
    u64 space_tap_start_ns; // Zero once any contact or chord disqualifies this press.
    mlt::HeldActions<4> held;
    b32 is_pointer_down;
    b32 is_middle_button_down;
    b32 is_right_button_down;
    b32 imgui_pointer_captured;  // A captured contact stays off the canvas until release.
    // Window pixel coordinates, independent of hover and mouse aliases.
    v2i pen_start, pen_point;
    b32 pen_pressed;
    b32 pen_zoom_hold;
    b32 pen_scrub_hold;          // Pen contact used for Ctrl+Alt brush resize; ignored until the tip lifts.
    b32 mouse_scrub_hold;        // LMB used for Ctrl+Alt resize stays inert until release.

    b32 is_panning;
    b32 was_panning;
    b32 waiting_for_pan_input; // Start panning from GUI menu.

    v2l pan_start;
    v2l pan_point;

    b32 should_quit;
    u32 window_id;

    i32 num_pressure_results;
    i32 num_point_results;
    b32 stopped_panning;

    b32 force_next_frame;  // Used for IMGUI, since some operations take 1+ frames.
    i32 wake_after_ms;     // Non-zero: redraw after this long even without input. Cleared every frame.

    // SDL Cursors
    SDL_Cursor* cursor_default;
    SDL_Cursor* cursor_hand;
    SDL_Cursor* cursor_crosshair;
    SDL_Cursor* cursor_pick;  // High-contrast crosshair for the eyedropper and lasso.
    SDL_Cursor* cursor_eyedropper;
    SDL_Cursor* cursor_membrane;
    u32 cursor_eyedropper_color;
    i32 cursor_eyedropper_scale;
    SDL_Cursor* cursor_sizeall;
    SDL_Cursor* cursor_brush;  // Custom cursor.
#if MILTON_HARDWARE_BRUSH_CURSOR
    SDL_Cursor* cursor_brush_outline;
    i32 cursor_brush_radius, cursor_brush_shape;
    f32 cursor_brush_aspect, cursor_brush_angle;
    bool cursor_brush_cached;
#endif

    // Current keyboard layout.
    LayoutType keyboard_layout;

    SDL_Window* window;
    mlt::SDL3Pen pen;
    mlt::TabletFrame tablet;
    bool legacy_tablet;
    Uint32 legacy_event;
    Uint32 pen_history_event;

    PlatformSpecific* specific;

    float ui_scale;
};

typedef enum HistoryDebug
{
    HistoryDebug_NOTHING,

    HistoryDebug_RECORD,
    HistoryDebug_REPLAY,
} HistoryDebug;

typedef struct MiltonStartupFlags
{
    HistoryDebug history_debug;
} MiltonStartupFlags;

typedef struct TabletState_s TabletState;

int milton_main(bool is_fullscreen, char* file_to_open);

void    platform_init(PlatformState* platform, SDL_Window* window);
void    platform_deinit(PlatformState* platform);

void    platform_setup_cursor(Arena* arena, PlatformState* platform);
void    platform_update_eyedropper_cursor(PlatformState* platform, v3f rgb, f32 scale);
#if MILTON_HARDWARE_BRUSH_CURSOR
bool    platform_update_brush_cursor(PlatformState* platform, i32 radius, i32 shape, f32 aspect, f32 angle);
#endif

void    platform_cursor_set_position(PlatformState* platform, v2i pos);
// Get cursor position in client-rect space, whether or not it is within the client rect.
v2i     platform_cursor_get_position(PlatformState* platform);

EasyTabResult platform_handle_sysevent(PlatformState* platform, const SDL_Event& native_event);
#if defined(_WIN32)
bool          platform_is_ink_event(const SDL_Event& event);
EasyTabResult platform_handle_ink_event(const SDL_Event& event, v2i* position);
bool          platform_ink_in_proximity();
#endif
void          platform_event_tick();

void*   platform_allocate(size_t size);
#define platform_deallocate(pointer) platform_deallocate_internal((void**)&(pointer));
void    platform_deallocate_internal(void** ptr);
float   platform_ui_scale(PlatformState* p);
void    platform_point_to_pixel(PlatformState* ps, v2l* inout);
void    platform_point_to_pixel_i(PlatformState* ps, v2i* inout);
void    platform_pixel_to_point(PlatformState* ps, v2l* inout);

#define milton_log platform_milton_log
#define milton_log_args platform_milton_log_args
void    milton_fatal(const char* message);
void    milton_die_gracefully(char* message);

int platform_titlebar_height(PlatformState* p);

void cursor_show();
void cursor_hide();

enum FileKind
{
    FileKind_IMAGE,
    FileKind_MILTON_CANVAS,
    FileKind_VIDEO_AVI,
    FileKind_VIDEO_MP4,
    FileKind_VIDEO_WEBM,
    FileKind_GIF,

    FileKind_SPECKLE_MAP,
    FileKind_COUNT,
};


#if !defined(MAX_PATH) && defined(PATH_MAX)
    #define MAX_PATH PATH_MAX
#endif

// BACKWARDS-COMPATIBILITY NOTE: Should only grow down.
struct PlatformSettings
{
    // Store the window size at the time of quitting.
    i32 width;
    i32 height;

    // Last opened file.
    PATH_CHAR last_mlt_file[MAX_PATH];

    // GUI settings.
    i32 brush_window_left;
    i32 brush_window_top;
    i32 brush_window_width;
    i32 brush_window_height;

    i32 layer_window_left;
    i32 layer_window_top;
    i32 layer_window_width;
    i32 layer_window_height;

    // Window layout revision. Older layouts had the picker at the left.
    i32 layout_version;

    // Right panel splits. Appended: older settings files load without them.
    i32 picker_size;
    i32 bookmarks_height;
    i32 panel_collapsed;  // Bits: 1 picker, 2 layers, 4 bookmarks.
    i32 tool_options_collapsed;
    i32 perspective_visible;
    i32 perspective_collapsed;
    i32 toolbar_on_right;
    // Color, Layers, Bookmarks. A zero side restores the original right dock.
    i32 pane_side[3];
    i32 pane_x[3];
    i32 pane_y[3];
    // Tool Options and Perspective. Zero side means attached to the toolbar.
    i32 tool_pane_side[2];
    i32 tool_pane_x[2];
    i32 tool_pane_y[2];
    i32 animation_visible;
};

// Defined in platform_windows.cc
FILE*   platform_fopen(const PATH_CHAR* fname, const PATH_CHAR* mode);

// Returns a 0-terminated string with the full path of the target file.
// If the user cancels the operation it returns NULL.
PATH_CHAR*   platform_open_dialog(FileKind kind);
PATH_CHAR*   platform_save_dialog(FileKind kind);

void    platform_dialog(const char* info, const char* title);
b32     platform_dialog_yesno(const char* info, const char* title);
b32     platform_ffmpeg_verify(const char* executable_path, char* version, size_t version_size);
b32     platform_create_temp_directory(const PATH_CHAR* prefix, PATH_CHAR* result, size_t capacity);
void    platform_remove_temp_directory(const PATH_CHAR* path);
void*   platform_process_start(const char* command);
b32     platform_process_poll(void* process, b32* finished, int* exit_code);
void    platform_process_stop(void* process);

// NOTE: These constants end with an underscore in order to prevent issues on
// macOS where the Objective-C headers define macros `YES` and `NO` as part of
// the `BOOL` type. Removing the underscores and compiling on macOS causes the
// compiler to attempt macro expansion on these names resulting in errors.
enum YesNoCancelAnswer
{
    YES_,
    NO_,
    CANCEL_,
};
YesNoCancelAnswer platform_dialog_yesnocancel(const char* info, const char* title);

void    platform_load_gl_func_pointers();

void    platform_fname_at_exe(PATH_CHAR* fname, size_t len);
b32     platform_move_file(PATH_CHAR* src, PATH_CHAR* dest);

void str_to_path_char(char* str, PATH_CHAR* out, size_t out_sz);
// void path_char_to_str(char* str, PATH_CHAR* out, size_t out_sz);

enum DeleteErrorTolerance
{
    DeleteErrorTolerance_NONE         = 1<<0,
    DeleteErrorTolerance_OK_NOT_EXIST = 1<<1,
};
b32     platform_delete_file_at_config(PATH_CHAR* fname, int error_tolerance);
void    platform_fname_at_config(PATH_CHAR* fname, size_t len);

// Does *not* verify link. Do not expose to user facing inputs.
void    platform_open_link(char* link);

WallTime platform_get_walltime();

u64 difference_in_ms(WallTime start, WallTime end);

void    platform_cursor_hide();
void    platform_cursor_show();

i32 platform_monitor_refresh_hz();

// Microsecond (us) resolution timer.
u64 perf_counter();
float perf_count_to_sec(u64 counter);

u64 platform_dedicated_vram_bytes();  // Largest hardware adapter's dedicated VRAM, or 0 if unavailable.

// System resource readout. Fields that can't be queried are negative.
struct SystemStats
{
    float cpu_percent;        // Whole-machine CPU utilisation.
    float gpu_percent;        // Whole-machine GPU 3D engine utilisation.
    float gpu_app_percent;    // Share of that used by this process.
    double vram_used_mb;      // This process.
    double vram_total_mb;     // Dedicated memory on the selected hardware adapter.
    double vram_system_used_mb;
    double ram_used_mb;       // This process (working set).
    double ram_total_mb;      // Physical memory in the machine.
    double ram_system_used_mb;
};
void platform_system_stats(SystemStats* out);

    
#if defined(__cplusplus)
}
#endif

#if defined(_WIN32)
#include "platform_windows.h"
#elif defined(__linux__) || defined(__MACH__)
#include "platform_unix.h"
#endif
