// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license


#include "gui.h"

#define IMGUI_DEFINE_MATH_OPERATORS
#include "imgui_internal.h"
#include "localization.h"
#include "color.h"
#include "renderer.h"
#include "milton.h"
#include "persist.h"
#include "platform.h"


void settings_init(MiltonSettings* s);  // milton.cc
static void milton_update_brushes(Milton* milton);

#define GUI_PANEL_MIN_WIDTH 160
#define GUI_PANEL_MAX_WIDTH 480
#define GUI_TOOL_OPTIONS_WIDTH 230
static const f32 kToolButtonSize = 30;
static const f32 kToolsPanelWidth = kToolButtonSize + 2*4;

static bool
gui_dock_is_left(GuiDockSide side)
{
    return side == GuiDock_LEFT || side == GuiDock_OUTER_LEFT;
}

static GuiDockSide
gui_dock_column(const MiltonGui* gui, GuiDockSide side)
{
    // When the toolbar switches edges, merge the two columns on the vacated side.
    if ( side == GuiDock_OUTER_LEFT && gui->toolbar_on_right ) { return GuiDock_LEFT; }
    if ( side == GuiDock_OUTER_RIGHT && !gui->toolbar_on_right ) { return GuiDock_RIGHT; }
    return side;
}

static f32
gui_panel_width_limit(const MiltonGui* gui, f32 screen_width)
{
    const f32 min_width = gui->scale*GUI_PANEL_MIN_WIDTH;
    const f32 max_width = min(gui->scale*GUI_PANEL_MAX_WIDTH, screen_width*0.6f);
    return clamp(gui->panel_width, min_width, max(max_width, min_width));
}

static f32
gui_toolbar_inset(const MiltonGui* gui, f32 screen_width, f32 pane_width)
{
    const GuiDockSide outer = gui->toolbar_on_right ? GuiDock_OUTER_RIGHT : GuiDock_OUTER_LEFT;
    for ( const GuiPanePlacement& pane : gui->panes ) {
        if ( pane.side == outer ) {
            return min(pane_width, max(0.0f, screen_width - gui->scale*kToolsPanelWidth));
        }
    }
    return 0.0f;
}

static f32
gui_toolbar_x(const MiltonGui* gui, f32 screen_width)
{
    const f32 width = 2.0f * (i32)(min(gui_panel_width_limit(gui, screen_width), screen_width)*0.5f);
    const f32 inset = gui_toolbar_inset(gui, screen_width, width);
    return gui->toolbar_on_right ? max(0.0f, screen_width - gui->scale*kToolsPanelWidth - inset) : inset;
}

static f32
gui_tool_options_x(const MiltonGui* gui, f32 screen_width)
{
    const f32 toolbar = gui_toolbar_x(gui, screen_width);
    return gui->toolbar_on_right ? max(0.0f, toolbar - gui->scale*(6 + GUI_TOOL_OPTIONS_WIDTH))
                                 : toolbar + gui->scale*(kToolsPanelWidth + 6);
}

static f32
gui_dock_pane_x(const MiltonGui* gui, GuiDockSide side, f32 screen_width, f32 pane_width)
{
    const bool left = gui_dock_is_left(side);
    const bool toolbar_at_side = left != (bool)gui->toolbar_on_right;
    f32 inset = 0.0f;
    if ( toolbar_at_side && (side == GuiDock_LEFT || side == GuiDock_RIGHT) ) {
        const f32 tools = gui->scale * (kToolsPanelWidth + 6 + GUI_TOOL_OPTIONS_WIDTH + 6);
        inset = min(tools + gui_toolbar_inset(gui, screen_width, pane_width), max(0.0f, screen_width - pane_width));
    }
    return left ? inset : screen_width - pane_width - inset;
}

static GuiDockSide
gui_pane_dock_target(const MiltonGui* gui, f32 x, f32 screen_width, f32 width)
{
    const f32 left_dock = gui_dock_pane_x(gui, GuiDock_LEFT, screen_width, width);
    const f32 right_dock = gui_dock_pane_x(gui, GuiDock_RIGHT, screen_width, width);
    const f32 left_gap = x - left_dock;
    const f32 right_gap = right_dock - x;
    if ( min(left_gap, right_gap) > gui->scale*40 ) { return GuiDock_FLOATING; }

    // The near half of the space between an inner dock and the window edge belongs to the outer dock.
    if ( left_gap < right_gap ) {
        return !gui->toolbar_on_right && x < left_dock*0.5f ? GuiDock_OUTER_LEFT : GuiDock_LEFT;
    }
    const f32 outer_right = screen_width - width;
    return gui->toolbar_on_right && x > (right_dock + outer_right)*0.5f ? GuiDock_OUTER_RIGHT : GuiDock_RIGHT;
}

static void
gui_canvas_side_bounds(const MiltonGui* gui, f32 screen_width, f32* left, f32* right)
{
    const f32 options = gui_tool_options_x(gui, screen_width);
    *left = gui->toolbar_on_right ? 0.0f : options + gui->scale*GUI_TOOL_OPTIONS_WIDTH;
    *right = gui->toolbar_on_right ? options : screen_width;
    const f32 width = (f32)(gui->picker.panel_right - gui->picker.panel_left);
    for ( const GuiPanePlacement& pane : gui->panes ) {
        if ( pane.side == GuiDock_FLOATING ) { continue; }
        const f32 x = gui_dock_pane_x(gui, pane.side, screen_width, width);
        if ( gui_dock_is_left(pane.side) ) {
            *left = max(*left, x + width);
        } else {
            *right = min(*right, x);
        }
    }
    *left = clamp(*left, 0.0f, screen_width);
    *right = clamp(*right, *left, screen_width);
}

static void picker_update_points(ColorPicker* picker, float angle);
static void update_button_bounds(ColorPicker* picker, f32 ui_scale);

// ---- Icons: white-on-transparent PNGs from icons/, embedded by shadergen and tinted when drawn.
#if defined(_WIN32)
#pragma warning(push, 0)
#endif
extern "C" {
#include "stb_image.h"
}
#include "icons.gen.h"
#if defined(_WIN32)
#pragma warning(pop)
#endif

// Keep in sync with output_icons() in shadergen.cc.
enum GuiIcon
{
    GuiIcon_ADD, GuiIcon_BLUR, GuiIcon_BRUSH, GuiIcon_ERASE, GuiIcon_FILL, GuiIcon_GRID, GuiIcon_LASSO,
    GuiIcon_LINE, GuiIcon_RECT, GuiIcon_RENAME, GuiIcon_SAVE, GuiIcon_TRASH, GuiIcon_WRENCH,
    GuiIcon_MERGE_DOWN, GuiIcon_EYE_OPEN, GuiIcon_EYE_CLOSED,
    GuiIcon_FLIP, GuiIcon_HOME, GuiIcon_NEAREST, GuiIcon_RESET_ROTATION, GuiIcon_RESET_ZOOM,

    GuiIcon_COUNT
};

static GLuint g_icon_textures[GuiIcon_COUNT];

// Uploads a monochrome icon with box-filtered mip levels so it stays smooth at small sizes.
// RGB is forced to white so the draw tint alone sets the colour and edges don't darken.
static GLuint
gui_upload_icon(const unsigned char* png, int png_size)
{
    int w = 0, h = 0, n = 0;
    unsigned char* px = stbi_load_from_memory(png, png_size, &w, &h, &n, 4);
    if ( !px ) { return 0; }
    for ( int i = 0; i < w*h; ++i ) { px[i*4+0] = px[i*4+1] = px[i*4+2] = 255; }

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    int level = 0;
    for ( ;; ) {
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        if ( w == 1 && h == 1 ) { break; }
        const int nw = max(w / 2, 1);
        const int nh = max(h / 2, 1);
        for ( int y = 0; y < nh; ++y ) {
            for ( int x = 0; x < nw; ++x ) {
                const int x0 = min(x*2, w-1), x1 = min(x*2+1, w-1);
                const int y0 = min(y*2, h-1), y1 = min(y*2+1, h-1);
                const int a = px[(y0*w+x0)*4+3] + px[(y0*w+x1)*4+3] + px[(y1*w+x0)*4+3] + px[(y1*w+x1)*4+3];
                unsigned char* dst = &px[(y*nw+x)*4];
                dst[0] = dst[1] = dst[2] = 255;
                dst[3] = (unsigned char)((a + 2) / 4);
            }
        }
        w = nw;
        h = nh;
        ++level;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, level);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    stbi_image_free(px);
    return tex;
}

void
gui_load_icons()
{
#define ICON(id, name) g_icon_textures[id] = gui_upload_icon(g_icon_##name##_png, (int)sizeof(g_icon_##name##_png))
    ICON(GuiIcon_ADD, add);
    ICON(GuiIcon_BLUR, blur);
    ICON(GuiIcon_BRUSH, brush);
    ICON(GuiIcon_ERASE, erase);
    ICON(GuiIcon_FILL, fill);
    ICON(GuiIcon_GRID, grid);
    ICON(GuiIcon_LASSO, lasso);
    ICON(GuiIcon_LINE, line);
    ICON(GuiIcon_RECT, rect);
    ICON(GuiIcon_RENAME, rename);
    ICON(GuiIcon_SAVE, save);
    ICON(GuiIcon_TRASH, trash);
    ICON(GuiIcon_WRENCH, wrench);
    ICON(GuiIcon_MERGE_DOWN, mergedown);
    ICON(GuiIcon_EYE_OPEN, eye_open);
    ICON(GuiIcon_EYE_CLOSED, eye_closed);
    ICON(GuiIcon_FLIP, flip);
    ICON(GuiIcon_HOME, home);
    ICON(GuiIcon_NEAREST, nearest);
    ICON(GuiIcon_RESET_ROTATION, reset_rotation);
    ICON(GuiIcon_RESET_ZOOM, reset_zoom);
#undef ICON
}

// Draws `icon` as a non-interactive square of the given side, or `fallback` text if it isn't loaded.
static void
gui_icon_image(GuiIcon icon, const char* fallback, f32 side)
{
    const GLuint tex = g_icon_textures[icon];
    if ( !tex ) {
        ImGui::Text("%s", fallback);
        return;
    }
    ImGui::Image((ImTextureID)(intptr_t)tex, ImVec2(side, side), ImVec2(0, 0), ImVec2(1, 1),
                 ImGui::GetStyle().Colors[ImGuiCol_Text]);
}

// A button showing `icon` tinted with the text colour, or `fallback` text if the icon isn't loaded.
// `id` must be unique in the current ID scope.
static bool
gui_icon_button(const char* id, GuiIcon icon, const char* fallback, ImVec2 size, f32 icon_size)
{
    const GLuint tex = g_icon_textures[icon];
    if ( !tex ) {
        char label[96];
        snprintf(label, sizeof(label), "%s###%s", fallback, id);
        return ImGui::Button(label, size);
    }
    char label[96];
    snprintf(label, sizeof(label), "###%s", id);
    const bool pressed = ImGui::Button(label, size);
    const ImVec2 mn = ImGui::GetItemRectMin();
    const ImVec2 mx = ImGui::GetItemRectMax();
    const f32 side = min(icon_size, min(mx.x - mn.x, mx.y - mn.y));
    const ImVec2 c = ImVec2(floorf((mn.x + mx.x - side)*0.5f), floorf((mn.y + mx.y - side)*0.5f));
    ImGui::GetWindowDrawList()->AddImage((ImTextureID)(intptr_t)tex, c, ImVec2(c.x + side, c.y + side),
                                         ImVec2(0, 0), ImVec2(1, 1), ImGui::GetColorU32(ImGuiCol_Text));
    return pressed;
}

// Square icon button sized to the current frame height, for inline row and toolbar actions.
static bool
gui_small_icon_button(const char* id, GuiIcon icon, const char* fallback)
{
    const f32 h = ImGui::GetFrameHeight();
    return gui_icon_button(id, icon, fallback, ImVec2(h, h), floorf(h*0.8f));
}

static i32
gui_menu_bar_height(f32 ui_scale)
{
    return (i32)ceilf(ImGui::GetCurrentContext() ? ImGui::GetFrameHeight() : ui_scale*30);
}

// Height of a docked panel's title bar (ImGui titles are one frame high).
static i32
gui_panel_title_height(f32 ui_scale)
{
    return (i32)ceilf(ImGui::GetCurrentContext() ? ImGui::GetFrameHeight() : ui_scale*20);
}

static i32
gui_picker_min_radius(f32 ui_scale)
{
    return (i32)(ui_scale*50);
}

enum BackgroundPickerSource
{
    BackgroundPickerSource_NONE,
    BackgroundPickerSource_SWATCH,
    BackgroundPickerSource_MENU,
};

static void
gui_background_picker(Milton* milton, BackgroundPickerSource source)
{
    MiltonGui* gui = milton->gui;
    v3f color = gui->background_picker_source == source
                ? gui->pending_background_color : milton->view->background_color;
    bool changed = source == BackgroundPickerSource_SWATCH
                   ? ImGui::ColorPicker3("##bg_color", color.d, ImGuiColorEditFlags_NoSidePreview)
                   : ImGui::ColorEdit3(loc(TXT_color), color.d);
    bool active = ImGui::IsItemActive();
    if ( changed ) {
        gui->pending_background_color = clamp_01(color);
        gui->background_picker_source = source;
        gpu_set_background_preview(milton->renderer, true, milton->view->background_color,
                                   gui->pending_background_color);
    }
    if ( gui->background_picker_source == source ) {
        gui->background_picker_active = active;
    }
}

static void
gui_background_picker_popup(Milton* milton)
{
    if ( !ImGui::IsPopupOpen("bg_picker") ) { return; }
    const f32 s = milton->gui->scale;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const f32 top = milton->gui->menu_visible ? ImGui::GetFrameHeight() : 0.0f;
    const ColorPicker& picker = milton->gui->picker;
    const bool open_right = gui_dock_is_left(milton->gui->panes[GuiPane_COLOR].side)
                            || (f32)picker.panel_left < s*(GUI_TOOL_OPTIONS_WIDTH + 6);
    const f32 popup_x = open_right ? (f32)picker.panel_right + s*6 : (f32)picker.panel_left - s*6;
    const f32 width = s*GUI_TOOL_OPTIONS_WIDTH;
    ImGui::SetNextWindowPos(ImVec2(clamp(popup_x - (open_right ? 0.0f : width),
                                        0.0f, max(0.0f, display.x - width)),
                                  top + s*6));
    ImGui::SetNextWindowSize(ImVec2(s*GUI_TOOL_OPTIONS_WIDTH, 0));
    ImGui::SetNextWindowSizeConstraints(ImVec2(s*GUI_TOOL_OPTIONS_WIDTH, 0),
                                      ImVec2(s*GUI_TOOL_OPTIONS_WIDTH, max(1.0f, display.y - top - s*12)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(s*6, s*4));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(s*6, s*3));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(s*4, s*2));
    if ( ImGui::BeginPopup("bg_picker", ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings) ) {
        ImGui::PushItemWidth(ImGui::GetContentRegionAvailWidth());
        gui_background_picker(milton, BackgroundPickerSource_SWATCH);
        ImGui::PopItemWidth();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvailWidth());
        ImGui::TextDisabled("Preview is approximate until released.");
        ImGui::PopTextWrapPos();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(3);
}

static void
gui_commit_background_picker(MiltonInput* input, Milton* milton)
{
    MiltonGui* gui = milton->gui;
    if ( gui->background_picker_source != BackgroundPickerSource_NONE
         && !gui->background_picker_active && !ImGui::IsMouseDown(0) ) {
        if ( gui->pending_background_color != milton->view->background_color ) {
            milton_commit_background_color(milton, gui->pending_background_color);
            input->flags |= MiltonInputFlags_FULL_REFRESH | MiltonInputFlags_BACKGROUND_CHANGED;
        }
        gpu_set_background_preview(milton->renderer, false, {}, {});
        gui->background_picker_source = BackgroundPickerSource_NONE;
    }
}

// Moves `src` to the position `dst` currently occupies in the layer list (as displayed, top first).
static void
layer_reorder(CanvasState* canvas, Layer* src, Layer* dst)
{
    // Is src above dst? (next = higher layer)
    bool src_above = false;
    for ( Layer* l = src->prev; l; l = l->prev ) {
        if ( l == dst ) { src_above = true; break; }
    }

    // Unlink src.
    if ( src->prev ) { src->prev->next = src->next; }
    if ( src->next ) { src->next->prev = src->prev; }

    if ( src_above ) {
        // Take dst's place; dst moves up. Insert directly below dst.
        Layer* below = dst->prev;
        src->prev = below;
        src->next = dst;
        dst->prev = src;
        if ( below ) { below->next = src; }
    }
    else {
        // Take dst's place; dst moves down. Insert directly above dst.
        Layer* above = dst->next;
        src->prev = dst;
        src->next = above;
        dst->next = src;
        if ( above ) { above->prev = src; }
    }

    Layer* root = dst;
    while ( root->prev ) { root = root->prev; }
    canvas->root_layer = root;
}

// Fill the space beneath a lone pane without intercepting canvas or pane input.
static void
gui_draw_dock_background(GuiDockSide side, ImVec2 pos, ImVec2 size)
{
    char id[32];
    snprintf(id, sizeof(id), "##dock_background_%d", (int)side);
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                                   | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings
                                   | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing;
    if ( ImGui::Begin(id, NULL, flags) ) {
        ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->PushClipRectFullScreen();
        draw->AddRectFilled(pos, pos + size, ImGui::GetColorU32(ImGuiCol_WindowBg));
        draw->PopClipRect();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

// A thin invisible strip that can be dragged to resize the panel. Returns true while dragging and
// stores the drag offset (from where the drag started) in `delta`.
static bool
panel_resize_handle(const char* id, ImVec2 pos, ImVec2 size, ImVec2* delta)
{
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus;
    bool dragging = false;
    if ( ImGui::Begin(id, NULL, flags) ) {
        // Docked panes are submitted after their handles and sent behind them.
        ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());
        ImGui::InvisibleButton("##handle", size);
        bool active = ImGui::IsItemActive();
        if ( ImGui::IsItemHovered() || active ) {
            ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y),
                                                      ImGui::GetColorU32(ImVec4(0.4f, 0.6f, 0.9f, active ? 0.8f : 0.5f)));
        }
        if ( active ) {
            *delta = ImGui::GetMouseDragDelta(0, 0.0f);
            dragging = true;
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    return dragging;
}

// Moves `src` to the position `dst` currently occupies in the layer list (as displayed, top first).
// (layer_reorder is defined above.)

static bool
gui_picker_slider_row(const char* label, const char* unit, v3f* hsv, int channel, float track_width, float field_width)
{
    ImGui::PushID(channel);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine();

    const float limit = channel == 0 ? 360.0f : 100.0f;
    float value = clamp(hsv->d[channel] * (channel == 0 ? 1.0f : 100.0f), 0.0f, limit);
    const auto& style = ImGui::GetStyle();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetFrameHeight();
    const float half_thumb = min(height * 0.21f, track_width * 0.15f);
    const float inset = half_thumb;
    const float left = pos.x + inset;
    const float right = pos.x + track_width - inset;
    const float top = pos.y + height * 0.24f;
    const float bottom = pos.y + height * 0.53f;
    const int segments = channel == 0 ? 6 : 1;
    auto gradient_color = [&](float t) {
        v3f sample = *hsv;
        if ( channel == 0 ) { sample = v3f{360.0f * t, 1.0f, 1.0f}; }
        else { sample.d[channel] = t; }
        v3f rgb = hsv_to_rgb(sample);
        return ImGui::GetColorU32(ImVec4(rgb.r, rgb.g, rgb.b, 1.0f));
    };
    for ( int i = 0; i < segments; ++i ) {
        float start = (float)i / segments;
        float end = (float)(i + 1) / segments;
        ImU32 a = gradient_color(start);
        ImU32 b = gradient_color(end);
        draw->AddRectFilledMultiColor(ImVec2(lerp(left, right, start), top),
                                      ImVec2(lerp(left, right, end), bottom), a, b, b, a);
    }

    ImGui::InvisibleButton("##track", ImVec2(track_width, height));
    bool changed = false;
    if ( ImGui::IsItemActive() && ImGui::IsMouseDown(0) ) {
        float selected = clamp((ImGui::GetIO().MousePos.x - left) / (right - left), 0.0f, 1.0f) * limit;
        changed = value != selected;
        value = selected;
    }

    ImGui::SameLine();
    int number = (int)roundf(value);
    ImGui::PushItemWidth(field_width);
    if ( ImGui::InputInt("##value", &number, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue) ) {
        value = (float)clamp(number, 0, (int)limit);
        changed = true;
    }
    ImGui::PopItemWidth();
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    ImGui::TextUnformatted(unit);

    const float x = lerp(left, right, clamp(value / limit, 0.0f, 1.0f));
    draw->AddTriangleFilled(ImVec2(x, bottom + 1.0f),
                            ImVec2(x - half_thumb, pos.y + height * 0.94f),
                            ImVec2(x + half_thumb, pos.y + height * 0.94f),
                            ImGui::GetColorU32(ImGuiCol_Text));
    if ( changed ) {
        hsv->d[channel] = clamp(value, 0.0f, limit) / (channel == 0 ? 1.0f : 100.0f);
    }
    ImGui::PopID();
    return changed;
}

static void
gui_draw_picker_contents(MiltonInput* input, Milton* milton)
{
    ColorPicker* picker = &milton->gui->picker;
    const Rect pbounds = get_bounds_for_picker_and_colors(picker);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(ImVec2((f32)pbounds.left, (f32)pbounds.top),
                       ImVec2((f32)pbounds.right, (f32)pbounds.bottom), false);
    draw->AddCallback([](const ImDrawList*, const ImDrawCmd* cmd) {
        gpu_draw_ui_picker((RenderBackend*)cmd->UserCallbackData, cmd->ClipRect.x, cmd->ClipRect.y,
                           cmd->ClipRect.z, cmd->ClipRect.w);
    }, milton->renderer);
    draw->PopClipRect();
    const Rect bounds = picker_get_bounds(picker);
    ImGui::SetCursorScreenPos(ImVec2((f32)picker->panel_left + ImGui::GetStyle().WindowPadding.x,
                                    (f32)bounds.bottom + ImGui::GetStyle().WindowPadding.y));
    v3f hsv = picker->data.hsv;
    const auto& style = ImGui::GetStyle();
    const char* labels[] = {"H", "S", "V"};
    const char* units[] = {"\xC2\xB0", "%", "%"};
    const float row_x = ImGui::GetCursorPosX();
    const float label_width = max(ImGui::CalcTextSize("H").x,
                                  max(ImGui::CalcTextSize("S").x, ImGui::CalcTextSize("V").x));
    const float field_width = ImGui::CalcTextSize("000").x + 2.0f * style.FramePadding.x + 2.0f;
    const float track_width = max(1.0f, ImGui::GetContentRegionAvail().x - label_width - field_width
        - max(ImGui::CalcTextSize(units[0]).x, ImGui::CalcTextSize("%").x)
        - 2.0f * style.ItemSpacing.x - style.ItemInnerSpacing.x);
    bool changed = false;
    for ( int i = 0; i < 3; ++i ) {
        ImGui::SetCursorPosX(row_x + label_width - ImGui::CalcTextSize(labels[i]).x);
        changed |= gui_picker_slider_row(labels[i], units[i], &hsv, i, track_width, field_width);
    }
    if ( changed ) {
        picker_update_points(picker, hsv.h * kPi / 180.0f);
        picker->data.hsv = hsv;
        milton_update_brushes(milton);
        gpu_update_picker(milton->renderer, picker);
        input->flags |= MiltonInputFlags_FULL_REFRESH;
    }
    {
        MiltonGui* gui = milton->gui;
        if ( gui->background_picker_requested ) {
            gui->background_picker_requested = false;
            if ( !ImGui::IsPopupOpen("bg_picker") ) {
                ImGui::OpenPopup("bg_picker");
                gui->background_picker_popup_id = ImGui::GetID("bg_picker");
            }
        }
        gui_background_picker_popup(milton);
    }
}

// Begins a docked panel whose title bar toggles `collapsed` with a single click. A collapsed panel
// shows only its title bar. Returns true when the contents should be drawn; always call ImGui::End().
static bool
gui_begin_docked_panel(const char* title, ImVec2 pos, ImVec2 size, b32* collapsed,
                       bool auto_size = false, MiltonGui* gui = NULL, GuiPane pane = GuiPane_COLOR,
                       PlatformState* platform = NULL)
{
    const f32 title_h = ImGui::GetFrameHeight();
    if ( *collapsed ) { size.y = title_h; }
    ImGui::SetNextWindowPos(pos);
    if ( auto_size && !*collapsed ) {
        const ImVec2 max_size(size.x, max(
            title_h, ImGui::GetIO().DisplaySize.y - pos.y));
        ImGui::SetNextWindowSize(ImVec2(size.x, 0));
        ImGui::SetNextWindowSizeConstraints(ImVec2(size.x, title_h), max_size);
    } else {
        ImGui::SetNextWindowSize(size);
    }
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse;
    if ( auto_size && !*collapsed ) { flags |= ImGuiWindowFlags_AlwaysAutoResize; }
    if ( size.y <= title_h || (gui && pane == GuiPane_COLOR) ) {
        flags |= ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    }
    // Docked panels sit flush against each other. ImGui pads rounded windows below their title bar,
    // which would make a title-only panel overlap the next one.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    const bool open = ImGui::Begin(title, NULL, flags);
    ImGui::PopStyleVar(2);

    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const ImRect bar = window->TitleBarRect();
    if ( !gui || gui->panes[pane].side != GuiDock_FLOATING ) {
        ImGui::BringWindowToDisplayBack(window);
    }
    if ( gui ) {
        GuiPanePlacement& placement = gui->panes[pane];
        bool hovered = false;
        bool held = false;
        // Begin clips widgets to the content area. The drag target is in the title bar.
        ImGui::PushClipRect(bar.Min, bar.Max, false);
        const bool clicked = ImGui::ButtonBehavior(bar, window->GetID("##move_pane"), &hovered, &held);
        ImGui::PopClipRect();
        const ImVec2 mouse = ImGui::GetMousePos();
        if ( held && ImGui::IsMouseClicked(0) ) {
            placement.grab_offset = {mouse.x - pos.x, mouse.y - pos.y};
            placement.dragging = false;
        }
        if ( held && ImGui::IsMouseDragging(0) ) {
            placement.dragging = true;
            placement.side = GuiDock_FLOATING;
        }

        if ( placement.dragging ) {
            if ( ImGui::IsMousePosValid(&mouse) ) {
                placement.position = {mouse.x - placement.grab_offset.x, mouse.y - placement.grab_offset.y};
            }
            const GuiDockSide target = gui_pane_dock_target(gui, placement.position.x,
                                                               ImGui::GetIO().DisplaySize.x, size.x);

            if ( !ImGui::IsMouseDown(0) ) {
                placement.side = target;
                placement.dragging = false;
            } else if ( target != GuiDock_FLOATING ) {
                const f32 stroke = max(gui->scale*2, 1.0f);
                const ImVec2 inset(stroke*0.5f, stroke*0.5f);
                ImGui::GetOverlayDrawList()->AddRect(pos + inset, pos + size - inset,
                                                     ImGui::GetColorU32(ImGuiCol_NavHighlight), 0.0f, 0, stroke);
            }
            if ( platform ) { platform->force_next_frame = true; }
        } else if ( clicked ) {
            *collapsed = !*collapsed;
            if ( platform ) { platform->force_next_frame = true; }
        }
        if ( hovered || held ) { ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll); }
    } else if ( ImGui::IsMouseClicked(0) && ImGui::IsWindowHovered()
                && ImGui::IsMouseHoveringRect(bar.Min, bar.Max, false) ) {
        *collapsed = !*collapsed;
    }
    // Expanded/collapsed arrow at the right end of the title bar.
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(bar.Min, bar.Max, false);
    const f32 s = ImGui::GetFontSize() * 0.25f;
    const ImVec2 c = ImVec2(bar.Max.x - ImGui::GetStyle().FramePadding.x - s, (bar.Min.y + bar.Max.y) * 0.5f);
    const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
    if ( *collapsed ) {
        draw->AddTriangleFilled(ImVec2(c.x - s*0.6f, c.y - s), ImVec2(c.x + s*0.6f, c.y), ImVec2(c.x - s*0.6f, c.y + s), color);
    }
    else {
        draw->AddTriangleFilled(ImVec2(c.x - s, c.y - s*0.6f), ImVec2(c.x + s, c.y - s*0.6f), ImVec2(c.x, c.y + s*0.6f), color);
    }
    draw->PopClipRect();
    return open && !*collapsed;
}

// Saved views, listed under the layers panel.
static void
gui_bookmark_window(MiltonInput* input, Milton* milton, ImVec2 pos, ImVec2 size, PlatformState* platform)
{
    static i64 renaming_idx = -1;
    static b32 focus_rename_field = false;
    static char rename_buffer[VIEW_BOOKMARK_NAME_LEN] = {};

    DArray<ViewBookmark>* bookmarks = &milton->canvas->bookmarks;
    if ( renaming_idx >= bookmarks->count ) { renaming_idx = -1; }

    if ( gui_begin_docked_panel("Bookmarks", pos, size, &milton->gui->bookmarks_collapsed,
                                false, milton->gui, GuiPane_BOOKMARKS, platform) ) {
        const ImGuiStyle& st = ImGui::GetStyle();
        const f32 ui_scale = milton->gui->scale;

        ImGui::BeginChild("bookmark_list", ImVec2(0, -(ImGui::GetFrameHeightWithSpacing() + ui_scale*4)), true);
        const f32 small_w = ImGui::GetFrameHeight();
        i64 delete_idx = -1;
        for ( i64 i = 0; i < bookmarks->count; ++i ) {
            ViewBookmark* bookmark = &(*bookmarks)[i];
            ImGui::PushID((int)i);
            const f32 title_w = max(ImGui::GetContentRegionAvail().x - 3 * (small_w + st.ItemSpacing.x), small_w);
            if ( renaming_idx == i ) {
                if ( focus_rename_field ) {
                    ImGui::SetKeyboardFocusHere();
                    focus_rename_field = false;
                }
                ImGui::PushItemWidth(title_w);
                const bool entered = ImGui::InputText("##rename", rename_buffer, VIEW_BOOKMARK_NAME_LEN,
                                                      ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                ImGui::PopItemWidth();
                if ( entered || ImGui::IsItemDeactivated() ) {
                    if ( rename_buffer[0] && strcmp(rename_buffer, bookmark->name) != 0 ) {
                        strncpy(bookmark->name, rename_buffer, VIEW_BOOKMARK_NAME_LEN - 1);
                        bookmark->name[VIEW_BOOKMARK_NAME_LEN - 1] = 0;
                        input->flags |= (i32)MiltonInputFlags_BOOKMARKS_CHANGED;
                    }
                    renaming_idx = -1;
                }
            }
            else {
                char label[VIEW_BOOKMARK_NAME_LEN + 8];
                snprintf(label, sizeof(label), "%s###go", bookmark->name);
                ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
                if ( ImGui::Button(label, ImVec2(title_w, 0)) ) {
                    milton_bookmark_go(milton, i);
                }
                ImGui::PopStyleVar();
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Go to %s", bookmark->name); }
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("rename", GuiIcon_RENAME, "r") ) {
                renaming_idx = i;
                focus_rename_field = true;
                strncpy(rename_buffer, bookmark->name, VIEW_BOOKMARK_NAME_LEN - 1);
                rename_buffer[VIEW_BOOKMARK_NAME_LEN - 1] = 0;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Rename"); }
            ImGui::SameLine();
            if ( gui_small_icon_button("save", GuiIcon_SAVE, "s") ) {
                if ( milton_bookmark_overwrite(milton, i) ) { input->flags |= (i32)MiltonInputFlags_BOOKMARKS_CHANGED; }
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Save the current view to this bookmark"); }
            ImGui::SameLine();
            if ( gui_small_icon_button("delete", GuiIcon_TRASH, "-") ) { delete_idx = i; }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Delete"); }
            ImGui::PopID();
        }
        ImGui::EndChild();

        // Bottom bar, with the add button at the right edge.
        const f32 bw = ImGui::GetFrameHeight() * 1.5f;
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - bw - st.WindowPadding.x);
        if ( gui_icon_button("add_bookmark", GuiIcon_ADD, "+", ImVec2(bw, 0), floorf(ImGui::GetFrameHeight()*0.8f)) ) {
            if ( milton_bookmark_add(milton) ) { input->flags |= (i32)MiltonInputFlags_BOOKMARKS_CHANGED; }
        }
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Bookmark the current view"); }

        if ( delete_idx >= 0 ) {
            milton_bookmark_delete(milton, delete_idx);
            if ( renaming_idx == delete_idx ) { renaming_idx = -1; }
            else if ( renaming_idx > delete_idx ) { --renaming_idx; }
            input->flags |= (i32)MiltonInputFlags_BOOKMARKS_CHANGED;
        }
    }
    ImGui::End();
}

static void
