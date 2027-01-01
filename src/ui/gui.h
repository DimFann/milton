// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license


#pragma once

#include "utils.h"
#include "app/backend_settings.h"
#include "vector.h"

struct Arena;
struct MiltonInput;
struct Milton;
struct PlatformState;
struct MiltonSettings;

enum ColorPickerFlags
{
    ColorPickerFlags_NOTHING = 0,

    ColorPickerFlags_WHEEL_ACTIVE    = (1 << 1),
    ColorPickerFlags_TRIANGLE_ACTIVE = (1 << 2)
};

struct PickerData
{
    v2f a;  // White (saturation = 0, value = 1).
    v2f b;  // Black (value = 0).
    v2f c;  // Points to chosen hue.         (full color)

    v3f  hsv;
};

constexpr int PICKER_HISTORY_COUNT = 10;

struct ColorButton
{
    i32 x;
    i32 y;
    i32 w;
    i32 h;

    v4f rgba;

    ColorButton* next;
};

struct ColorPicker
{
    v2i     center;  // In screen pixel coordinates.
    i32     bounds_radius_px;
    Rect    bounds;  // The wheel's square, which can be narrower than the docked panel.
    i32     panel_left;   // Horizontal extent of the docked panel. Equal = the wheel bounds.
    i32     panel_right;
    i32     controls_height;
    float   wheel_radius;
    float   wheel_half_width;
    v4f     bg_color;        // Picker panel background, follows the UI theme.
    v3f     canvas_color;    // Shown in the background colour swatch at the wheel's bottom left.
    int     fixed_triangle;  // Non-zero: triangle does not rotate with the hue.

    u32*    pixels;  // Blit this to render picker. Dimensions: picker_get_bounds(..)

    PickerData data;

    ColorButton* color_buttons;

    int flags;  // ColorPickerFlags
};

enum ColorPickResult
{
    ColorPickResult_NOTHING,
    ColorPickResult_CHANGE_COLOR,
};

struct GuiButton
{
    Rect            rect;
    Bitmap          bitmap;
};

enum ExporterState
{
    ExporterState_EMPTY,
    ExporterState_GROWING_RECT,
    ExporterState_SELECTED,
};

struct Exporter
{
    ExporterState state;
    b32 use_selection;
    int format_index;
    int loop_count;
    // Pivot: The raster point where we click to begin the rectangle
    v2i pivot;
    // Needle, the point that we drag.
    v2i needle;

    v2i resolution;
    i32 resolution_axis;
    char resolution_text[2][24];
    bool editing_resolution[2];
};

// State machine for gui
enum MiltonGuiFlags
{
    MiltonGuiFlags_NONE,

    MiltonGuiFlags_SHOWING_PREVIEW   = 1 << 0,
};

enum GuiDockSide
{
    GuiDock_RIGHT,
    GuiDock_LEFT,
    GuiDock_FLOATING,
    GuiDock_OUTER_LEFT,
    GuiDock_OUTER_RIGHT,
    GuiDock_TOOLBAR,
};

enum GuiPane
{
    GuiPane_COLOR,
    GuiPane_LAYERS,
    GuiPane_BOOKMARKS,
    GuiPane_TOOL_OPTIONS,
    GuiPane_PERSPECTIVE,
    GuiPane_COUNT,
};

struct GuiPanePlacement
{
    GuiDockSide side;
    v2f position;  // Floating top-left, in screen pixels.
    v2f grab_offset;
    bool dragging;
    f32 height; // Last rendered height of an auto-sized pane. Zero when hidden.
    f32 bottom; // Screen-space lower edge, including the title bar when collapsed.
};

struct MiltonGui
{
    b32 menu_visible;
    b32 visible;
    b32 show_help_widget;
    b32 focus_tablet_settings;
    BackendSettings backend;
    bool prefer_legacy_tablet;
    bool pending_legacy_tablet;
    b32 show_hotkeys;
    b32 show_flight_path;
    bool show_animation;
    b32 show_perspective;
    i32 perspective_dragging;
    b32 perspective_dragging_radius;
    b32 perspective_dragging_opposite_radius;
    b32 perspective_dragging_fixture;
    v2l perspective_drag_fixture_pointer;
    b32 perspective_snap_pending;
    b32 perspective_snap_active;
    i32 perspective_snap_point;
    b32 perspective_snap_vertical;
    v2f perspective_snap_axis;
    v2l perspective_snap_origin;
    v2l perspective_snap_press_origin;
    PerspectiveFisheyeCurve perspective_snap_curve;
    double perspective_snap_curve_parameter;

    b32 owns_user_input;
    b32 did_hit_button;  // Avoid multiple clicks.

    int flags;  // MiltonGuiFlags

    i32 history;

    ColorPicker picker;
    // Shift+Alt picker drawn at the cursor. Shares its colour with `picker`; has no history buttons.
    ColorPicker hud;
    b32 hud_visible;
    b32 hud_owns_input;  // A press began while the HUD was up; swallow it until release.
    v3f pending_background_color;
    i32 background_picker_source;
    b32 background_picker_active;
    b32 background_picker_requested;  // The wheel's background swatch was clicked; open the popup.
    u32 background_picker_popup_id;  // ImGuiID of the open popup.

    // Brief path highlight of the stroke chosen by the Nearest button.
    i32 nearest_highlight_layer_id;
    i32 nearest_highlight_stroke_id;
    u32 nearest_highlight_start_ms;  // 0 = no highlight.

    Exporter exporter;

    v2i preview_pos;  // If rendering brush preview, this is where to do it.
    v2i preview_pos_prev;  // Keep the previous position to clear the canvas.

    f32 scale;

    GuiPanePlacement panes[GuiPane_COUNT];
    b32 toolbar_on_right;
    bool toolbar_dragging;
    f32 toolbar_grab_offset;
    i32 membrane_gap;
    i32 membrane_tension;
    i32 membrane_outside_pressure;
    i32 membrane_step;
    i32 membrane_smoothness;
    i32 picker_title_y;

    // The pane column width is shared across both edges and floating panes.
    f32 panel_width;      // Pixels. User resizable.
    f32 picker_size;      // Wheel diameter in pixels. 0 = the panel width.
    f32 picker_max_size;  // Set by the layout so the panels below keep their minimum height. 0 = none.
    f32 bookmarks_height; // Pixels. 0 = half the picker's height.
    b32 picker_collapsed;
    b32 layers_collapsed;
    b32 bookmarks_collapsed;
    b32 tool_options_collapsed;
    b32 perspective_collapsed;
    i32 panel_screen_w;   // Screen width the panel is anchored to.

    MiltonSettings* original_settings;

};

//
// GUI API
//
// Call from the main loop before milton_update

void milton_imgui_tick(MiltonInput* input, PlatformState* platform_state,  Milton* milton);



//
void                gui_init(Arena* root_arena, MiltonGui* gui, f32 scale);
// Uploads the toolbar and panel icons. Needs the GL context that renders ImGui.
void                gui_load_icons();
void                gui_save_tool_state(Milton* milton);
// Lays out the picker and its color buttons to fill its panel at the current placement.
void                gui_anchor_picker_top_right(MiltonGui* gui, i32 screen_width);
void                gui_toggle_menu_visibility(MiltonGui* gui);
void                gui_toggle_help(MiltonGui* gui);
v3f                 gui_get_picker_rgb(MiltonGui* gui);

// Returns true if the GUI consumed input. False if the GUI wasn't affected
b32                 gui_consume_input(MiltonGui* gui, MiltonInput const* input);
// Call on every press: toggles the background picker from its swatch, and closes it for any press on
// the colour pane outside it. Returns true if it closed the popup, so the press reaches the pane.
b32                 gui_background_picker_press(MiltonGui* gui, v2i point, b32 can_open);
void                gui_imgui_set_ungrabbed(MiltonGui* gui);
void                gui_picker_from_rgb(ColorPicker* picker, v3f rgb);

void exporter_init(Exporter* exporter);
b32 exporter_input(Exporter* exporter, MiltonInput* input);  // True if exporter changed

// Returns true if point is over a GUI element
b32 gui_point_hovers(MiltonGui* gui, v2i point);
// True when the color picker is drawn and accepts input (GUI visible, picker not collapsed).
b32 gui_picker_shown(MiltonGui* gui);
// Shows the Shift+Alt picker centred on `point`, kept inside the screen.
void gui_hud_picker_open(MiltonGui* gui, v2i point, v2i screen_size);
void gui_hud_picker_close(MiltonGui* gui);


// Color Picker API
void    picker_init(ColorPicker* picker);
b32     picker_hits_wheel(ColorPicker* picker, v2f point);
float   picker_wheel_get_angle(ColorPicker* picker, v2f point);
v3f     picker_hsv_from_point(ColorPicker* picker, v2f point);
Rect    picker_get_bounds(ColorPicker* picker);
Rect    get_bounds_for_picker_and_colors(ColorPicker* picker);
// When a selected color is used in a stroke, call this to update the color
// button list.
b32  gui_mark_color_used(MiltonGui* gui);
void gui_deactivate(MiltonGui* gui);

// Eye Dropper
void eyedropper_input(MiltonGui* gui, u32* canvas_buffer, i32 w, i32 h, v2i point);

