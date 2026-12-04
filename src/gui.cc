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
    // Pinned to the left of the docked colour picker, at the top of the window.
    const f32 right = (f32)milton->gui->picker.panel_left - s*6;
    ImGui::SetNextWindowPos(ImVec2(right, top + s*6), ImGuiCond_Always, ImVec2(1, 0));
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
        // Stay above the docked panels, which come to the front when clicked.
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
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
gui_picker_sliders(MiltonInput* input, Milton* milton)
{
    ColorPicker* picker = &milton->gui->picker;
    Rect bounds = picker_get_bounds(picker);
    Rect panel = get_bounds_for_picker_and_colors(picker);
    ImGui::SetNextWindowPos(ImVec2((f32)panel.left, (f32)bounds.bottom));
    ImGui::SetNextWindowSize(ImVec2((f32)(panel.right - panel.left), (f32)picker->controls_height));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                                   | ImGuiWindowFlags_NoSavedSettings;
    if ( ImGui::Begin("##picker_hsv", NULL, flags) ) {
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
    ImGui::End();
}

// Begins a docked panel whose title bar toggles `collapsed` with a single click. A collapsed panel
// shows only its title bar. Returns true when the contents should be drawn; always call ImGui::End().
static bool
gui_begin_docked_panel(const char* title, ImVec2 pos, ImVec2 size, b32* collapsed)
{
    const f32 title_h = ImGui::GetFrameHeight();
    if ( *collapsed ) { size.y = title_h; }
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse;
    if ( size.y <= title_h ) { flags |= ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse; }
    // Docked panels sit flush against each other. ImGui pads rounded windows below their title bar,
    // which would make a title-only panel overlap the next one.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    const bool open = ImGui::Begin(title, NULL, flags);
    ImGui::PopStyleVar(2);

    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const ImRect bar = window->TitleBarRect();
    if ( ImGui::IsMouseClicked(0) && ImGui::IsWindowHovered()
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
gui_bookmark_window(MiltonInput* input, Milton* milton, ImVec2 pos, ImVec2 size, b32* collapsed)
{
    static i64 renaming_idx = -1;
    static b32 focus_rename_field = false;
    static char rename_buffer[VIEW_BOOKMARK_NAME_LEN] = {};

    DArray<ViewBookmark>* bookmarks = &milton->canvas->bookmarks;
    if ( renaming_idx >= bookmarks->count ) { renaming_idx = -1; }

    if ( gui_begin_docked_panel("Bookmarks", pos, size, collapsed) ) {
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
gui_flight_video_dialog(Milton* milton)
{
    FlightVideoExport* export_ = milton->flight_video;
    const f32 ui_scale = milton->gui->scale;
    bool open = export_->dialog_open != 0;
    const bool shows_command = export_->format >= FlightVideoFormat_MP4;
    static bool previously_showed_command = false;
    ImGui::SetNextWindowSize(ImVec2(ui_scale * 560, ui_scale * 420),
                             shows_command && !previously_showed_command
                             ? ImGuiSetCond_Always : ImGuiSetCond_FirstUseEver);
    if ( shows_command ) {
        ImGui::SetNextWindowSizeConstraints(
            ImVec2(ui_scale * 480, ui_scale * 360), ImGui::GetIO().DisplaySize);
    }
    previously_showed_command = shows_command;
    const ImGuiWindowFlags window_flags = shows_command
        ? ImGuiWindowFlags_None : ImGuiWindowFlags_AlwaysAutoResize;
    if ( !ImGui::Begin("Render Flight Path to Video", &open, window_flags) ) {
        if ( !open && export_->active ) { milton_flight_video_cancel(milton); }
        export_->dialog_open = open;
        ImGui::End();
        return;
    }

    if ( export_->active ) {
        if ( export_->ffmpeg_running ) {
            ImGui::Text("Encoding with FFmpeg...");
            ImGui::ProgressBar(1.0f, ImVec2(-1, 0));
        } else {
            const float progress = export_->total_frames > 0
                                 ? (float)export_->frame / (float)export_->total_frames : 0.0f;
            ImGui::Text("Rendering frame %d of %d", export_->frame, export_->total_frames);
            ImGui::ProgressBar(progress, ImVec2(-1, 0));
        }
        if ( ImGui::Button("Cancel") ) { milton_flight_video_cancel(milton); }
        ImGui::TextDisabled("Frames are rendered incrementally; FFmpeg runs after rendering completes.");
    } else {
        static const char* resolution_items[] = {
            "360p (640x360)", "480p (854x480)", "720p (1280x720)",
            "1080p (1920x1080)", "1440p (2560x1440)", "4K (3840x2160)"
        };
        static const char* fps_items[] = {"24 fps", "30 fps", "60 fps"};
        static const char* format_items[] = {
            "PNG sequence", "JPEG sequence", "MJPEG AVI", "MP4 (FFmpeg)", "WebM (FFmpeg)"
        };
        static const char* quality_items[] = {"High quality", "Balanced", "Smaller file"};
        export_->resolution = clamp(export_->resolution, 0, FlightVideoResolution_COUNT - 1);
        export_->fps_index = clamp(export_->fps_index, 0, 2);
        const i32 format_count = export_->ffmpeg_verified
                               ? FlightVideoFormat_COUNT : FlightVideoFormat_MJPEG_AVI + 1;
        export_->format = clamp(export_->format, 0, format_count - 1);
        bool changed = ImGui::Combo("Resolution", &export_->resolution, resolution_items,
                                    array_count(resolution_items));
        changed |= ImGui::Combo("Framerate", &export_->fps_index, fps_items, array_count(fps_items));
        changed |= ImGui::Combo("Format", &export_->format, format_items, format_count);
        if ( changed ) {
            export_->output_selected = false;
            if ( !export_->custom_command ) { export_->command[0] = 0; }
        }

        const i64 keyframe_count = milton->canvas->flight_path.count;
        const double duration = keyframe_count > 0
                              ? milton->canvas->flight_path.data[keyframe_count - 1].time : 0.0;
        const i32 frame_rate = export_->fps_index == 0 ? 24
                             : export_->fps_index == 1 ? 30 : 60;
        ImGui::TextDisabled("%.2f seconds - %d frames", duration, (int)ceil(duration * frame_rate));
        if ( export_->format == FlightVideoFormat_MJPEG_AVI ) {
            ImGui::TextWrapped("MJPEG AVI creates one video file without an external encoder; files are larger than MP4.");
        } else if ( export_->format < FlightVideoFormat_MP4 ) {
            ImGui::TextWrapped("Numbered image files are written beside the selected output path.");
        } else {
            ImGui::Combo("Quality preset", &export_->quality_index, quality_items,
                         array_count(quality_items));
            export_->quality_index = clamp(export_->quality_index, 0, 2);
            bool custom = export_->custom_command != 0;
            if ( ImGui::Checkbox("Custom FFmpeg command", &custom) ) {
                export_->custom_command = custom;
                if ( !custom ) { export_->command[0] = 0; }
            }
            if ( export_->output_selected && !export_->custom_command ) {
                milton_flight_video_build_ffmpeg_command(milton, export_->output_path);
            }
        }

        if ( !export_->ffmpeg_verified ) {
            ImGui::TextWrapped("MP4/WebM become available after FFmpeg is verified in Settings.");
        }
        if ( ImGui::Button("Output Path") ) {
            FileKind file_kind = export_->format == FlightVideoFormat_MJPEG_AVI ? FileKind_VIDEO_AVI
                               : export_->format == FlightVideoFormat_MP4 ? FileKind_VIDEO_MP4
                               : export_->format == FlightVideoFormat_WEBM ? FileKind_VIDEO_WEBM
                               : FileKind_IMAGE;
            PATH_CHAR* output = platform_save_dialog(file_kind);
            if ( output ) {
                PATH_STRNCPY(export_->output_path, output, MAX_PATH);
                export_->output_selected = true;
                if ( export_->format >= FlightVideoFormat_MP4 ) {
                    milton_flight_video_build_ffmpeg_command(milton, output);
                }
                mlt_free(output, "Strings");
            }
        }
        ImGui::SameLine();
        char output_path[1024] = {};
#if defined(_WIN32)
        WideCharToMultiByte(CP_UTF8, 0, export_->output_path, -1,
                            output_path, sizeof(output_path), NULL, NULL);
#else
        strncpy(output_path, export_->output_path, sizeof(output_path) - 1);
#endif
        ImGui::PushItemWidth(ImGui::GetContentRegionAvailWidth());
        ImGui::InputText("##flight_output_path", output_path, sizeof(output_path),
                         ImGuiInputTextFlags_ReadOnly);
        ImGui::PopItemWidth();
        if ( keyframe_count < 2 ) {
            ImGui::TextDisabled("Add at least two keyframes.");
        }
        if ( export_->format >= FlightVideoFormat_MP4 ) {
            const float action_height = ImGui::GetFrameHeightWithSpacing()
                                      + ImGui::GetStyle().WindowPadding.y;
            const float command_height = max(ui_scale * 60,
                                             ImGui::GetContentRegionAvail().y - action_height);
            const ImGuiInputTextFlags flags = export_->custom_command
                                            ? ImGuiInputTextFlags_None
                                            : ImGuiInputTextFlags_ReadOnly;
            ImGui::InputTextMultiline("FFmpeg command", export_->command, sizeof(export_->command),
                                      ImVec2(-1, command_height), flags);
        }
        if ( ImGui::Button("Render") && keyframe_count >= 2 && export_->output_selected ) {
            milton_flight_video_start(milton, export_->output_path);
        }
        const float cancel_width = ImGui::CalcTextSize("Cancel").x
                                 + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - cancel_width
                            - ImGui::GetStyle().WindowPadding.x);
        if ( ImGui::Button("Cancel") ) { open = false; }
    }
    ImGui::End();
    if ( !open && export_->active ) { milton_flight_video_cancel(milton); }
    export_->dialog_open = open;
}

static void
gui_perspective_reset_to_view(Milton* milton)
{
    PerspectiveState* perspective = &milton->canvas->perspective;
    v2l points[3] = {};
    v2l screen_a = v2i_to_v2l(milton->view->screen_size / 2);
    v2l screen_b = screen_a;
    v2l screen_c = screen_a;
    if ( perspective->mode == PerspectiveMode_2_POINT
         || perspective->mode == PerspectiveMode_3_POINT ) {
        screen_a.x = milton->view->screen_size.w / 4;
        screen_b.x = (milton->view->screen_size.w * 3) / 4;
        screen_c.y = (milton->view->screen_size.h * 3) / 4;
    }
    i32 five_point_radius_px = 0;
    if ( perspective->mode == PerspectiveMode_5_POINT ) {
        i32 left = 0;
        i32 right = milton->view->screen_size.w;
        i32 top = milton->gui->menu_visible
                  ? gui_menu_bar_height(milton->gui->scale) : 0;
        if ( milton->gui->visible ) {
            left = (i32)ceilf(milton->gui->scale
                              * (kToolsPanelWidth + 6 + GUI_TOOL_OPTIONS_WIDTH));
            const Rect panel = get_bounds_for_picker_and_colors(&milton->gui->picker);
            right = min(right, panel.left);
        }
        const i32 width = max(0, right - left);
        const i32 height = max(0, milton->view->screen_size.h - top);
        screen_a = {(i64)left + width / 2, (i64)top + height / 2};
        screen_b = screen_a;
        screen_c = screen_a;
        const i32 padding = (i32)ceilf(max(20.0f, milton->gui->scale * 24.0f));
        five_point_radius_px = max(
            1, min(width / 2, height / 2) - padding);
    }
    const bool need_third = perspective->mode == PerspectiveMode_3_POINT;
    if ( try_raster_to_canvas_with_scale(milton->view, screen_a, milton->view->scale, &points[0])
         && try_raster_to_canvas_with_scale(milton->view, screen_b, milton->view->scale, &points[1])
         && (!need_third
             || try_raster_to_canvas_with_scale(milton->view, screen_c,
                                                milton->view->scale, &points[2])) ) {
        perspective->points[0] = points[0];
        perspective->points[1] = points[1];
        perspective->points[2] = points[2];
        perspective->initialized = true;
        perspective->initialized_mode = perspective->mode;
        if ( perspective->mode == PerspectiveMode_5_POINT ) {
            perspective->horizontal_scalar = 0.0f;
            perspective->vertical_scalar = 0.0f;
            perspective->axis_horizon_lock = true;
            perspective->snap = true;
            perspective->snap_all_tools = false;
            v2l radius_screen = v2l{screen_a.x + five_point_radius_px, screen_a.y};
            try_raster_to_canvas_with_scale(milton->view, radius_screen,
                                            milton->view->scale,
                                            &perspective->five_point_radius);
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT
             || perspective->mode == PerspectiveMode_5_POINT ) {
            perspective->axis_horizon_lock = true;
            perspective->snap = true;
            perspective->snap_all_tools = false;
            perspective->snap_vertical = true;
            perspective->snap_sample_index = 1;
            perspective->upward_bias = 0.5f;
        }
    }
}

static void
gui_perspective_ensure_initialized(Milton* milton)
{
    PerspectiveState* perspective = &milton->canvas->perspective;
    if ( !perspective->enabled
         || (perspective->initialized && perspective->initialized_mode == perspective->mode) ) {
        return;
    }
    gui_perspective_reset_to_view(milton);
}

static void
gui_perspective_remember_mode(Milton* milton, i32 mode)
{
    if ( mode < 0 || mode >= PerspectiveMode_COUNT ) { return; }
    milton->canvas->perspective_mode_states[mode] = milton->canvas->perspective;
}

static void
gui_perspective_select_mode(Milton* milton, i32 mode)
{
    PerspectiveState* current = &milton->canvas->perspective;
    const i32 previous = current->mode;
    if ( previous == mode ) { return; }
    gui_perspective_remember_mode(milton, previous);
    PerspectiveState* saved = &milton->canvas->perspective_mode_states[mode];
    const bool enabled = current->enabled != 0;
    if ( saved->initialized_mode == mode && saved->initialized ) {
        *current = *saved;
    } else {
        current->mode = mode;
        current->initialized = false;
        if ( enabled ) { current->enabled = true; }
        gui_perspective_reset_to_view(milton);
    }
    current->mode = mode;
    current->enabled = enabled;
}

static void
gui_perspective_window(Milton* milton, MiltonInput* input, f32 top, PlatformSettings* prefs)
{
    static i64 renaming_index = -1;
    static bool focus_rename = false;
    static char rename_buffer[PERSPECTIVE_GUIDE_NAME_LEN] = {};
    MiltonGui* gui = milton->gui;
    PerspectiveState* perspective = &milton->canvas->perspective;
    const f32 x = gui->scale * (kToolsPanelWidth + 6);
    const f32 height = gui->scale * 475;
    if ( gui_begin_docked_panel("Perspective", ImVec2(x, top),
                                ImVec2(gui->scale * GUI_TOOL_OPTIONS_WIDTH, height),
                                &gui->perspective_collapsed) ) {
        bool enabled = perspective->enabled != 0;
        if ( ImGui::Checkbox("Enabled", &enabled) ) {
            perspective->enabled = enabled;
            gui_perspective_ensure_initialized(milton);
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("Show and use the current perspective guides.");
        }

        const char* perspective_modes[] = { "1-Point", "2-Point", "3-Point", "5-Point" };
        ImGui::PushItemWidth(gui->scale * 180);
        perspective->mode = clamp(perspective->mode, 0, array_count(perspective_modes) - 1);
        i32 selected_mode = perspective->mode;
        if ( ImGui::Combo("Type", &selected_mode,
                          perspective_modes, array_count(perspective_modes)) ) {
            gui_perspective_select_mode(milton, selected_mode);
            gui_perspective_ensure_initialized(milton);
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("Choose the perspective construction.");
        }
        ImGui::PopItemWidth();

        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT
             || perspective->mode == PerspectiveMode_5_POINT ) {
            bool horizon_lock = perspective->axis_horizon_lock != 0;
            if ( ImGui::Checkbox("Axis Horizon Lock", &horizon_lock) ) {
                perspective->axis_horizon_lock = horizon_lock;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Make Shift lock horizontal and vertical relative to the horizon or 5-point radius axis.");
            }
        }

        bool snap = perspective->snap != 0;
        if ( ImGui::Checkbox("Snap", &snap) ) {
            perspective->snap = snap;
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("Constrain eligible strokes to a perspective guide. Hold Ctrl to bypass.");
        }
        bool snap_all_tools = perspective->snap_all_tools != 0;
        if ( ImGui::Checkbox("Snap All Tools", &snap_all_tools) ) {
            perspective->snap_all_tools = snap_all_tools;
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("Apply snapping to erasers, blur, fill, and shape tools as well as the brush.");
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT ) {
            bool snap_vertical = perspective->snap_vertical != 0;
            if ( ImGui::Checkbox("Snap Vertical", &snap_vertical) ) {
                perspective->snap_vertical = snap_vertical;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Allow snapping to the line perpendicular to the horizon through the stroke start.");
            }
        }
        if ( perspective->mode == PerspectiveMode_5_POINT ) {
            ImGui::Spacing();
            ImGui::Text("Horizontal Scalar");
            float horizontal = clamp(perspective->horizontal_scalar, -1.0f, 1.0f) * 100.0f;
            const f32 horizontal_width = max(
                1.0f, ImGui::GetContentRegionAvailWidth() - ImGui::GetFrameHeight()
                      - ImGui::GetStyle().ItemSpacing.x);
            ImGui::PushItemWidth(horizontal_width);
            if ( ImGui::SliderFloat("##five_point_horizontal", &horizontal, -100.0f, 100.0f, "%.0f%%") ) {
                perspective->horizontal_scalar = horizontal / 100.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            ImGui::PopItemWidth();
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("-100%% centers the horizontal scalar, 0%% places it on the radius, and 100%% places it one diameter beyond.");
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("reset_five_point_horizontal",
                                       GuiIcon_RESET_ROTATION, "0%") ) {
                perspective->horizontal_scalar = 0.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Reset horizontal scalar to 0%."); }
            ImGui::Text("Vertical Scalar");
            float vertical = clamp(perspective->vertical_scalar, -1.0f, 1.0f) * 100.0f;
            const f32 vertical_width = max(
                1.0f, ImGui::GetContentRegionAvailWidth() - ImGui::GetFrameHeight()
                      - ImGui::GetStyle().ItemSpacing.x);
            ImGui::PushItemWidth(vertical_width);
            if ( ImGui::SliderFloat("##five_point_vertical", &vertical, -100.0f, 100.0f, "%.0f%%") ) {
                perspective->vertical_scalar = vertical / 100.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            ImGui::PopItemWidth();
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("-100%% centers the vertical scalar, 0%% places it on the radius, and 100%% places it one diameter beyond.");
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("reset_five_point_vertical",
                                       GuiIcon_RESET_ROTATION, "0%") ) {
                perspective->vertical_scalar = 0.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Reset vertical scalar to 0%."); }
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT
             || perspective->mode == PerspectiveMode_5_POINT ) {
            ImGui::Spacing();
            ImGui::Text("Guide Sample");
            const i32 sample_distances[] = {32, 64, 128, 256};
            perspective->snap_sample_index = clamp(perspective->snap_sample_index, 0, 3);
            int sample_index = perspective->snap_sample_index;
            ImGui::PushItemWidth(-1);
            const char* sample_labels[] = {"32 px", "64 px", "128 px", "256 px"};
            if ( ImGui::SliderInt("##guide_sample", &sample_index, 0, 3,
                                  sample_labels[sample_index]) ) {
                perspective->snap_sample_index = sample_index;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            ImGui::PopItemWidth();
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Distance sampled before selecting a guide. Larger values ignore longer starting contact motion.");
            }
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT ) {
            ImGui::Spacing();
            ImGui::Text("Upward Bias");
            if ( perspective->upward_bias < 0.0f || perspective->upward_bias > 1.0f ) {
                perspective->upward_bias = 0.5f;
            }
            float upward_bias = perspective->upward_bias * 100.0f;
            const f32 upward_width = max(
                1.0f, ImGui::GetContentRegionAvailWidth() - ImGui::GetFrameHeight()
                      - ImGui::GetStyle().ItemSpacing.x);
            ImGui::PushItemWidth(upward_width);
            if ( ImGui::SliderFloat("##upward_bias", &upward_bias, 0.0f, 100.0f, "%.0f%%") ) {
                perspective->upward_bias = upward_bias / 100.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            ImGui::PopItemWidth();
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("50%% preserves the default tie-break. Higher values favor upward guide rays.");
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("reset_upward_bias",
                                       GuiIcon_RESET_ROTATION, "50%") ) {
                perspective->upward_bias = 0.5f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Reset upward bias to 50%."); }
        }

        ImGui::Spacing();
        if ( ImGui::Button("Reset to View") ) {
            gui_perspective_reset_to_view(milton);
            gui_perspective_remember_mode(milton, perspective->mode);
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("Align the horizon with the current view and restore default control positions.");
        }

        ImGui::Separator();
        ImGui::Text("Saved Guides");
        DArray<PerspectiveGuide>* guides = &milton->canvas->perspective_guides;
        const ImGuiStyle& style = ImGui::GetStyle();
        const f32 icon_w = ImGui::GetFrameHeight();
        i64 delete_index = -1;
        if ( renaming_index >= guides->count ) { renaming_index = -1; }
        ImGui::BeginChild("perspective_guides", ImVec2(0, gui->scale * 105), true);
        for ( i64 i = 0; i < guides->count; ++i ) {
            PerspectiveGuide* guide = &(*guides)[i];
            ImGui::PushID((int)i);
            const f32 title_w = max(ImGui::GetContentRegionAvail().x
                                      - 3 * (icon_w + style.ItemSpacing.x), icon_w);
            if ( renaming_index == i ) {
                if ( focus_rename ) {
                    ImGui::SetKeyboardFocusHere();
                    focus_rename = false;
                }
                ImGui::PushItemWidth(title_w);
                const bool entered = ImGui::InputText(
                    "##guide_rename", rename_buffer, PERSPECTIVE_GUIDE_NAME_LEN,
                    ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                ImGui::PopItemWidth();
                if ( entered || ImGui::IsItemDeactivated() ) {
                    if ( rename_buffer[0] ) {
                        strncpy(guide->name, rename_buffer, PERSPECTIVE_GUIDE_NAME_LEN - 1);
                        guide->name[PERSPECTIVE_GUIDE_NAME_LEN - 1] = 0;
                        input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
                    }
                    renaming_index = -1;
                }
            } else {
                char label[PERSPECTIVE_GUIDE_NAME_LEN + 8];
                snprintf(label, sizeof(label), "%s###load", guide->name);
                ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
                if ( ImGui::Button(label, ImVec2(title_w, 0)) ) {
                    gui_perspective_remember_mode(milton, perspective->mode);
                    *perspective = guide->state;
                    gui_perspective_remember_mode(milton, perspective->mode);
                    input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
                }
                ImGui::PopStyleVar();
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Activate %s", guide->name); }
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("rename", GuiIcon_RENAME, "r") ) {
                renaming_index = i;
                focus_rename = true;
                strncpy(rename_buffer, guide->name, PERSPECTIVE_GUIDE_NAME_LEN - 1);
                rename_buffer[PERSPECTIVE_GUIDE_NAME_LEN - 1] = 0;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Rename"); }
            ImGui::SameLine();
            if ( gui_small_icon_button("save", GuiIcon_SAVE, "s") ) {
                guide->state = *perspective;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Update with the current guide configuration"); }
            ImGui::SameLine();
            if ( gui_small_icon_button("delete", GuiIcon_TRASH, "-") ) { delete_index = i; }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Delete"); }
            ImGui::PopID();
        }
        ImGui::EndChild();

        const f32 add_w = ImGui::GetFrameHeight() * 1.5f;
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - add_w - style.WindowPadding.x);
        bool can_add = guides->count < MAX_PERSPECTIVE_GUIDES;
        if ( !can_add ) { ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f); }
        if ( gui_icon_button("add_guide", GuiIcon_ADD, "+", ImVec2(add_w, 0),
                             floorf(ImGui::GetFrameHeight()*0.8f)) && can_add ) {
            PerspectiveGuide guide = {};
            guide.state = *perspective;
            for ( i64 n = guides->count + 1; ; ++n ) {
                snprintf(guide.name, sizeof(guide.name), "Guide %lld", (long long)n);
                bool duplicate = false;
                for ( i64 i = 0; i < guides->count; ++i ) {
                    duplicate |= strcmp((*guides)[i].name, guide.name) == 0;
                }
                if ( !duplicate ) { break; }
            }
            push(guides, guide);
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( !can_add ) { ImGui::PopStyleVar(); }
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Save the current guide configuration"); }
        if ( delete_index >= 0 ) {
            for ( i64 i = delete_index; i + 1 < guides->count; ++i ) {
                (*guides)[i] = (*guides)[i + 1];
            }
            --guides->count;
            if ( renaming_index == delete_index ) { renaming_index = -1; }
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
    }
    ImGui::End();
    prefs->perspective_collapsed = gui->perspective_collapsed;
}

static void
gui_perspective_overlay(Milton* milton, PlatformState* platform)
{
    PerspectiveState* perspective = &milton->canvas->perspective;
    if ( !perspective->enabled
         || (perspective->mode != PerspectiveMode_1_POINT
             && perspective->mode != PerspectiveMode_2_POINT
             && perspective->mode != PerspectiveMode_3_POINT
             && perspective->mode != PerspectiveMode_5_POINT) ) {
        return;
    }
    gui_perspective_ensure_initialized(milton);
    if ( !perspective->initialized || !platform ) { return; }

    const i32 point_count = perspective->mode == PerspectiveMode_3_POINT ? 3
                            : perspective->mode == PerspectiveMode_2_POINT ? 2 : 1;
    v2l raster_points[3] = {};
    for ( i32 i = 0; i < point_count; ++i ) {
        if ( !try_canvas_to_raster_with_scale(milton->view, perspective->points[i],
                                             milton->view->scale, &raster_points[i]) ) {
            return;
        }
    }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(display);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
                                 | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
                                 | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBringToFrontOnFocus
                                 | ImGuiWindowFlags_NoBackground;
    if ( !ImGui::Begin("##perspective_canvas_overlay", NULL, flags) ) {
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        return;
    }
    ImDrawList* draw = ImGui::GetWindowDrawList();
    f32 clip_left = 0.0f;
    f32 clip_right = display.x;
    const f32 top = (f32)gui_menu_bar_height(milton->gui->scale);
    if ( milton->gui->visible ) {
        clip_left = milton->gui->scale
                    * (kToolsPanelWidth + 6 + GUI_TOOL_OPTIONS_WIDTH);
        const Rect panel = get_bounds_for_picker_and_colors(&milton->gui->picker);
        clip_right = min(clip_right, (f32)panel.left);
    }
    draw->PushClipRect(ImVec2(clip_left, top), ImVec2(clip_right, display.y), true);

    const bool drawing = milton->working_stroke.num_points > 0
                         && platform->is_pointer_down;
    ImVec2 pointer = ImVec2((f32)platform->pointer.x, (f32)platform->pointer.y);
    v2l guide_origin = {};
    if ( drawing
         && try_canvas_to_raster_with_scale(
                milton->view, milton->gui->perspective_snap_press_origin,
                milton->view->scale, &guide_origin) ) {
        pointer = ImVec2((f32)guide_origin.x, (f32)guide_origin.y);
    }
    const f32 ui = milton->gui->scale;
    const f32 ray_extension = max(ui * 160.0f,
                                   hypotf((f32)milton->view->screen_size.w,
                                          (f32)milton->view->screen_size.h) * 0.15f);
    for ( i32 i = 0; i < point_count; ++i ) {
        const ImVec2 control = ImVec2((f32)raster_points[i].x, (f32)raster_points[i].y);
        const ImVec2 direction = pointer - control;
        const f32 length = sqrtf(direction.x*direction.x + direction.y*direction.y);
        const ImVec2 endpoint = length > 0.0f
                                ? pointer + direction * (ray_extension / length)
                                : pointer;
        draw->AddLine(control, endpoint, IM_COL32(0, 0, 0, 90), ui * 2.0f);
        draw->AddLine(control, endpoint, IM_COL32(255, 255, 255, 95), ui);
    }
    if ( perspective->mode == PerspectiveMode_5_POINT ) {
        PerspectiveFisheyeCurve curves[2] = {};
        const v2l curve_origin = drawing
            ? milton->gui->perspective_snap_press_origin
            : raster_to_canvas(milton->view, VEC2L(platform->pointer));
        for ( i32 curve = 0; curve < 2; ++curve ) {
            if ( !perspective_fisheye_curve(milton->view, perspective->points[0],
                                            perspective->five_point_radius,
                                            curve_origin,
                                            curve, perspective->horizontal_scalar,
                                            perspective->vertical_scalar,
                                            &curves[curve]) ) {
                continue;
            }
            ImVector<ImVec2> samples;
            const i32 segment_count = 64;
            for ( i32 i = 0; i <= segment_count; ++i ) {
                const double parameter = (double)i / segment_count;
                const v2f p = perspective_fisheye_curve_point(curves[curve], parameter);
                samples.push_back(ImVec2(p.x, p.y));
            }
            draw->AddPolyline(samples.Data, samples.Size, IM_COL32(0, 0, 0, 75),
                              false, ui * 2.0f);
            draw->AddPolyline(samples.Data, samples.Size,
                              curve == 0 ? IM_COL32(120, 220, 255, 120)
                                         : IM_COL32(255, 155, 90, 120),
                              false, ui);
        }
    }
    if ( point_count >= 2 ) {
        const ImVec2 a = ImVec2((f32)raster_points[0].x, (f32)raster_points[0].y);
        const ImVec2 b = ImVec2((f32)raster_points[1].x, (f32)raster_points[1].y);
        const f32 dx = b.x - a.x;
        const f32 dy = b.y - a.y;
        const f32 length = sqrtf(dx*dx + dy*dy);
        if ( length > 0.0f ) {
            const f32 extension = hypotf((f32)milton->view->screen_size.w,
                                         (f32)milton->view->screen_size.h);
            const ImVec2 start = a - ImVec2(dx, dy) * (extension / length);
            const ImVec2 end = b + ImVec2(dx, dy) * (extension / length);
            draw->AddLine(start, end, IM_COL32(70, 180, 230, 105), ui);

            const f32 inv = 1.0f / length;
            const ImVec2 tangent = ImVec2(dx * inv, dy * inv);
            ImVec2 normal = ImVec2(-tangent.y, tangent.x);
            if ( normal.y > 0.0f ) { normal = normal * -1.0f; }

            const f32 cursor_reach = ui * 88.0f;
            const ImU32 cursor_color = perspective->axis_horizon_lock
                                       ? IM_COL32(225, 70, 70, 145)
                                       : IM_COL32(190, 210, 225, 100);
            draw->AddLine(pointer - normal * cursor_reach,
                          pointer + normal * cursor_reach,
                          IM_COL32(0, 0, 0, 70), ui * 2.0f);
            draw->AddLine(pointer - normal * cursor_reach,
                          pointer + normal * cursor_reach,
                          cursor_color, ui);

            const ImVec2 down = normal * (-ui * 48.0f);
            const i32 bands = 12;
            for ( i32 band = 0; band < bands; ++band ) {
                const f32 t0 = (f32)band / (f32)bands;
                const f32 t1 = (f32)(band + 1) / (f32)bands;
                const ImVec2 a0 = a + down * t0;
                const ImVec2 a1 = a + down * t1;
                const ImVec2 b0 = b + down * t0;
                const ImVec2 b1 = b + down * t1;
                const int alpha = (int)(128.0f
                    * (1.0f - clamp(milton->settings->perspective_gradient_transparency,
                                    0.0f, 1.0f))
                    * (1.0f - t0));
                draw->AddQuadFilled(a0, b0, b1, a1, IM_COL32(190, 210, 225, alpha));
            }
        }
    }
    const ImU32 colors[3] = {
        IM_COL32(120, 220, 255, 235),
        IM_COL32(255, 155, 90, 235),
        IM_COL32(140, 225, 120, 235),
    };
    for ( i32 i = 0; i < point_count; ++i ) {
        const v2l& raster = raster_points[i];
        if ( raster.x >= -64 && raster.x <= milton->view->screen_size.w + 64
             && raster.y >= -64 && raster.y <= milton->view->screen_size.h + 64 ) {
            const ImVec2 control = ImVec2((f32)raster.x, (f32)raster.y);
            draw->AddCircleFilled(control, ui * 7.0f, IM_COL32(0, 0, 0, 190), 24);
            draw->AddCircleFilled(control, ui * 4.5f, colors[i], 24);
        }
    }
    if ( perspective->mode == PerspectiveMode_2_POINT
         || perspective->mode == PerspectiveMode_3_POINT ) {
        v2l center = {}, center_raster = {};
        if ( perspective_fixture_center(perspective->points[0], perspective->points[1], &center)
             && try_canvas_to_raster_with_scale(milton->view, center, milton->view->scale,
                                                &center_raster)
             && center_raster.x >= -64
             && center_raster.x <= milton->view->screen_size.w + 64
             && center_raster.y >= -64
             && center_raster.y <= milton->view->screen_size.h + 64 ) {
            const ImVec2 point = ImVec2((f32)center_raster.x, (f32)center_raster.y);
            const f32 radius = ui * 6.0f;
            draw->AddRectFilled(point - ImVec2(radius, radius),
                                point + ImVec2(radius, radius),
                                IM_COL32(0, 0, 0, 190), ui * 2.0f);
            draw->AddRectFilled(point - ImVec2(ui * 3.5f, ui * 3.5f),
                                point + ImVec2(ui * 3.5f, ui * 3.5f),
                                IM_COL32(220, 210, 120, 235), ui);
        }
    }
    if ( perspective->mode == PerspectiveMode_5_POINT ) {
        v2l center = raster_points[0];
        v2l radius_point = {};
        if ( try_canvas_to_raster_with_scale(milton->view, perspective->five_point_radius,
                                             milton->view->scale, &radius_point) ) {
            const ImVec2 c = ImVec2((f32)center.x, (f32)center.y);
            const ImVec2 r = ImVec2((f32)radius_point.x, (f32)radius_point.y);
            draw->AddLine(c - (r - c) * 8.0f, r + (r - c) * 8.0f,
                          IM_COL32(70, 180, 230, 105), ui);
            const ImVec2 axis = r - c;
            const float axis_length = sqrtf(axis.x*axis.x + axis.y*axis.y);
            if ( axis_length > 0.0f ) {
                const ImVec2 normal = ImVec2(-axis.y / axis_length, axis.x / axis_length);
                const f32 marker_reach = ui * 88.0f;
                draw->AddLine(pointer - normal * marker_reach,
                              pointer + normal * marker_reach,
                              perspective->axis_horizon_lock
                              ? IM_COL32(225, 70, 70, 145)
                              : IM_COL32(190, 210, 225, 100), ui);
            }
            draw->AddCircleFilled(r, ui * 6.0f, IM_COL32(0, 0, 0, 175), 24);
            draw->AddCircleFilled(r, ui * 4.0f, IM_COL32(180, 240, 140, 230), 24);
            const ImVec2 opposite = c + (c - r);
            draw->AddCircleFilled(opposite, ui * 6.0f, IM_COL32(0, 0, 0, 175), 24);
            draw->AddCircleFilled(opposite, ui * 4.0f, IM_COL32(225, 190, 110, 230), 24);
            const ImVec2 horizontal = (r - c) * (1.0f + perspective->horizontal_scalar);
            const ImVec2 vertical_axis = ImVec2(-horizontal.y, horizontal.x);
            const f32 horizontal_length = sqrtf(horizontal.x*horizontal.x
                                                + horizontal.y*horizontal.y);
            const f32 base_radius = sqrtf((r.x - c.x)*(r.x - c.x)
                                          + (r.y - c.y)*(r.y - c.y));
            const ImVec2 vertical = vertical_axis / max(1.0f, horizontal_length)
                                    * base_radius * (1.0f + perspective->vertical_scalar);
            const ImVec2 horizontal_scalar = c + horizontal;
            const ImVec2 vertical_scalar = c + vertical;
            ImVector<ImVec2> boundary;
            const i32 segment_count = 96;
            boundary.resize(segment_count + 1);
            for ( i32 segment = 0; segment <= segment_count; ++segment ) {
                const f32 angle = 2.0f * kPi * (f32)segment / (f32)segment_count;
                boundary[segment] = c + horizontal * cosf(angle) + vertical * sinf(angle);
            }
            draw->AddPolyline(boundary.Data, boundary.Size, IM_COL32(255, 40, 180, 165),
                              false, ui);
            draw->AddCircle(horizontal_scalar, ui * 5.0f, IM_COL32(120, 220, 255, 190),
                            24, ui);
            draw->AddCircle(vertical_scalar, ui * 5.0f, IM_COL32(255, 155, 90, 190),
                            24, ui);
            draw->AddCircle(c - horizontal, ui * 5.0f,
                            IM_COL32(120, 220, 255, 190), 24, ui);
            draw->AddCircle(c - vertical, ui * 5.0f,
                            IM_COL32(255, 155, 90, 190), 24, ui);
            const ImVec2 diameter = r - opposite;
            const ImVec2 down_normal = ImVec2(-diameter.y, diameter.x);
            const f32 normal_length = sqrtf(down_normal.x*down_normal.x
                                            + down_normal.y*down_normal.y);
            if ( normal_length > 0.0f ) {
                ImVec2 normal = down_normal / normal_length;
                if ( normal.y > 0.0f ) { normal = normal * -1.0f; }
                const ImVec2 down = normal * (-ui * 48.0f);
                for ( i32 band = 0; band < 12; ++band ) {
                    const f32 t0 = (f32)band / 12.0f;
                    const f32 t1 = (f32)(band + 1) / 12.0f;
                    const int alpha = (int)(128.0f
                        * (1.0f - clamp(milton->settings->perspective_gradient_transparency,
                                        0.0f, 1.0f))
                        * (1.0f - t0));
                    draw->AddQuadFilled(opposite + down * t0, r + down * t0,
                                        r + down * t1, opposite + down * t1,
                                        IM_COL32(190, 210, 225, alpha));
                }
            }
        }
    }
    draw->PopClipRect();
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

static void
gui_flight_path_window(Milton* milton)
{
    FlightPath* path = milton->flight_path;
    const f32 ui_scale = milton->gui->scale;
    ImGui::SetNextWindowSize(ImVec2(ui_scale * 720, ui_scale * 300), ImGuiSetCond_FirstUseEver);
    bool open = milton->gui->show_flight_path != 0;
    if ( !ImGui::Begin("Flight Path", &open) ) {
        milton->gui->show_flight_path = open;
        ImGui::End();
        return;
    }
    milton->gui->show_flight_path = open;

    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    const bool had_keyframes = keyframes->count > 0;
    bool has_selected_keyframe = path->selected_count > 0;
    ImGui::TextDisabled("Keyframes");
    if ( ImGui::Button("Add") ) { milton_flight_path_add_keyframe(milton); }
    ImGui::SameLine();
    if ( ImGui::Button("Update") ) {
        if ( has_selected_keyframe ) {
            milton_flight_path_update_keyframe(milton, path->selected_keyframe);
        }
    }
    ImGui::SameLine();
    if ( ImGui::Button("Delete") && has_selected_keyframe ) {
        u8 selected[MAX_FLIGHT_PATH_KEYFRAMES] = {};
        memcpy(selected, path->selected_frames, (size_t)min(keyframes->count,
                                                            (i64)MAX_FLIGHT_PATH_KEYFRAMES));
        for ( i64 i = keyframes->count - 1; i >= 0; --i ) {
            if ( selected[i] ) {
                milton_flight_path_delete_keyframe(milton, i);
            }
        }
        has_selected_keyframe = false;
    }
    ImGui::SameLine();
    const char* frame_type_items[] = {"Ease", "Flythrough", "Scene"};
    int frame_type = has_selected_keyframe
                   ? ((*keyframes)[path->selected_keyframe].scene ? 2
                      : (*keyframes)[path->selected_keyframe].flythrough ? 1 : 0)
                   : 0;
    if ( !has_selected_keyframe ) {
        ImGui::PushItemFlag(ImGuiItemFlags_Disabled, true);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f);
    }
    ImGui::PushItemWidth(ui_scale * 95);
    const bool frame_type_changed = ImGui::Combo("Frame type", &frame_type,
                                                 frame_type_items, array_count(frame_type_items));
    ImGui::PopItemWidth();
    if ( frame_type_changed && has_selected_keyframe ) {
        FlightPathKeyframe& keyframe = (*keyframes)[path->selected_keyframe];
        keyframe.flythrough = frame_type == 1;
        keyframe.scene = frame_type == 2;
    }
    if ( !has_selected_keyframe ) {
        ImGui::PopStyleVar();
        ImGui::PopItemFlag();
    }
    if ( ImGui::IsItemHovered() ) {
        ImGui::SetTooltip("Ease stops at the keyframe. Flythrough carries through it. Scene snaps at its timestamp.");
    }
    ImGui::SameLine();
    bool snap_to_keyframes = path->snap_to_keyframes != 0;
    if ( ImGui::Checkbox("Snap to Selection", &snap_to_keyframes) ) {
        path->snap_to_keyframes = snap_to_keyframes;
        if ( snap_to_keyframes && has_selected_keyframe ) {
            milton_flight_path_seek(milton, (*keyframes)[path->selected_keyframe].time);
        }
    }
    ImGui::Separator();

    const f32 timeline_height = max(ui_scale * 100,
                                    ImGui::GetContentRegionAvail().y - ui_scale * 100);
    ImGui::BeginChild("flight_timeline", ImVec2(0, timeline_height), true,
                      ImGuiWindowFlags_HorizontalScrollbar);
    path->pixels_per_second = 40.0f;
    const double last_keyframe_time = keyframes->count > 0
                                    ? (*keyframes)[keyframes->count - 1].time : 0.0;
    const f32 visible_width = ImGui::GetContentRegionAvailWidth();
    path->duration = max(last_keyframe_time,
                         (double)visible_width / path->pixels_per_second);
    const f32 timeline_width = max(visible_width,
                                   (f32)path->duration * path->pixels_per_second);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const f32 ruler_h = ui_scale * 20;
    const f32 lane_h = timeline_height - ruler_h - ui_scale * 26;
    const f32 key_y = origin.y + ruler_h + lane_h * 0.5f;
    ImGui::InvisibleButton("##flight_ruler_scrub", ImVec2(timeline_width, ruler_h));
    if ( ImGui::IsItemActive() && ImGui::IsMouseDown(0) ) {
        milton_flight_path_stop(milton);
        milton_flight_path_clear_selection(milton);
        const double scrub_time = max(0.0, (ImGui::GetIO().MousePos.x - origin.x) / path->pixels_per_second);
        milton_flight_path_seek(milton, min(scrub_time, path->duration));
    }
    if ( ImGui::IsItemHovered() ) {
        ImGui::SetTooltip("Drag here to scrub the playhead");
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + ruler_h));
    ImGui::InvisibleButton("##flight_key_lane", ImVec2(timeline_width, lane_h));
    const bool lane_hovered = ImGui::IsItemHovered();
    static i64 dragging_keyframe = -1;
    static bool box_selecting = false;
    static ImVec2 box_start = {};
    i64 hovered_keyframe = -1;
    const f32 key_radius = ui_scale * 9;
    const f32 selection_radius = max(key_radius + ui_scale * 4, ui_scale * 14);
    for ( i64 i = 0; lane_hovered && i < keyframes->count; ++i ) {
        const f32 x = origin.x + (f32)(*keyframes)[i].time * path->pixels_per_second;
        if ( fabsf(ImGui::GetIO().MousePos.x - x) <= selection_radius
             && fabsf(ImGui::GetIO().MousePos.y - key_y) <= selection_radius ) {
            hovered_keyframe = i;
            break;
        }
    }
    if ( ImGui::IsItemClicked(0) ) {
        milton_flight_path_stop(milton);
        if ( hovered_keyframe >= 0 ) {
            dragging_keyframe = hovered_keyframe;
            box_selecting = false;
            const bool ctrl = ImGui::GetIO().KeyCtrl;
            if ( ctrl ) {
                milton_flight_path_select(milton, hovered_keyframe, true, true);
            } else if ( !milton_flight_path_is_selected(milton, hovered_keyframe) ) {
                milton_flight_path_select(milton, hovered_keyframe, false, false);
            }
            path->playhead = (*keyframes)[hovered_keyframe].time;
            if ( path->snap_to_keyframes ) { milton_flight_path_seek(milton, path->playhead); }
        } else {
            dragging_keyframe = -1;
            box_selecting = true;
            box_start = ImGui::GetIO().MousePos;
            milton_flight_path_clear_selection(milton);
        }
    }
    if ( ImGui::IsItemClicked(1) && hovered_keyframe >= 0 ) {
        milton_flight_path_stop(milton);
        milton_flight_path_select(milton, hovered_keyframe, false, false);
        path->playhead = (*keyframes)[hovered_keyframe].time;
        FlightPathKeyframe& keyframe = (*keyframes)[hovered_keyframe];
        const int frame_type = keyframe.scene ? 2 : keyframe.flythrough ? 1 : 0;
        const int next_type = (frame_type + 1) % 3;
        keyframe.flythrough = next_type == 1;
        keyframe.scene = next_type == 2;
        if ( path->snap_to_keyframes ) { milton_flight_path_seek(milton, path->playhead); }
    }
    if ( dragging_keyframe >= 0 && dragging_keyframe < keyframes->count
         && ImGui::IsItemActive() && ImGui::IsMouseDragging(0) ) {
        const double drag_delta = (double)ImGui::GetIO().MouseDelta.x / path->pixels_per_second;
        milton_flight_path_move_selection(milton, dragging_keyframe, drag_delta,
                                          ImGui::GetIO().KeyShift);
        if ( path->snap_to_keyframes ) { milton_flight_path_seek(milton, path->playhead); }
    }
    if ( box_selecting && ImGui::IsItemActive() && ImGui::IsMouseDown(0) ) {
        const ImVec2 box_end = ImGui::GetIO().MousePos;
        const f32 left = min(box_start.x, box_end.x);
        const f32 right = max(box_start.x, box_end.x);
        milton_flight_path_clear_selection(milton);
        for ( i64 i = 0; i < keyframes->count; ++i ) {
            const f32 x = origin.x + (f32)(*keyframes)[i].time * path->pixels_per_second;
            if ( x >= left && x <= right ) {
                milton_flight_path_select(milton, i, true, false);
            }
        }
    }
    if ( !ImGui::IsMouseDown(0) ) {
        dragging_keyframe = -1;
        box_selecting = false;
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const bool light = milton->settings->light_theme != 0;
    const ImU32 lane = light ? IM_COL32(220, 222, 226, 255) : IM_COL32(48, 49, 51, 255);
    const ImU32 line = light ? IM_COL32(100, 105, 112, 255) : IM_COL32(120, 123, 128, 255);
    const ImU32 accent = IM_COL32(82, 145, 235, 255);
    draw->AddRectFilled(origin, ImVec2(origin.x + timeline_width, origin.y + ruler_h + lane_h), lane);
    draw->AddLine(ImVec2(origin.x, key_y), ImVec2(origin.x + timeline_width, key_y), line);

    const double ruler_steps[] = {0.05, 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0,
                                  15.0, 30.0, 60.0, 120.0, 300.0, 600.0};
    double ruler_step = ruler_steps[array_count(ruler_steps) - 1];
    for ( i64 i = 0; i < array_count(ruler_steps); ++i ) {
        if ( ruler_steps[i] * path->pixels_per_second >= ui_scale * 36.0 ) {
            ruler_step = ruler_steps[i];
            break;
        }
    }
    for ( double second = 0.0; second <= path->duration; second += ruler_step ) {
        const f32 x = origin.x + (f32)(second * path->pixels_per_second);
        const ImU32 tick = second == 0.0 || fmod(second, 5.0) == 0.0 ? accent : line;
        draw->AddLine(ImVec2(x, origin.y + ui_scale * 7), ImVec2(x, origin.y + ruler_h + lane_h), tick);
        char label[32];
        snprintf(label, sizeof(label), ruler_step < 0.1 ? "%.2fs"
                                      : ruler_step < 1.0 ? "%.1fs" : "%.0fs", second);
        draw->AddText(ImVec2(x + ui_scale * 3, origin.y), line, label);
    }

    for ( i64 i = 0; i < keyframes->count; ++i ) {
        FlightPathKeyframe* keyframe = &(*keyframes)[i];
        const f32 x = origin.x + (f32)keyframe->time * path->pixels_per_second;
        const char* frame_type = keyframe->scene ? "Scene"
                               : keyframe->flythrough ? "Flythrough" : "Ease";
        if ( hovered_keyframe == i ) {
            ImGui::SetTooltip("Keyframe %lld - %s\n%.2f seconds",
                              (long long)(i + 1), frame_type, keyframe->time);
        }
        const ImU32 type_color = keyframe->scene ? IM_COL32(225, 75, 75, 255)
                               : keyframe->flythrough ? IM_COL32(75, 190, 100, 255)
                               : accent;
        if ( keyframe->scene ) {
            draw->AddRectFilled(ImVec2(x - key_radius, key_y - key_radius),
                                ImVec2(x + key_radius, key_y + key_radius), type_color);
            draw->AddRect(ImVec2(x - key_radius, key_y - key_radius),
                          ImVec2(x + key_radius, key_y + key_radius), line);
        } else if ( keyframe->flythrough ) {
            draw->AddQuadFilled(ImVec2(x, key_y - key_radius), ImVec2(x + key_radius, key_y),
                                ImVec2(x, key_y + key_radius), ImVec2(x - key_radius, key_y), type_color);
            draw->AddQuad(ImVec2(x, key_y - key_radius), ImVec2(x + key_radius, key_y),
                          ImVec2(x, key_y + key_radius), ImVec2(x - key_radius, key_y), line);
        } else {
            draw->AddCircleFilled(ImVec2(x, key_y), key_radius, type_color, 12);
            draw->AddCircle(ImVec2(x, key_y), key_radius, line, 12);
        }
        if ( milton_flight_path_is_selected(milton, i) ) {
            draw->AddCircle(ImVec2(x, key_y), key_radius + ui_scale * 3,
                            IM_COL32(255, 215, 80, 255), 16, ui_scale * 2);
        }
    }
    if ( box_selecting ) {
        const ImVec2 box_end = ImGui::GetIO().MousePos;
        const ImVec2 box_min = ImVec2(min(box_start.x, box_end.x), origin.y + ruler_h);
        const ImVec2 box_max = ImVec2(max(box_start.x, box_end.x), origin.y + ruler_h + lane_h);
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        draw_list->AddRectFilled(box_min, box_max, IM_COL32(80, 145, 235, 35));
        draw_list->AddRect(box_min, box_max, IM_COL32(100, 175, 255, 220));
    }

    const f32 play_x = origin.x + (f32)path->playhead * path->pixels_per_second;
    draw->AddLine(ImVec2(play_x, origin.y), ImVec2(play_x, origin.y + ruler_h + lane_h), IM_COL32(245, 90, 85, 255),
                  ui_scale * 2);
    draw->AddTriangleFilled(ImVec2(play_x - ui_scale*5, origin.y),
                            ImVec2(play_x + ui_scale*5, origin.y),
                            ImVec2(play_x, origin.y + ui_scale*7), IM_COL32(245, 90, 85, 255));
    ImGui::EndChild();

    ImGui::TextDisabled("Playback");
    if ( ImGui::Button(path->playing ? "Pause" : "Play") && had_keyframes ) {
        if ( path->playing ) { milton_flight_path_stop(milton); }
        else { milton_flight_path_play(milton, path->loop); }
    }
    ImGui::SameLine();
    if ( ImGui::Button("Rewind") ) {
        milton_flight_path_stop(milton);
        milton_flight_path_clear_selection(milton);
        milton_flight_path_seek(milton, 0.0);
    }
    ImGui::SameLine();
    bool loop = path->loop != 0;
    bool render_during_playback = path->render_during_playback != 0;
    if ( ImGui::Checkbox("Render Preview", &render_during_playback) ) {
        path->render_during_playback = render_during_playback;
        path->last_preview_ms = 0;
        path->preview_frame_pending = render_during_playback && path->playing;
    }
    if ( ImGui::IsItemHovered() ) {
        ImGui::SetTooltip("Requests a full canvas render about 12 times per second during playback.");
    }
    ImGui::SameLine();
    if ( ImGui::Checkbox("Loop", &loop) ) { path->loop = loop; }

    ImGui::Separator();
    ImGui::TextDisabled("Manage");
    if ( ImGui::Button("Delete All") && had_keyframes ) {
        milton_flight_path_delete_all(milton);
    }
    ImGui::SameLine();
    if ( ImGui::Button("Render to Video") ) {
        milton->flight_video->dialog_open = true;
    }
    ImGui::End();
    if ( milton->flight_video->dialog_open ) { gui_flight_video_dialog(milton); }
}

// The right panel: the color picker, then the layers and bookmarks panels, all the same width. The
// left edge resizes them horizontally, the edges between them split the height, and clicking a
// title collapses that panel.
void
gui_layer_window(MiltonInput* input, PlatformState* platform, Milton* milton, f32 brush_window_height, PlatformSettings* prefs, b32 reset_gui)
{
    float ui_scale = milton->gui->scale;
    MiltonGui* gui = milton->gui;
    CanvasState* canvas = milton->canvas;
    const ImVec2 display = ImGui::GetIO().DisplaySize;

    static b32 first_frame = true;
    if ( first_frame ) {
        first_frame = false;
        if ( prefs->layer_window_width > 0 ) { gui->panel_width = (f32)prefs->layer_window_width; }
        if ( prefs->picker_size > 0 ) { gui->picker_size = (f32)prefs->picker_size; }
        if ( prefs->bookmarks_height > 0 ) { gui->bookmarks_height = (f32)prefs->bookmarks_height; }
        gui->picker_collapsed = (prefs->panel_collapsed & 1) != 0;
        gui->layers_collapsed = (prefs->panel_collapsed & 2) != 0;
        gui->bookmarks_collapsed = (prefs->panel_collapsed & 4) != 0;
        gui_anchor_picker_top_right(gui, milton->view->screen_size.w);
        gpu_update_picker(milton->renderer, &gui->picker);
    }
    if ( reset_gui ) {
        gui->panel_width = ui_scale*240;
        gui->picker_size = 0;
        gui->bookmarks_height = 0;
        gui->picker_collapsed = gui->layers_collapsed = gui->bookmarks_collapsed = false;
        gui_anchor_picker_top_right(gui, milton->view->screen_size.w);
        gpu_update_picker(milton->renderer, &gui->picker);
    }

    i32 controls_height = (i32)ceilf(2 * ImGui::GetStyle().WindowPadding.y + ImGui::GetFrameHeight()
                                     + 2 * ImGui::GetFrameHeightWithSpacing());
    if ( gui->picker.controls_height != controls_height ) {
        gui->picker.controls_height = controls_height;
        update_button_bounds(&gui->picker, ui_scale);
        gpu_update_picker(milton->renderer, &gui->picker);
    }
    Rect pbounds = get_bounds_for_picker_and_colors(&gui->picker);
    const f32 title_h = (f32)gui_panel_title_height(ui_scale);
    const f32 panel_top = (f32)gui_menu_bar_height(ui_scale);
    const f32 layers_min = ui_scale*140;
    const f32 bookmarks_min = ui_scale*60;
    f32 width = (f32)(pbounds.right - pbounds.left);
    const f32 grip = ui_scale*6;

    // Shrink the wheel when needed so the panels below keep their minimum height.
    {
        const f32 below_min = (gui->layers_collapsed ? title_h : layers_min)
                              + (gui->bookmarks_collapsed ? title_h : bookmarks_min);
        const f32 extra = (f32)(pbounds.bottom - gui->picker.bounds.bottom);
        const f32 max_size = max(display.y - below_min - (f32)gui->picker.bounds.top - extra, 1.0f);
        if ( fabsf(max_size - gui->picker_max_size) >= 1.0f ) {
            gui->picker_max_size = max_size;
            gui_anchor_picker_top_right(gui, milton->view->screen_size.w);
            gpu_update_picker(milton->renderer, &gui->picker);
            pbounds = get_bounds_for_picker_and_colors(&gui->picker);
        }
    }

    // Vertical split. Collapsed panels shrink to their title bar and the others take the space;
    // the layers keep priority over the bookmarks when space runs out.
    const f32 picker_bottom = gui->picker_collapsed ? panel_top + title_h : (f32)pbounds.bottom;
    const f32 below = max(display.y - picker_bottom, 2*title_h);
    f32 layers_h = title_h;
    f32 bookmarks_h = title_h;
    if ( gui->layers_collapsed ) {
        if ( !gui->bookmarks_collapsed ) { bookmarks_h = max(below - title_h, title_h); }
    }
    else if ( gui->bookmarks_collapsed ) {
        layers_h = max(below - title_h, title_h);
    }
    else {
        // By default the bookmarks are half as tall as the full-size picker.
        const f32 wheel = (f32)(gui->picker.bounds.bottom - gui->picker.bounds.top);
        const f32 default_bookmarks = 0.5f * ((f32)(pbounds.bottom - pbounds.top) - wheel + width);
        const f32 want = gui->bookmarks_height > 0 ? gui->bookmarks_height : default_bookmarks;
        const f32 most = max(below - layers_min, title_h);
        bookmarks_h = clamp(want, min(bookmarks_min, most), most);
        layers_h = max(below - bookmarks_h, title_h);
    }

    // Resize handles. The panel is anchored on the right, so dragging left makes it wider.
    {
        static f32 start_width = 0;
        static f32 start_picker = 0;
        static f32 start_bookmarks = 0;
        ImVec2 delta = {};
        if ( ImGui::IsMouseClicked(0) ) {
            start_width = gui->panel_width;
            start_picker = (f32)(gui->picker.bounds.right - gui->picker.bounds.left);
            start_bookmarks = bookmarks_h;
        }
        ImVec2 hpos = ImVec2((f32)pbounds.left - grip*0.5f, panel_top);
        ImVec2 hsize = ImVec2(grip, picker_bottom + layers_h + bookmarks_h - panel_top);
        if ( panel_resize_handle("##panel_width_handle", hpos, hsize, &delta) ) {
            gui->panel_width = start_width - delta.x;
            gui_anchor_picker_top_right(gui, milton->view->screen_size.w);
            gpu_update_picker(milton->renderer, &gui->picker);
            pbounds = get_bounds_for_picker_and_colors(&gui->picker);
            width = (f32)(pbounds.right - pbounds.left);
        }
        // Between the picker and the layers: resizes the wheel.
        if ( !gui->picker_collapsed ) {
            ImVec2 vpos = ImVec2((f32)pbounds.left, picker_bottom - grip*0.5f);
            if ( panel_resize_handle("##picker_height_handle", vpos, ImVec2(width, grip), &delta) ) {
                const f32 size = start_picker + delta.y;
                // Dragging out to the full width goes back to following the panel width.
                gui->picker_size = (size >= width - 1) ? 0.0f : max(size, 1.0f);
                gui_anchor_picker_top_right(gui, milton->view->screen_size.w);
                gpu_update_picker(milton->renderer, &gui->picker);
            }
        }
        // Between the layers and the bookmarks.
        if ( !gui->layers_collapsed && !gui->bookmarks_collapsed ) {
            ImVec2 vpos = ImVec2((f32)pbounds.left, picker_bottom + layers_h - grip*0.5f);
            if ( panel_resize_handle("##bookmarks_height_handle", vpos, ImVec2(width, grip), &delta) ) {
                gui->bookmarks_height = clamp(start_bookmarks - delta.y, bookmarks_min,
                                              max(below - layers_min, bookmarks_min));
            }
        }
    }
    prefs->layer_window_width = (i32)gui->panel_width;
    prefs->picker_size = (i32)gui->picker_size;
    prefs->bookmarks_height = (i32)gui->bookmarks_height;
    prefs->panel_collapsed = (gui->picker_collapsed ? 1 : 0) | (gui->layers_collapsed ? 2 : 0)
                             | (gui->bookmarks_collapsed ? 4 : 0);

    gui_begin_docked_panel(loc(TXT_color), ImVec2((f32)pbounds.left, panel_top), ImVec2(width, title_h),
                           &gui->picker_collapsed);
    ImGui::End();
    if ( !gui->picker_collapsed ) { gui_picker_sliders(input, milton); }

    static b32 is_renaming = false;
    static i32 layer_renaming_idx = -1;
    static b32 focus_rename_field = false;
    static b32 deleting = false;
    static int merge_stage = 0;  // 1 below hidden (error), 2 selected hidden (unhide?), 3 confirm
    static b32 merge_open = false;

    if ( gui_begin_docked_panel(loc(TXT_layers), ImVec2((f32)pbounds.left, picker_bottom),
                                ImVec2(width, layers_h), &gui->layers_collapsed) ) {
        // Opacity of the current layer.
        {
            gui_icon_image(GuiIcon_EYE_OPEN, loc(TXT_opacity), ImGui::GetFrameHeight());
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_opacity)); }
            ImGui::SameLine();
            f32 percent = canvas->working_layer->alpha * 100.0f;
            ImGui::PushItemWidth(-1);
            if ( ImGui::SliderFloat("##opacity", &percent, 0.0f, 100.0f, "%.0f%%") ) {
                // Used the slider. Ask if it's OK to convert the binary format.
                if ( milton->persist->mlt_binary_version < 3 ) {
                    milton_log("Modified milton file from %d to 3\n", milton->persist->mlt_binary_version);
                    milton->persist->mlt_binary_version = 3;
                }
                input->flags |= (i32)MiltonInputFlags_FULL_REFRESH;
                canvas->working_layer->alpha = clamp(percent / 100.0f, 0.0f, 1.0f);
            }
            ImGui::PopItemWidth();
        }

        // Effects of the current layer.
        {
            // The blur button is hidden; effects from older files are still listed so they can be removed.
            if ( false && ImGui::SmallButton(loc(TXT_blur)) ) {
                LayerEffect* e = arena_alloc_elem(&milton->canvas_arena, LayerEffect);
                e->next = milton->canvas->working_layer->effects;
                milton->canvas->working_layer->effects = e;
                e->enabled = true;
                e->blur.original_scale = milton->view->scale;
                e->blur.kernel_size = 10;
                input->flags |= (i32)MiltonInputFlags_FULL_REFRESH;
            }

            LayerEffect* prev = NULL;
            int effect_id = 1;
            for ( LayerEffect* e = milton->canvas->working_layer->effects; e != NULL; e = e->next ) {
                ImGui::PushID(effect_id);
                if ( ImGui::Checkbox("##enabled", (bool*)&e->enabled) ) {
                    input->flags |= MiltonInputFlags_FULL_REFRESH;
                }
                ImGui::SameLine();
                ImGui::PushItemWidth(-ui_scale*34);
                if ( ImGui::SliderInt("##level", &e->blur.kernel_size, 2, 100, "Blur %.0f") ) {
                    if ( e->blur.kernel_size % 2 == 0 ) {
                        --e->blur.kernel_size;
                    }
                    input->flags |= MiltonInputFlags_FULL_REFRESH;
                }
                ImGui::PopItemWidth();
                ImGui::SameLine();
                bool removed = false;
                if ( gui_small_icon_button("remove_effect", GuiIcon_TRASH, "x") ) {
                    if ( prev ) {
                        prev->next = e->next;
                    } else {  // Was the first.
                        milton->canvas->working_layer->effects = e->next;
                    }
                    input->flags |= (i32)MiltonInputFlags_FULL_REFRESH;
                    removed = true;
                }
                ImGui::PopID();
                if ( removed ) { break; }
                prev = e;
                effect_id++;
            }
        }

        // Layer list, top layer first. Drag a row to reorder.
        Layer* drag_src = NULL;
        Layer* drag_dst = NULL;
        ImGui::BeginChild("layer_list", ImVec2(0, -(ImGui::GetFrameHeightWithSpacing() + ui_scale*4)), true);
        if ( !ImGui::IsWindowFocused() ) {
            is_renaming = false;
        }

        const f32 row_h = ui_scale*34;
        const f32 box = ImGui::GetFrameHeight();

        Layer* layer = milton->canvas->root_layer;
        while ( layer->next ) { layer = layer->next; }  // Move to the top layer.
        while ( layer ) {
            ImGui::PushID(layer->id);

            const ImVec2 p = ImGui::GetCursorScreenPos();
            const f32 row_w = ImGui::GetContentRegionAvailWidth();
            const bool visible = (layer->flags & LayerFlags_VISIBLE) != 0;

            // The eye sits over the left of the row; submit its hit area first so it wins the hover.
            const f32 eye = floorf(box*0.8f);
            const ImVec2 eye_pos(floorf(p.x + ui_scale*6), floorf(p.y + (row_h - eye)*0.5f));
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y));
            if ( ImGui::InvisibleButton("##visible", ImVec2(eye + ui_scale*12, row_h)) ) {
                layer::layer_toggle_visibility(layer);
                input->flags |= (i32)MiltonInputFlags_FULL_REFRESH;
            }
            const bool eye_hovered = ImGui::IsItemHovered();
            if ( eye_hovered ) { ImGui::SetTooltip(visible ? "Hide layer" : "Show layer"); }

            const f32 name_x = eye_pos.x + eye + ui_scale*6;
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y));
            const f32 name_w = p.x + row_w - name_x;

            if ( is_renaming && layer->id == layer_renaming_idx ) {
                ImGui::SetCursorScreenPos(ImVec2(name_x, p.y + (row_h - box)*0.5f));
                if ( focus_rename_field ) {
                    ImGui::SetKeyboardFocusHere(0);
                    focus_rename_field = false;
                }
                ImGui::PushItemWidth(name_w);
                if ( ImGui::InputText("##rename", layer->name, 13, ImGuiInputTextFlags_EnterReturnsTrue) ) {
                    is_renaming = false;
                }
                ImGui::PopItemWidth();
            }
            else {
                if ( ImGui::Selectable("##row",
                                       milton->canvas->working_layer == layer,
                                       ImGuiSelectableFlags_AllowDoubleClick,
                                       ImVec2(row_w, row_h)) ) {
                    if ( ImGui::IsMouseDoubleClicked(0) ) {
                        layer_renaming_idx = layer->id;
                        is_renaming = true;
                        focus_rename_field = true;
                    }
                    else {
                        is_renaming = false;
                    }
                    milton_set_working_layer(milton, layer);
                }
                if ( ImGui::BeginDragDropSource() ) {
                    ImGui::SetDragDropPayload("MILTON_LAYER", &layer, sizeof(Layer*));
                    ImGui::Text("%s", layer->name);
                    ImGui::EndDragDropSource();
                }
                if ( ImGui::BeginDragDropTarget() ) {
                    if ( const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MILTON_LAYER") ) {
                        drag_src = *(Layer**)payload->Data;
                        drag_dst = layer;
                    }
                    ImGui::EndDragDropTarget();
                }
                ImGui::GetWindowDrawList()->AddText(
                    ImVec2(name_x, p.y + (row_h - ImGui::GetFontSize())*0.5f),
                    ImGui::GetColorU32(ImGuiCol_Text), layer->name);
            }

            {
                ImU32 tint = ImGui::GetColorU32(eye_hovered ? ImGuiCol_Text
                                                : visible ? ImGuiCol_Text : ImGuiCol_TextDisabled);
                const GLuint tex = g_icon_textures[visible ? GuiIcon_EYE_OPEN : GuiIcon_EYE_CLOSED];
                if ( tex ) {
                    ImGui::GetWindowDrawList()->AddImage((ImTextureID)(intptr_t)tex, eye_pos,
                                                         ImVec2(eye_pos.x + eye, eye_pos.y + eye),
                                                         ImVec2(0, 0), ImVec2(1, 1), tint);
                }
                else {
                    ImGui::GetWindowDrawList()->AddText(
                        ImVec2(eye_pos.x, p.y + (row_h - ImGui::GetFontSize())*0.5f), tint, visible ? "o" : "-");
                }
            }

            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + row_h + ui_scale*2));
            ImGui::PopID();
            layer = layer->prev;
        }
        ImGui::EndChild();

        if ( drag_src && drag_dst && drag_src != drag_dst ) {
            layer_reorder(milton->canvas, drag_src, drag_dst);
            input->flags |= (i32)MiltonInputFlags_FULL_REFRESH;
        }

        // Bottom bar: new / delete.
        const bool can_delete = milton->canvas->working_layer->next || milton->canvas->working_layer->prev;
        if ( !can_delete ) { deleting = false; }
        if ( deleting ) {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", loc(TXT_are_you_sure));
            ImGui::SameLine();
            if ( ImGui::Button(loc(TXT_yes)) ) {
                milton_delete_working_layer(milton);
                input->flags |= MiltonInputFlags_FULL_REFRESH;
                deleting = false;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_cant_be_undone)); }
            ImGui::SameLine();
            if ( ImGui::Button(loc(TXT_no)) ) {
                deleting = false;
            }
        }
        else {
            const f32 bw = ImGui::GetFrameHeight() * 1.5f;
            const ImGuiStyle& st = ImGui::GetStyle();
            constexpr bool show_merge_down = true;
            if ( show_merge_down ) {
                const bool can_merge = milton->canvas->working_layer->prev != NULL;
                if ( !can_merge ) { ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f); }
                if ( gui_icon_button("merge_down", GuiIcon_MERGE_DOWN, "Merge Down", ImVec2(bw, 0),
                                     floorf(ImGui::GetFrameHeight()*0.8f)) && can_merge ) {
                    Layer* wl = milton->canvas->working_layer;
                    if ( !(wl->prev->flags & LayerFlags_VISIBLE) ) { merge_stage = 1; }
                    else if ( !(wl->flags & LayerFlags_VISIBLE) ) { merge_stage = 2; }
                    else { merge_stage = 3; }
                    merge_open = true;
                }
                if ( !can_merge ) { ImGui::PopStyleVar(); }
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Combine this layer's strokes into the layer below"); }
                ImGui::SameLine();
            }
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 2*bw - st.ItemSpacing.x - st.WindowPadding.x);
            const f32 icon_side = floorf(ImGui::GetFrameHeight()*0.8f);
            if ( gui_icon_button("new_layer", GuiIcon_ADD, "+", ImVec2(bw, 0), icon_side) ) {
                milton_new_layer(milton);
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_new_layer)); }
            ImGui::SameLine();
            if ( !can_delete ) { ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f); }
            if ( gui_icon_button("delete_layer", GuiIcon_TRASH, "-", ImVec2(bw, 0), icon_side) && can_delete ) {
                deleting = true;
            }
            if ( !can_delete ) { ImGui::PopStyleVar(); }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_delete)); }
        }

        // Merge down dialogs.
        if ( merge_stage != 0 ) {
            Layer* wl = milton->canvas->working_layer;
            if ( !wl->prev ) { merge_stage = 0; }
            const char* title = merge_stage == 1 ? "Cannot Merge" : (merge_stage == 2 ? "Layer Hidden" : "Merge Down");
            if ( merge_open ) { ImGui::OpenPopup(title); merge_open = false; }
            if ( merge_stage != 0 && ImGui::BeginPopupModal(title, NULL, ImGuiWindowFlags_AlwaysAutoResize) ) {
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ui_scale*360);
                if ( merge_stage == 1 ) {
                    ImGui::TextWrapped("Error: the layer below (\"%s\") is hidden. Show it before merging down.", wl->prev->name);
                    if ( ImGui::Button("OK") ) { ImGui::CloseCurrentPopup(); merge_stage = 0; }
                }
                else if ( merge_stage == 2 ) {
                    ImGui::TextWrapped("The selected layer (\"%s\") is hidden. Unhide it and continue merging?", wl->name);
                    if ( ImGui::Button("Yes") ) {
                        wl->flags |= LayerFlags_VISIBLE;
                        input->flags |= (i32)MiltonInputFlags_FULL_REFRESH;
                        ImGui::CloseCurrentPopup();
                        merge_stage = 3;
                        merge_open = true;
                    }
                    ImGui::SameLine();
                    if ( ImGui::Button("No") ) { ImGui::CloseCurrentPopup(); merge_stage = 0; }
                }
                else {
                    ImGui::TextWrapped("Merge \"%s\" down into \"%s\"?", wl->name, wl->prev->name);
                    ImGui::Spacing();
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.35f, 0.3f, 1.0f));
                    ImGui::TextWrapped("This CANNOT be undone, and all undo/redo history will be permanently erased. Autosave will also be PAUSED: nothing is written to disk until you save yourself (Ctrl+S), so closing without saving loses the merge but keeps the old file.");
                    ImGui::PopStyleColor();
                    ImGui::TextWrapped("The original strokes, eraser scope, opacity and effects are preserved in isolated vector groups. New strokes act on the combined layer. Saving requires this version of Milton or newer.");
                                            ImGui::Spacing();
                                            if ( ImGui::Button("Merge") ) {
                                                if ( layer_merge_down(milton) ) {
                                                    input->flags |= (i32)MiltonInputFlags_FULL_REFRESH;
                                                }
                                                ImGui::CloseCurrentPopup();
                                                merge_stage = 0;
                                            }
                                            ImGui::SameLine();
                                            if ( ImGui::Button("Cancel") ) { ImGui::CloseCurrentPopup(); merge_stage = 0; }
                                        }
                                        ImGui::PopTextWrapPos();
                                        ImGui::EndPopup();
                                    }
                                }
                            } ImGui::End();

    gui_bookmark_window(input, milton, ImVec2((f32)pbounds.left, picker_bottom + layers_h),
                        ImVec2(width, bookmarks_h), &gui->bookmarks_collapsed);
                        }

static char
hotkey_sanitize_char(char c)
{
    if ( c >= 'A' && c <= 'Z' ) { c = c - 'A' + 'a'; }
    return (c >= 33 && c <= 126) ? c : (char)0;
}

// Human readable binding, e.g. "Ctrl+Shift+Z". "Unb" when unbound.
static void
hotkey_label(const Binding* b, char* out, size_t size)
{
    out[0] = 0;
    if ( b->bound_key == Binding::UNBOUND ) {
        snprintf(out, size, "Unb");
        return;
    }
    char key[8] = {};
    if ( b->bound_key == Binding::TAB ) { snprintf(key, sizeof(key), "Tab"); }
    else if ( b->bound_key == Binding::ESC ) { snprintf(key, sizeof(key), "Esc"); }
    else if ( b->bound_key <= Binding::F1 && b->bound_key >= Binding::F12 ) { snprintf(key, sizeof(key), "F%d", -b->bound_key - 1); }
    else if ( b->bound_key > 32 ) {
        key[0] = (b->bound_key >= 'a' && b->bound_key <= 'z') ? (char)(b->bound_key - 'a' + 'A') : (char)b->bound_key;
    }
    else { snprintf(key, sizeof(key), "?"); }
    snprintf(out, size, "%s%s%s%s",
             (b->modifiers & Modifier_CTRL) ? "Ctrl+" : "",
             (b->modifiers & Modifier_ALT) ? "Alt+" : "",
             (b->modifiers & Modifier_SHIFT) ? "Shift+" : "",
             key);
}

// Copies a loc() string without its baked " - [key]" suffix.
static void
loc_base_name(Texts id, char* out, size_t size)
{
    snprintf(out, size, "%s", loc(id));
    char* cut = strstr(out, " - [");
    if ( cut ) { *cut = 0; }
}

// Button whose label shows the current binding of `action`.
static bool
binding_button(Milton* milton, Texts id, BindableAction action)
{
    char name[64];
    char key[64];
    char label[160];
    loc_base_name(id, name, sizeof(name));
    hotkey_label(&milton->settings->bindings.bindings[action], key, sizeof(key));
    snprintf(label, sizeof(label), "%s [%s]###binding_btn_%d", name, key, (int)action);
    return ImGui::Button(label);
}

// The newest assignment wins: any other action using the same key+modifiers gets unbound.
static bool
hotkey_actions_share_context(BindableAction a, BindableAction b)
{
    return (a == Action_TOGGLE_PRESERVE_OPACITY
            && b == Action_TOGGLE_BLUR_OPACITY_SMOOTHING)
        || (b == Action_TOGGLE_PRESERVE_OPACITY
            && a == Action_TOGGLE_BLUR_OPACITY_SMOOTHING);
}

static void
hotkey_resolve_conflicts(Milton* milton, BindableAction action)
{
    MiltonSettings* st = milton->settings;
    Binding* nb = &st->bindings.bindings[action];
    nb->action = action;

    if ( nb->bound_key != Binding::UNBOUND ) {
        for ( int i = Action_FIRST; i < Action_COUNT; ++i ) {
            Binding* o = &st->bindings.bindings[i];
            if ( i != action && o->bound_key == nb->bound_key && o->modifiers == nb->modifiers
                 && !hotkey_actions_share_context(action, (BindableAction)i) ) {
                o->bound_key = Binding::UNBOUND;
                o->modifiers = Modifier_NONE;
            }
        }
        if ( nb->modifiers == Modifier_NONE && st->rotate_key == nb->bound_key ) {
            st->rotate_key = 0;
        }
    }
    // Press/release pair shares one key.
    Binding* rel = &st->bindings.bindings[ActionRelease_PEEK_OUT];
    Binding* press = &st->bindings.bindings[Action_PEEK_OUT];
    rel->bound_key = press->bound_key;
    rel->modifiers = press->modifiers;
}

static void
hotkey_resolve_rotate_conflicts(Milton* milton)
{
    MiltonSettings* st = milton->settings;
    if ( st->rotate_key == 0 ) { return; }
    for ( int i = Action_FIRST; i < Action_COUNT; ++i ) {
        Binding* o = &st->bindings.bindings[i];
        if ( o->bound_key == st->rotate_key && o->modifiers == Modifier_NONE ) {
            o->bound_key = Binding::UNBOUND;
        }
    }
    Binding* rel = &st->bindings.bindings[ActionRelease_PEEK_OUT];
    rel->bound_key = st->bindings.bindings[Action_PEEK_OUT].bound_key;
}
// Thin tool selector fixed to the left edge, under the menu bar.
void picker_set_fixed_triangle(ColorPicker* picker, int fixed);

// Editable pressure response curve. Click empty space to add a point, drag to move, right-click a point to remove.
static void
gui_pressure_curve_editor(MiltonSettings* s, f32 ui_scale)
{
    if ( s->pressure_curve_count < 2 || s->pressure_curve_count > PRESSURE_CURVE_MAX ) {
        pressure_curve_reset(s);
    }
    const f32 size = ui_scale * 220.0f;
    const f32 pad = ui_scale * 6.0f;
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##pressure_curve", ImVec2(size + 2*pad, size + 2*pad));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p0 = ImVec2(origin.x + pad, origin.y + pad);
    auto to_screen = [&](float x, float y) { return ImVec2(p0.x + x*size, p0.y + (1.0f - y)*size); };

    dl->AddRectFilled(origin, ImVec2(origin.x + size + 2*pad, origin.y + size + 2*pad), IM_COL32(40, 40, 42, 255));
    for ( int i = 0; i <= 4; ++i ) {
        float g = i / 4.0f;
        ImU32 col = (i == 0 || i == 4) ? IM_COL32(150, 150, 150, 255) : IM_COL32(90, 90, 92, 255);
        dl->AddLine(to_screen(g, 0), to_screen(g, 1), col);
        dl->AddLine(to_screen(0, g), to_screen(1, g), col);
    }
    dl->AddLine(to_screen(0, 0), to_screen(1, 1), IM_COL32(80, 80, 90, 255));

    static int drag = -1;
    ImVec2 mouse = ImGui::GetMousePos();
    float mx = (mouse.x - p0.x) / size;
    float my = 1.0f - (mouse.y - p0.y) / size;
    int n = s->pressure_curve_count;
    const f32 hit = ui_scale * 9.0f;

    auto nearest = [&]() {
        int best = -1; float best_d = hit;
        for ( int i = 0; i < n; ++i ) {
            ImVec2 sp = to_screen(s->pressure_curve_x[i], s->pressure_curve_y[i]);
            float dx = sp.x - mouse.x, dy = sp.y - mouse.y;
            float dist = sqrtf(dx*dx + dy*dy);
            if ( dist < best_d ) { best_d = dist; best = i; }
        }
        return best;
    };

    if ( ImGui::IsItemHovered() ) {
        if ( ImGui::IsMouseClicked(0) ) {
            int hitp = nearest();
            if ( hitp < 0 && n < PRESSURE_CURVE_MAX && mx > 0.0f && mx < 1.0f ) {
                int at = 1;
                while ( at < n-1 && s->pressure_curve_x[at] < mx ) { ++at; }
                for ( int i = n; i > at; --i ) {
                    s->pressure_curve_x[i] = s->pressure_curve_x[i-1];
                    s->pressure_curve_y[i] = s->pressure_curve_y[i-1];
                }
                s->pressure_curve_x[at] = mx;
                s->pressure_curve_y[at] = clamp(pressure_curve_eval(s, mx), 0.0f, 1.0f);
                s->pressure_curve_count = (u8)(++n);
                hitp = at;
            }
            drag = hitp;
        }
        else if ( ImGui::IsMouseClicked(1) ) {
            int hitp = nearest();
            if ( hitp > 0 && hitp < n-1 ) {
                for ( int i = hitp; i < n-1; ++i ) {
                    s->pressure_curve_x[i] = s->pressure_curve_x[i+1];
                    s->pressure_curve_y[i] = s->pressure_curve_y[i+1];
                }
                s->pressure_curve_count = (u8)(--n);
                drag = -1;
            }
        }
    }
    if ( !ImGui::IsMouseDown(0) ) { drag = -1; }
    if ( drag >= 0 && drag < n ) {
        const float gap = 0.01f;
        if ( drag > 0 && drag < n-1 ) {
            s->pressure_curve_x[drag] = clamp(mx, s->pressure_curve_x[drag-1] + gap, s->pressure_curve_x[drag+1] - gap);
        }
        s->pressure_curve_y[drag] = clamp(my, 0.0f, 1.0f);
    }

    ImVec2 pts[65];
    for ( int i = 0; i <= 64; ++i ) {
        float x = i / 64.0f;
        pts[i] = to_screen(x, pressure_curve_eval(s, x));
    }
    dl->AddPolyline(pts, 65, IM_COL32(255, 255, 255, 255), false, 1.5f*ui_scale);
    for ( int i = 0; i < n; ++i ) {
        ImVec2 sp = to_screen(s->pressure_curve_x[i], s->pressure_curve_y[i]);
        float r = ui_scale * 4.0f;
        dl->AddRectFilled(ImVec2(sp.x - r, sp.y - r), ImVec2(sp.x + r, sp.y + r), IM_COL32(130, 130, 255, 255));
    }
    ImGui::TextWrapped("X: input pressure, Y: output pressure. Click to add a point, drag to move, right-click a point to remove.");
    if ( ImGui::Button("Reset curve") ) { pressure_curve_reset(s); }
}

static void
gui_tools_window(MiltonInput* input, Milton* milton)
{
    const f32 s = milton->gui->scale;
    const f32 top = milton->gui->menu_visible ? ImGui::GetFrameHeight() : 0.0f;
    const ImVec2 display = ImGui::GetIO().DisplaySize;

    ImGui::SetNextWindowPos(ImVec2(0, top));
    ImGui::SetNextWindowSize(ImVec2(s*kToolsPanelWidth, display.y - top));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(s*4, s*4));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    if ( ImGui::Begin("Tools", NULL, flags) ) {
        struct Tool { Texts text; BindableAction action; MiltonMode mode; const char* label; GuiIcon icon; };
        const Tool tools[] = {
            { TXT_switch_to_brush,               Action_MODE_PEN,                 MiltonMode::PEN,                 "Brush",  GuiIcon_BRUSH },
            { TXT_switch_to_eraser,              Action_MODE_ERASER,              MiltonMode::ERASER,              "Eraser", GuiIcon_ERASE },
            { TXT_Action_MODE_BLUR,              Action_MODE_BLUR,                MiltonMode::BLUR,                "Blur",   GuiIcon_BLUR  },
            { TXT_switch_to_primitive_line,      Action_MODE_PRIMITIVE_LINE,      MiltonMode::PRIMITIVE_LINE,      "Line",   GuiIcon_LINE  },
            { TXT_switch_to_primitive_rectangle, Action_MODE_PRIMITIVE_RECTANGLE, MiltonMode::PRIMITIVE_RECTANGLE, "Rect",   GuiIcon_RECT  },
            { TXT_switch_to_primitive_grid,      Action_MODE_PRIMITIVE_GRID,      MiltonMode::PRIMITIVE_GRID,      "Grid",   GuiIcon_GRID  },
            { TXT_Action_MODE_FILL,              Action_MODE_FILL,                MiltonMode::FILL,                "Fill",   GuiIcon_FILL  },
        };
        const ImVec2 button(s*kToolButtonSize, s*kToolButtonSize);
        const f32 tool_icon = s*24;
        for ( const Tool& t : tools ) {
            const bool active = milton->current_mode == t.mode;
            if ( active ) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
            }
            if ( gui_icon_button(t.label, t.icon, t.label, button, tool_icon) ) {
                input->mode_to_set = t.mode;
            }
            if ( active ) { ImGui::PopStyleColor(); }
            if ( ImGui::IsItemHovered() ) {
                char name[64];
                char key[64];
                loc_base_name(t.text, name, sizeof(name));
                hotkey_label(&milton->settings->bindings.bindings[t.action], key, sizeof(key));
                ImGui::SetTooltip("%s [%s]", name, key);
            }
        }
        {
            const bool armed = selection_lasso_armed(milton);
            if ( armed ) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
            }
            if ( gui_icon_button("Lasso", GuiIcon_LASSO, "Lasso", button, tool_icon) ) {
                selection_command(milton, SelCmd_ARM_LASSO);
            }
            if ( armed ) { ImGui::PopStyleColor(); }
            if ( ImGui::IsItemHovered() ) {
                char key[64];
                hotkey_label(&milton->settings->bindings.bindings[Action_SELECT_LASSO], key, sizeof(key));
                ImGui::SetTooltip("Select an area [%s]; Shift+drag adds to it, Alt+drag removes from it. "
                                  "Drawing is clipped to it, Ctrl+T or Ctrl+drag transforms its strokes", key);
            }
        }

        // Optimize pinned to the bottom of the panel.
        {
            ImGui::SetCursorPosY(ImGui::GetWindowHeight() - button.y - ImGui::GetStyle().WindowPadding.y);
            if ( gui_icon_button("Optimize", GuiIcon_WRENCH, "Optimize", button, tool_icon) ) {
                optimize_request(milton);
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Optimize the view, selected layer or canvas (clears undo history)");
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

// Compact options for the selected tool, floating at the top left next to the tool panel.
// ---- Brush presets (pen and eraser). Stored in presets.bin next to the settings.
struct BrushPreset
{
    char name[32];
    i32  kind;  // BrushEnum_PEN or BrushEnum_ERASER
    i32  size;
    f32  alpha;
    f32  hardness;
    f32  pressure_opacity_min;
    i32  shape;
    i32  pressure_size;
    f32  pressure_size_min;
    f32  shape_aspect;
    f32  shape_angle;
    i32  pressure_opacity;
    i32  relative_to_canvas;
    i32  tilt_angle;
};

#define MAX_BRUSH_PRESETS 64
static BrushPreset g_presets[MAX_BRUSH_PRESETS];
static i32  g_num_presets = 0;
static bool g_presets_loaded = false;

static void
presets_path(PATH_CHAR* fname)
{
    PATH_CHAR tmp[MAX_PATH] = TO_PATH_STR("presets.bin");
    platform_fname_at_config(tmp, MAX_PATH);
    memcpy(fname, tmp, sizeof(tmp));
}

static void
presets_save()
{
    PATH_CHAR fname[MAX_PATH];
    presets_path(fname);
    FILE* fd = platform_fopen(fname, TO_PATH_STR("wb"));
    if ( fd ) {
        u32 sz = sizeof(BrushPreset);
        fwrite(&sz, sizeof(sz), 1, fd);
        fwrite(&g_num_presets, sizeof(g_num_presets), 1, fd);
        fwrite(g_presets, sizeof(BrushPreset), g_num_presets, fd);
        fclose(fd);
    }
}

static void
presets_load()
{
    g_presets_loaded = true;
    PATH_CHAR fname[MAX_PATH];
    presets_path(fname);
    FILE* fd = platform_fopen(fname, TO_PATH_STR("rb"));
    if ( fd ) {
        u32 sz = 0;
        i32 n = 0;
        if ( fread(&sz, sizeof(sz), 1, fd) == 1 && sz == sizeof(BrushPreset)
             && fread(&n, sizeof(n), 1, fd) == 1 && n >= 0 && n <= MAX_BRUSH_PRESETS ) {
            g_num_presets = (i32)fread(g_presets, sizeof(BrushPreset), n, fd);
        }
        fclose(fd);
    }
}

static void
preset_capture(Milton* milton, BrushPreset* p, int kind)
{
    const Brush& b = milton->brushes[kind];
    p->kind = kind;
    p->size = milton->brush_sizes[kind];
    p->alpha = b.alpha;
    p->hardness = b.hardness;
    p->pressure_opacity_min = b.pressure_opacity_min;
    p->shape = b.shape;
    p->pressure_size = b.pressure_size;
    p->pressure_size_min = b.pressure_size_min;
    p->shape_aspect = b.shape_aspect;
    p->shape_angle = b.shape_angle;
    p->tilt_angle = b.tilt_angle;
    p->pressure_opacity = (kind == BrushEnum_ERASER) ? milton->eraser_pressure_opacity
        : (kind == BrushEnum_BLUR) ? milton->blur_pressure_opacity
        : ((milton->flags_in_eraser_mode || milton->flags_in_blur_mode) ? milton->pen_pressure_opacity_stash
           : (milton->working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY) != 0);
    p->relative_to_canvas = (milton->working_stroke.flags & StrokeFlag_RELATIVE_TO_CANVAS) ? 1 : 0;
}

static void
preset_apply(Milton* milton, const BrushPreset* p)
{
    int kind = p->kind;
    Brush* b = &milton->brushes[kind];
    b->alpha = clamp(p->alpha, 0.0f, 1.0f);
    b->hardness = clamp(p->hardness, 1.0f, k_max_hardness);
    b->pressure_opacity_min = p->pressure_opacity_min;
    b->shape = p->shape;
    b->pressure_size = p->pressure_size;
    b->pressure_size_min = clamp(p->pressure_size_min, 0.0f, 1.0f);
    b->shape_aspect = clamp(p->shape_aspect, 0.05f, 1.0f);
    b->shape_angle = p->shape_angle;
    b->tilt_angle = p->tilt_angle;

    if ( kind == BrushEnum_ERASER ) { milton->eraser_pressure_opacity = p->pressure_opacity != 0; }
    else if ( kind == BrushEnum_BLUR ) { milton->blur_pressure_opacity = p->pressure_opacity != 0; }
    else if ( milton->flags_in_eraser_mode || milton->flags_in_blur_mode ) { milton->pen_pressure_opacity_stash = p->pressure_opacity != 0; }
    else if ( p->pressure_opacity ) { milton->working_stroke.flags |= StrokeFlag_PRESSURE_TO_OPACITY; }
    else { milton->working_stroke.flags &= ~StrokeFlag_PRESSURE_TO_OPACITY; }

    if ( p->relative_to_canvas ) { milton->working_stroke.flags |= StrokeFlag_RELATIVE_TO_CANVAS; }
    else { milton->working_stroke.flags &= ~StrokeFlag_RELATIVE_TO_CANVAS; }

    milton->brush_sizes[kind] = clamp(p->size, 1, MILTON_MAX_BRUSH_SIZE);
    milton_update_brushes(milton);
}

// ---- Tool options persistence. The optional third record keeps older pen/eraser files readable.
static BrushPreset g_tool_saved[3];
static bool g_tool_loaded = false;
static u32  g_tool_last_write = 0;

static void
tool_state_path(PATH_CHAR* fname)
{
    PATH_CHAR tmp[MAX_PATH] = TO_PATH_STR("tool_options.bin");
    platform_fname_at_config(tmp, MAX_PATH);
    memcpy(fname, tmp, sizeof(tmp));
}

static bool
read_tool_state(Milton* milton, FILE* fd)
{
    u32 size = 0;
    BrushPreset in[3] = {};
    if ( fread(&size, sizeof(size), 1, fd) != 1 || size != sizeof(BrushPreset)
         || fread(in, sizeof(BrushPreset), 2, fd) != 2
         || in[0].kind != BrushEnum_PEN || in[1].kind != BrushEnum_ERASER ) {
        milton_log("Could not read pen/eraser tool options\n");
        return false;
    }
    size_t bytes = fread(&in[2], 1, sizeof(BrushPreset), fd);
    if ( ferror(fd) || (bytes != 0 && (bytes != sizeof(BrushPreset) || in[2].kind != BrushEnum_BLUR)) ) {
        milton_log("Could not read blur tool options\n");
        return false;
    }
    for ( int i = 0; i < (bytes ? 3 : 2); ++i ) { preset_apply(milton, &in[i]); }
    return true;
}

static void
tool_state_tick(Milton* milton, bool flush = false)
{
    PATH_CHAR fname[MAX_PATH];
    tool_state_path(fname);
    if ( !g_tool_loaded ) {
        g_tool_loaded = true;
        FILE* fd = platform_fopen(fname, TO_PATH_STR("rb"));
        if ( fd ) {
            read_tool_state(milton, fd);
            fclose(fd);
        }
        memset(g_tool_saved, 0, sizeof(g_tool_saved));
        preset_capture(milton, &g_tool_saved[0], BrushEnum_PEN);
        preset_capture(milton, &g_tool_saved[1], BrushEnum_ERASER);
        preset_capture(milton, &g_tool_saved[2], BrushEnum_BLUR);
        return;
    }
    BrushPreset cur[3];
    memset(cur, 0, sizeof(cur));
    preset_capture(milton, &cur[0], BrushEnum_PEN);
    preset_capture(milton, &cur[1], BrushEnum_ERASER);
    preset_capture(milton, &cur[2], BrushEnum_BLUR);
    if ( memcmp(cur, g_tool_saved, sizeof(cur)) == 0 ) { return; }
    // Writes are throttled while a slider is dragged; the frame is kept alive so the last value is written.
    if ( milton->platform ) { milton->platform->force_next_frame = true; }
    u32 now = SDL_GetTicks();
    if ( !flush && now - g_tool_last_write < 400 ) { return; }
    g_tool_last_write = now;
    FILE* fd = platform_fopen(fname, TO_PATH_STR("wb"));
    if ( fd ) {
        u32 sz = sizeof(BrushPreset);
        bool ok = fwrite(&sz, sizeof(sz), 1, fd) == 1
                  && fwrite(cur, sizeof(BrushPreset), 3, fd) == 3;
        if ( fclose(fd) != 0 ) { ok = false; }
        if ( ok ) {
            memcpy(g_tool_saved, cur, sizeof(cur));
        } else {
            milton_log("Could not write tool options\n");
        }
    } else {
        milton_log("Could not open tool options for writing\n");
    }
}

void
gui_save_tool_state(Milton* milton)
{
    tool_state_tick(milton, true);
}

static void
gui_presets_section(Milton* milton, f32 s)
{
    int kind = milton_get_brush_enum(milton);
    if ( kind != BrushEnum_PEN && kind != BrushEnum_ERASER ) { return; }
    if ( !g_presets_loaded ) { presets_load(); }

    static int rename_idx = -1;
    static int rename_grace = 0;

    ImGui::Separator();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Presets");
    ImGui::SameLine();
    if ( gui_small_icon_button("add_preset", GuiIcon_ADD, "+") && g_num_presets < MAX_BRUSH_PRESETS ) {
        BrushPreset* p = &g_presets[g_num_presets++];
        memset(p, 0, sizeof(*p));
        int n = 0;
        for ( int i = 0; i < g_num_presets; ++i ) { n += g_presets[i].kind == kind; }
        snprintf(p->name, sizeof(p->name), "%s %d", kind == BrushEnum_PEN ? "Brush" : "Eraser", n + 1);
        preset_capture(milton, p, kind);
        presets_save();
    }
    if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("New preset from the current settings"); }

    const ImGuiStyle& st = ImGui::GetStyle();
    const f32 small_w = ImGui::GetFrameHeight();
    const f32 buttons_w = 3 * (small_w + st.ItemSpacing.x);
    int to_remove = -1;
    for ( int i = 0; i < g_num_presets; ++i ) {
        BrushPreset* p = &g_presets[i];
        if ( p->kind != kind ) { continue; }
        ImGui::PushID(i);
        const f32 w = max(ImGui::GetContentRegionAvailWidth() - buttons_w, small_w);
        if ( rename_idx == i ) {
            if ( rename_grace == 2 ) { ImGui::SetKeyboardFocusHere(); }
            ImGui::PushItemWidth(w);
            bool done = ImGui::InputText("##rename", p->name, sizeof(p->name), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            ImGui::PopItemWidth();
            if ( rename_grace > 0 ) { --rename_grace; }
            else if ( !ImGui::IsItemActive() ) { done = true; }
            if ( done ) {
                if ( p->name[0] == 0 ) { snprintf(p->name, sizeof(p->name), "Preset"); }
                rename_idx = -1;
                presets_save();
            }
        }
        else {
            ImGui::AlignTextToFramePadding();
            if ( ImGui::Selectable(p->name, false, 0, ImVec2(w, 0)) ) {
                preset_apply(milton, p);
                milton->gui->flags |= (i32)MiltonGuiFlags_SHOWING_PREVIEW;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Use %s", p->name); }
        }
        ImGui::SameLine();
        if ( gui_small_icon_button("rename", GuiIcon_RENAME, "r") ) {
            rename_idx = i;
            rename_grace = 2;
        }
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Rename"); }
        ImGui::SameLine();
        if ( gui_small_icon_button("save", GuiIcon_SAVE, "s") ) {
            preset_capture(milton, p, kind);
            presets_save();
        }
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Save the current settings to this preset"); }
        ImGui::SameLine();
        if ( gui_small_icon_button("delete", GuiIcon_TRASH, "-") ) { to_remove = i; }
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Delete"); }
        ImGui::PopID();
    }
    if ( to_remove >= 0 ) {
        for ( int i = to_remove; i < g_num_presets - 1; ++i ) { g_presets[i] = g_presets[i+1]; }
        --g_num_presets;
        rename_idx = -1;
        presets_save();
    }
}
// Returns the height of the window.
i32
gui_brush_window(MiltonInput* input, PlatformState* platform, Milton* milton, PlatformSettings* prefs, b32 reset_gui)
{
    if ( !current_mode_is_for_drawing(milton) && milton->current_mode != MiltonMode::FILL ) {
        return 0;
    }
    MiltonGui* gui = milton->gui;
    const f32 s = gui->scale;
    i32 window_height = 0;

    gui_tools_window(input, milton);

    const f32 top = gui->menu_visible ? ImGui::GetFrameHeight() : 0.0f;
    ImGui::SetNextWindowPos(ImVec2(s*kToolsPanelWidth + s*6, top + s*6));
    ImGui::SetNextWindowSize(ImVec2(s*GUI_TOOL_OPTIONS_WIDTH, 0));

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(s*6, s*4));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(s*6, s*3));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(s*4, s*2));

    const char* title = "Brush Options";
    switch ( milton->current_mode ) {
        case MiltonMode::PEN:                 title = "Tool Options (Brush)";  break;
        case MiltonMode::ERASER:              title = "Tool Options (Eraser)"; break;
        case MiltonMode::BLUR:                title = "Tool Options (Blur)";   break;
        case MiltonMode::PRIMITIVE_LINE:      title = "Tool Options (Line)";   break;
        case MiltonMode::PRIMITIVE_RECTANGLE: title = "Tool Options (Rect)";   break;
        case MiltonMode::PRIMITIVE_GRID:      title = "Tool Options (Grid)";   break;
        case MiltonMode::FILL:                title = "Tool Options (Fill)";   break;
        default: break;
    }
    if ( selection_lasso_armed(milton) ) { title = "Tool Options (Lasso)"; }
    char title_id[64];
    snprintf(title_id, sizeof(title_id), "%s###brush_options", title);

    if ( ImGui::Begin(title_id, NULL, flags) ) {
        // Clicking the title bar toggles the panel's contents.
        {
            ImVec2 wp = ImGui::GetWindowPos();
            ImVec2 mp = ImGui::GetIO().MousePos;
            f32 title_h = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2;
            if ( ImGui::IsMouseClicked(0)
                 && mp.x >= wp.x && mp.x < wp.x + ImGui::GetWindowWidth()
                 && mp.y >= wp.y && mp.y < wp.y + title_h ) {
                gui->tool_options_collapsed = !gui->tool_options_collapsed;
            }
        }
        if ( gui->tool_options_collapsed ) {
            window_height = (i32)ImGui::GetWindowSize().y;
            if ( prefs ) { prefs->tool_options_collapsed = gui->tool_options_collapsed; }
            ImGui::End();
            ImGui::PopStyleVar(3);
            return window_height;
        }
        if ( selection_lasso_armed(milton) ) {
            bool whole = milton->settings->lasso_whole != 0;
            if ( ImGui::Checkbox("Select whole strokes", &whole) ) { milton->settings->lasso_whole = whole ? 1 : 0; milton_settings_save(milton->settings); }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Transform entire strokes instead of cutting them at the selection boundary"); }
            window_height = (i32)ImGui::GetWindowSize().y;
            ImGui::End();
            ImGui::PopStyleVar(3);
            return window_height;
        }
        if ( milton->current_mode == MiltonMode::FILL ) {
            const bool has_selection = selection_region(milton) != NULL;
            const Binding* fill_key = &milton->settings->bindings.bindings[Action_MODE_FILL];
            char key[64];
            hotkey_label(fill_key, key, sizeof(key));
            ImGui::Text("Hotkey: %s", fill_key->bound_key == Binding::UNBOUND ? "Unbound" : key);
            if ( !has_selection ) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
                ImGui::TextWrapped("Fill can only be used when there is an active selection. "
                                   "Select an area with the Lasso first.");
                ImGui::PopStyleColor();
            }
            if ( !has_selection ) { ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f); }
            if ( gui_icon_button("fill_selection", GuiIcon_FILL, "Fill", ImVec2(ImGui::GetContentRegionAvailWidth(), s*24), s*20)
                 && has_selection ) {
                selection_command(milton, SelCmd_FILL);
            }
            if ( !has_selection ) { ImGui::PopStyleVar(); }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip(has_selection ? "Fill the selection with the current colour"
                                                : "Needs an active selection");
            }
            ImGui::PushItemWidth(s*110);
            float opacity = milton->settings->fill_opacity * 100.0f;
            if ( ImGui::SliderFloat("Fill opacity", &opacity, 1, 100, "%.0f%%") ) {
                milton->settings->fill_opacity = min(max(opacity / 100.0f, 0.01f), 1.0f);
            }
            if ( ImGui::IsItemDeactivatedAfterEdit() ) { milton_settings_save(milton->settings); }
            ImGui::PopItemWidth();
            bool fill_preserve = milton->settings->fill_preserve_opacity != 0;
            if ( ImGui::Checkbox(loc(TXT_preserve_opacity), &fill_preserve) ) {
                milton->settings->fill_preserve_opacity = fill_preserve ? 1 : 0;
                milton_settings_save(milton->settings);
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Fill without exceeding the opacity already on the layer, "
                                  "unless the fill is more opaque");
            }
            window_height = (i32)ImGui::GetWindowSize().y;
            ImGui::End();
            ImGui::PopStyleVar(3);
            return window_height;
        }
        ImGui::PushItemWidth(s*110);

        const bool blur = milton->current_mode == MiltonMode::BLUR;
        const bool cut_eraser = milton->current_mode == MiltonMode::ERASER && milton->settings->eraser_cut;
        if ( !cut_eraser && (milton->current_mode == MiltonMode::PEN || milton->current_mode == MiltonMode::ERASER
             || blur || mode_is_for_primitives(milton->current_mode)) ) {
            const float pen_alpha = milton_get_brush_alpha(milton);
            mlt_assert(pen_alpha >= 0.0f && pen_alpha <= 1.0f);
            float mut_alpha = pen_alpha*100;
            ImGui::SliderFloat(blur ? "Strength" : loc(TXT_opacity), &mut_alpha, 1, 100, "%.0f%%");

            mut_alpha /= 100.0f;
            if (mut_alpha > 1.0f ) mut_alpha = 1.0f;
            if ( mut_alpha != pen_alpha ) {
                milton_set_brush_alpha(milton, mut_alpha);
                gui->flags |= (i32)MiltonGuiFlags_SHOWING_PREVIEW;
            }
        }
        const auto size = milton_get_brush_radius(milton);
        auto mut_size = size;
        ImGui::SliderInt(loc(TXT_brush_size), &mut_size, 1, MILTON_MAX_BRUSH_SIZE);
        if ( mut_size != size ) {
            milton_set_brush_size(milton, mut_size);
            gui->flags |= (i32)MiltonGuiFlags_SHOWING_PREVIEW;
        }
        if ( blur ) {
            bool opacity_smoothing = milton->settings->blur_opacity_smoothing != 0;
            if ( ImGui::Checkbox("Opacity smoothing mode", &opacity_smoothing) ) {
                milton->settings->blur_opacity_smoothing = opacity_smoothing ? 1 : 0;
                milton_settings_save(milton->settings);
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Instead of softening edges, move nearby paint opacity toward a predominant\n"
                                  "local opacity. Fully transparent and fully opaque samples are deliberately biased away from.");
            }
            Brush* brush = &milton->brushes[BrushEnum_BLUR];
            bool size_pressure = brush->pressure_size != 0;
            if ( ImGui::Checkbox("Size from pressure", &size_pressure) ) {
                brush->pressure_size = size_pressure;
            }
            if ( size_pressure ) {
                float minimum = brush->pressure_size_min * 100.0f;
                if ( ImGui::SliderFloat("Min size", &minimum, 0, 100, "%.0f%%") ) {
                    brush->pressure_size_min = minimum / 100.0f;
                }
            }
            ImGui::Checkbox("Strength from pressure", &milton->blur_pressure_opacity);
            bool continuous = milton->settings->blur_continuous != 0;
            if ( ImGui::Checkbox("Continuous", &continuous) ) {
                milton->settings->blur_continuous = continuous ? 1 : 0;
                milton_settings_save(milton->settings);
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Keep applying the current blur mode where the tip is held still.");
            }
            if ( continuous ) {
                float rate = clamp(milton->settings->blur_continuous_rate, 1.0f, 30.0f);
                if ( ImGui::SliderFloat("Rate", &rate, 1.0f, 30.0f, "%.0f / s") ) {
                    milton->settings->blur_continuous_rate = clamp(rate, 1.0f, 30.0f);
                }
                if ( ImGui::IsItemDeactivatedAfterEdit() ) { milton_settings_save(milton->settings); }
            }
        }

        if ( milton->current_mode == MiltonMode::PEN || milton->current_mode == MiltonMode::ERASER ) {
            Brush* shape_brush = &milton->brushes[milton_get_brush_enum(milton)];
            bool size_pressure = shape_brush->pressure_size != 0;
            if ( ImGui::Checkbox("Size from pressure", &size_pressure) ) {
                shape_brush->pressure_size = size_pressure ? 1 : 0;
            }
            if ( size_pressure ) {
                f32 min_percent = shape_brush->pressure_size_min * 100.0f;
                if ( ImGui::SliderFloat("Min size", &min_percent, 0.0f, 100.0f, "%.0f%%") ) {
                    shape_brush->pressure_size_min = clamp(min_percent, 0.0f, 100.0f) / 100.0f;
                }
            }
            int shape = shape_brush->shape;
            ImGui::RadioButton("Round", &shape, BrushShape_ROUND);
            ImGui::SameLine();
            ImGui::RadioButton("Rectangle", &shape, BrushShape_RECTANGLE);
            shape_brush->shape = shape;
            if ( shape == BrushShape_RECTANGLE ) {
                f32 aspect_percent = shape_brush->shape_aspect * 100.0f;
                if ( ImGui::SliderFloat("Aspect", &aspect_percent, 5.0f, 100.0f, "%.0f%%") ) {
                    shape_brush->shape_aspect = clamp(aspect_percent, 5.0f, 100.0f) / 100.0f;
                }
                shape_brush->shape_aspect = clamp(shape_brush->shape_aspect, 0.05f, 1.0f);
                bool tilt = shape_brush->tilt_angle != 0;
                if ( ImGui::Checkbox("Tilt rotates tip", &tilt) ) {
                    shape_brush->tilt_angle = tilt ? 1 : 0;
                }
                ImGui::SliderFloat(tilt ? "Angle offset" : "Angle", &shape_brush->shape_angle, 0.0f, 180.0f, "%.0f deg");
                shape_brush->shape_angle = clamp(shape_brush->shape_angle, 0.0f, 180.0f);
            }
        }

        if ( milton->current_mode == MiltonMode::PRIMITIVE_GRID ) {
            ImGui::SliderInt(loc(TXT_grid_columns), &milton->grid_columns, 1, MILTON_MAX_GRID_SIZE);
            ImGui::SliderInt(loc(TXT_grid_rows), &milton->grid_rows, 1, MILTON_MAX_GRID_SIZE);
        }

        if ( !cut_eraser ) {
            int brush_enum = milton_get_brush_enum(milton);
            f32* hardness = &milton->brushes[brush_enum].hardness;
            // Very soft edges show seams between nearby passes, so the slider starts at a minimum.
            const f32 k_min_hardness_percent = clamp(milton->settings->hardness_min_percent, 0.0f, 95.0f);
            f32 percent = (*hardness - 1.0f) / (k_max_hardness - 1.0f) * 100.0f;
            if ( percent < k_min_hardness_percent ) {
                percent = k_min_hardness_percent;
                *hardness = 1.0f + percent / 100.0f * (k_max_hardness - 1.0f);
            }
            // The slider shows 0-100%, mapped onto the real range above the minimum.
            f32 shown = (percent - k_min_hardness_percent) / (100.0f - k_min_hardness_percent) * 100.0f;
            if ( ImGui::SliderFloat(loc(TXT_hardness), &shown, 0.0f, 100.0f, "%.0f%%") ) {
                percent = k_min_hardness_percent + shown / 100.0f * (100.0f - k_min_hardness_percent);
                *hardness = 1.0f + percent / 100.0f * (k_max_hardness - 1.0f);
            }
            // A hard brush uses the fast path; anything softer needs the feathered path.
            if ( *hardness < k_max_hardness ) {
                milton->working_stroke.flags |= StrokeFlag_DISTANCE_TO_OPACITY;
            } else {
                milton->working_stroke.flags &= ~StrokeFlag_DISTANCE_TO_OPACITY;
            }

            if ( !blur && !(milton->working_stroke.flags & StrokeFlag_ERASER) ) {
            ImGui::CheckboxFlags(loc(TXT_opacity_pressure), reinterpret_cast<u32*>(&milton->working_stroke.flags), StrokeFlag_PRESSURE_TO_OPACITY);
            if ( milton->working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY ) {
                f32* min_opacity = &milton->brushes[brush_enum].pressure_opacity_min;
                ImGui::SliderFloat(loc(TXT_minimum), min_opacity, 0.0f, milton->brushes[brush_enum].alpha);
            }
            if ( milton->current_mode == MiltonMode::PEN ) {
                bool preserve = milton->settings->preserve_opacity != 0;
                if ( ImGui::Checkbox(loc(TXT_preserve_opacity), &preserve) ) {
                    milton->settings->preserve_opacity = preserve;
                    milton_settings_save(milton->settings);
                }
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("Overlaps don't build up past the more opaque paint on this layer.");
                }
            }
            }
        }

        if ( milton->working_stroke.flags & StrokeFlag_ERASER ) {
            bool cut = milton->settings->eraser_cut != 0;
            if ( ImGui::Checkbox("Cut strokes", &cut) ) {
                milton->settings->eraser_cut = cut ? 1 : 0;
                milton_settings_save(milton->settings);
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Splits strokes along the eraser path instead of erasing pixels.");
            }
            if ( !cut ) {
                ImGui::Checkbox(loc(TXT_opacity_pressure), &milton->eraser_pressure_opacity);
                if ( milton->eraser_pressure_opacity ) {
                    ImGui::SliderFloat(loc(TXT_minimum), &milton->brushes[BrushEnum_ERASER].pressure_opacity_min, 0.0f, milton->brushes[BrushEnum_ERASER].alpha);
                }
            }
        }

        ImGui::CheckboxFlags(loc(TXT_size_relative_to_canvas),
                             reinterpret_cast<u32*>(&milton->working_stroke.flags),
                             StrokeFlag_RELATIVE_TO_CANVAS);

        ImGui::PopItemWidth();

        gui_presets_section(milton, s);

        ImVec2 pos  = ImGui::GetWindowPos();
        ImVec2 size_w = ImGui::GetWindowSize();
        window_height = (i32)size_w.y;
        if ( gui->flags & MiltonGuiFlags_SHOWING_PREVIEW ) {
            gui->preview_pos = {
                (i32)(pos.x + size_w.x + milton_get_brush_radius(milton)),
                (i32)(pos.y),
            };
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);

    if ( prefs ) { prefs->tool_options_collapsed = gui->tool_options_collapsed; }
    return window_height;
}
void
gui_menu(MiltonInput* input, PlatformState* platform, Milton* milton, b32& show_settings, b32* reset_gui)
{
    // Menu ----
    int menu_style_stack = 0;

    MiltonGui* gui = milton->gui;
    CanvasState* canvas = milton->canvas;

    // TODO: translate

    if ( gui->menu_visible ) {
        if ( ImGui::BeginMainMenuBar() ) {
            if ( ImGui::BeginMenu(loc(TXT_file)) ) {
                if ( ImGui::MenuItem(loc(TXT_new_milton_canvas)) ) {
                    b32 save_file = false;
                    if ( layer::count_strokes(milton->canvas->root_layer) > 0 ) {
                        if ( milton->flags & MiltonStateFlags_DEFAULT_CANVAS ) {
                            save_file = platform_dialog_yesno(loc(TXT_default_will_be_cleared), "Save?");
                        }
                    }
                    if ( save_file ) {
                        PATH_CHAR* name = platform_save_dialog(FileKind_MILTON_CANVAS);
                        if ( name ) {
                            milton_log("Saving to %s\n", name);
                            milton_set_canvas_file(milton, name);
                            milton_save(milton);
                            b32 del = platform_delete_file_at_config(TO_PATH_STR("MiltonPersist.mlt"), DeleteErrorTolerance_OK_NOT_EXIST);
                            if ( del == false ) {
                                platform_dialog("Could not delete contents. The work will be still be there even though you saved it to a file.",
                                                "Info");
                            }
                        }
                    }

                    // New Canvas
                    milton_reset_canvas_and_set_default(milton);
                    canvas = milton->canvas;
                    input->flags |= MiltonInputFlags_FULL_REFRESH;
                    milton->flags |= MiltonStateFlags_DEFAULT_CANVAS;
                }
                b32 save_requested = false;
                if ( ImGui::MenuItem(loc(TXT_open_milton_canvas)) ) {
                    // If current canvas is MiltonPersist, then prompt to save
                    if ( ( milton->flags & MiltonStateFlags_DEFAULT_CANVAS ) ) {
                        b32 save_file = false;
                        if ( layer::count_strokes(milton->canvas->root_layer) > 0 ) {
                            save_file = platform_dialog_yesno(loc(TXT_default_will_be_cleared), "Save?");
                        }
                        if ( save_file ) {
                            PATH_CHAR* name = platform_save_dialog(FileKind_MILTON_CANVAS);
                            if ( name ) {
                                milton_log("Saving to %s\n", name);
                                milton_set_canvas_file(milton, name);
                                milton_save(milton);
                                b32 del = platform_delete_file_at_config(TO_PATH_STR("MiltonPersist.mlt"),
                                                                         DeleteErrorTolerance_OK_NOT_EXIST);
                                if ( del == false ) {
                                    platform_dialog("Could not delete default canvas. Contents will be still there when you create a new canvas.",
                                                    "Info");
                                }
                            }
                        }
                    }
                    PATH_CHAR* fname = platform_open_dialog(FileKind_MILTON_CANVAS);
                    if ( fname ) {
                        milton_set_canvas_file(milton, fname);
                        input->flags |= MiltonInputFlags_OPEN_FILE;
                    }
                }
                if ( ImGui::MenuItem("Save Milton Canvas", "Ctrl+S") ) {
                    if ( !(milton->flags & MiltonStateFlags_DEFAULT_CANVAS) ) {
                        input->flags |= MiltonInputFlags_SAVE_FILE;
                    } else {
                        save_requested = true;
                    }
                }
                if ( ImGui::MenuItem(loc(TXT_save_milton_canvas_as_DOTS)) || save_requested ) {
                    // NOTE(possible refactor): There is a copy of this at milton.c end of file
                    PATH_CHAR* name = platform_save_dialog(FileKind_MILTON_CANVAS);
                    if ( name ) {
                        milton_log("Saving to %s\n", name);
                        milton_set_canvas_file(milton, name);
                        input->flags |= MiltonInputFlags_SAVE_FILE;
                        b32 del = platform_delete_file_at_config(TO_PATH_STR("MiltonPersist.mlt"),
                                                                 DeleteErrorTolerance_OK_NOT_EXIST);
                        if ( del == false ) {
                            platform_dialog(loc(TXT_could_not_delete_default_canvas),
                                            "Info");
                        }
                    }
                }
                if ( ImGui::MenuItem(loc(TXT_export_to_image_DOTS)) ) {
                    milton_enter_mode(milton, MiltonMode::EXPORTING);
                }
                if ( ImGui::MenuItem(loc(TXT_settings)) && !show_settings ) {
                    milton_set_gui_visibility(milton, true);
                    show_settings = true;
                    *gui->original_settings = *milton->settings;
                    for (sz i = Action_FIRST; i < Action_COUNT; ++i) {
                        gui->scratch_binding_key[i][0] = gui->original_settings->bindings.bindings[i].bound_key;
                    }
                }
                if ( ImGui::MenuItem(loc(TXT_quit)) ) {
                    milton_try_quit(milton);
                }
                ImGui::EndMenu();
            } // file menu
            if ( ImGui::BeginMenu(loc(TXT_edit)) ) {
                if ( ImGui::MenuItem(loc(TXT_undo) ) ) {
                    input->flags |= MiltonInputFlags_UNDO;
                }
                if ( ImGui::MenuItem(loc(TXT_redo)) ) {
                    input->flags |= MiltonInputFlags_REDO;
                }
                ImGui::Separator();
                if ( ImGui::MenuItem("Optimize...") ) {
                    optimize_request(milton);
                }
                ImGui::EndMenu();
            }

            if ( ImGui::BeginMenu(loc(TXT_canvas), /*enabled=*/true) ) {
                if ( ImGui::BeginMenu(loc(TXT_set_background_color)) ) {
                    gui_background_picker(milton, BackgroundPickerSource_MENU);
                    ImGui::TextDisabled("Preview is approximate until released.");
                    ImGui::EndMenu();
                }
                if ( ImGui::MenuItem(loc(TXT_zoom_in)) ) {
                    if ( milton_set_zoom_at_screen_center(milton) ) { input->scale++; }
                }
                if ( ImGui::MenuItem(loc(TXT_zoom_out)) ) {
                    if ( milton_set_zoom_at_screen_center(milton) ) { input->scale--; }
                }
                ImGui::EndMenu();
            }
            if ( ImGui::BeginMenu(loc(TXT_tools)) ) {
                if ( ImGui::MenuItem("Hotkeys...") ) {
                    gui->show_hotkeys = true;
                    milton_set_gui_visibility(milton, true);
                }
                if ( ImGui::MenuItem("Pen & Input Settings...") ) {
                    gui->show_pen_settings = true;
                    milton_set_gui_visibility(milton, true);
                }
                // Brush
                if ( ImGui::MenuItem(loc(TXT_brush)) ) {
                    input->mode_to_set = MiltonMode::PEN;
                }
                if ( ImGui::BeginMenu(loc(TXT_brush_options)) ) {

                    // Toggling brush smoothing is barely noticeable...

                    // b32 smoothing_enabled = milton_brush_smoothing_enabled(milton);
                    // char* entry_str = smoothing_enabled? loc(TXT_disable_stroke_smoothing) : loc(TXT_enable_stroke_smoothing);

                    // if ( ImGui::MenuItem(entry_str) ) {
                    //     milton_toggle_brush_smoothing(milton);
                    // }

                    // Decrease / increase brush size
                    if ( ImGui::MenuItem(loc(TXT_decrease_brush_size)) ) {
                        for (int i=0;i<5;++i) milton_decrease_brush_size(milton);
                    }
                    if ( ImGui::MenuItem(loc(TXT_increase_brush_size)) ) {
                        for (int i=0;i<5;++i) milton_increase_brush_size(milton);
                    }
                    // Opacity shortcuts

                    f32 opacities[] = { 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f };
                    for ( i32 i = 0; i < array_count(opacities); ++i ) {
                        char entry[128] = {};
                        snprintf(entry, array_count(entry), "%s %d%% - [%d]",
                                 loc(TXT_set_opacity_to), (int)(100 * opacities[i]), i == 9 ? 0 : i+1);
                        if ( ImGui::MenuItem(entry) ) {
                            milton_set_brush_alpha(milton, opacities[i]);
                        }
                    }
                    ImGui::EndMenu();
                }
                // Eraser
                if ( ImGui::MenuItem(loc(TXT_eraser)) ) {
                    input->mode_to_set = MiltonMode::ERASER;
                }
                // Panning
                char* move_str = platform->is_panning==false? loc(TXT_move_canvas) : loc(TXT_stop_moving_canvas);
                if ( ImGui::MenuItem(move_str) ) {
                    platform->waiting_for_pan_input = true;
                }
                // Eye Dropper
                if ( ImGui::MenuItem(loc(TXT_eye_dropper)) ) {
                    input->mode_to_set = MiltonMode::EYEDROPPER;
                }
                ImGui::EndMenu();
            }
            if ( ImGui::BeginMenu(loc(TXT_view)) ) {
                if ( ImGui::MenuItem(loc(TXT_toggle_gui_visibility)) ) {
                    milton_toggle_gui_visibility(milton);
                }

                if ( ImGui::MenuItem(loc(TXT_peek_out)) ) {
                    peek_out_trigger_start(milton, PeekOut_CLICK_TO_EXIT);
                }

                if ( ImGui::MenuItem(loc(TXT_reset_view_at_origin)) ) {
                    reset_transform_at_origin(
                        &milton->view->pan_center,
                        &milton->view->scale,
                        &milton->view->angle);
                    gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
                }

                if ( ImGui::MenuItem(loc(TXT_reset_GUI)) ) {
                    *reset_gui = true;
                }

                if ( ImGui::MenuItem("Flight Path", NULL, milton->gui->show_flight_path) ) {
                    milton->gui->show_flight_path = !milton->gui->show_flight_path;
                    milton_set_gui_visibility(milton, true);
                }

                if ( ImGui::MenuItem("Perspective", NULL, milton->gui->show_perspective) ) {
                    milton->gui->show_perspective = !milton->gui->show_perspective;
                    milton_set_gui_visibility(milton, true);
                }

#if MILTON_ENABLE_PROFILING
                if ( ImGui::MenuItem("Toggle Debug Data [BACKQUOTE]") ) {
                    milton->viz_window_visible = !milton->viz_window_visible;
                }
#endif
                ImGui::EndMenu();
            }
            if ( ImGui::BeginMenu(loc(TXT_help)) ) {
                if ( ImGui::MenuItem(loc(TXT_help_me)) ) {
                    //platform_open_link("https://www.youtube.com/watch?v=g27gHio2Ohk");
                    platform_open_link("http://www.miltonpaint.com/help/");
                }
                if ( ImGui::MenuItem(loc(TXT_milton_version)) ) {
                    char buffer[1024];
                    snprintf(buffer, array_count(buffer),
                             "Milton version %d.%d.%d",
                             MILTON_MAJOR_VERSION, MILTON_MINOR_VERSION, MILTON_MICRO_VERSION);
                    platform_dialog(buffer, "Milton Version");
                }
                if (  ImGui::MenuItem(loc(TXT_website))  ) {
                    platform_open_link("http://miltonpaint.com");
                }
                ImGui::EndMenu();
            }
            PATH_CHAR* utf16_name = str_trim_to_last_slash(milton->persist->mlt_file_path);

            char file_name[MAX_PATH] = {};
            utf16_to_utf8_simple(utf16_name, file_name);

            char msg[1024];
            WallTime lst = milton->persist->last_save_time;

            // TODO: Translate!
            snprintf(msg, 1024, "\t%s -- Last saved: %.2d:%.2d:%.2d\t\tZoom level %.6f%s",
                     (milton->flags & MiltonStateFlags_DEFAULT_CANVAS) ? loc(TXT_OPENBRACKET_default_canvas_CLOSE_BRACKET):
                     file_name,
                     lst.hours, lst.minutes, lst.seconds,
                     // We divide by the default scale to give a frame of
                     // reference to the user, where 1.0 is the default. For
                     // our calculations in other places, we don't do the
                     // divide.
                     milton_zoom_level(milton, milton->view->scale),
                     milton_coordinate_resolution(milton) == MLT_RESOLUTION_DEEP ? "" : " (legacy zoom)");

            if ( ImGui::BeginMenu(msg, /*bool enabled = */false) ) {
                ImGui::EndMenu();
            }
            // Canvas rotation and flip.
            {
                CanvasView* view = milton->view;
                i32 angle = (i32)roundf(view->angle / PI * 180.0f) % 360;
                if ( angle < 0 ) { angle += 360; }
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%s", loc(TXT_rotation));
                ImGui::PushItemWidth(gui->scale * 44);
                if ( ImGui::InputInt("##rotation", &angle, 0, 0,
                                     ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsDecimal) ) {
                    f32 previous_angle = view->angle;
                    view->angle = (f32)angle / 180.0f * PI;
                    if ( !milton_set_zoom_at_screen_center(milton) ) { view->angle = previous_angle; }
                }
                ImGui::PopItemWidth();
                if ( gui_small_icon_button("reset_rotation", GuiIcon_RESET_ROTATION, "R") ) {
                    milton_reset_rotation(milton);
                }
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Reset Rotation"); }
                if ( gui_small_icon_button("reset_zoom", GuiIcon_RESET_ZOOM, "Z") ) {
                    milton_reset_zoom(milton);
                }
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Reset Zoom"); }
                if ( gui_small_icon_button("home", GuiIcon_HOME, "H") ) {
                    milton_go_home(milton);
                }
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("Canvas origin, default zoom level and no rotation.");
                }
                if ( gui_small_icon_button("nearest", GuiIcon_NEAREST, "N") ) {
                    milton_center_on_nearest_stroke(milton);
                }
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("Centre on the nearest stroke in a visible layer, keeping the zoom.");
                }
                if ( gui_small_icon_button("flip", GuiIcon_FLIP, "F") ) {
                    milton_flip_canvas_horizontal(milton);
                }
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Flip horizontally"); }
            }
            ImGui::EndMainMenuBar();
        }
        ImGui::PopStyleColor(menu_style_stack);
    }
}


static void
gui_rendering_indicator(Milton* milton, ImVec2 center)
{
    if ( !gpu_canvas_rendering(milton->renderer) ) { return; }
    const f32 pulse = 0.5f + 0.5f * (f32)sin(ImGui::GetTime() * 2 * kPi);
    const int alpha = (int)(100 + 155 * pulse);
    ImGui::GetOverlayDrawList()->AddCircleFilled(center, milton->gui->scale * 3,
                                                IM_COL32(0, 160, 255, alpha), 16);
}

// Faint CPU / GPU / memory readout in the bottom centre, refreshed about once a second.
static void
gui_perf_stats(Milton* milton)
{
    if ( !milton->settings->show_perf_stats ) { return; }
    static SystemStats stats = {};
    static u64 last = 0;
    u64 now = perf_counter();
    if ( last == 0 || perf_count_to_sec(now - last) >= 1.0f ) {
        platform_system_stats(&stats);
        last = now;
    }
    char lines[4][96];
    int n = 0;
    if ( stats.gpu_percent >= 0 ) {
        snprintf(lines[n++], 96, "GPU %.0f%%  (Milton %.0f%%)", stats.gpu_percent, stats.gpu_app_percent);
    } else {
        snprintf(lines[n++], 96, "GPU n/a");
    }
    if ( stats.vram_total_mb > 0 ) {
        char used[24] = "n/a";
        if ( stats.vram_system_used_mb >= 0 ) { snprintf(used, sizeof(used), "%.0f", stats.vram_system_used_mb); }
        if ( stats.vram_used_mb >= 0 ) {
            snprintf(lines[n++], 96, "VRAM %s / %.0f MB  (Milton %.0f MB)", used, stats.vram_total_mb, stats.vram_used_mb);
        } else {
            snprintf(lines[n++], 96, "VRAM %s / %.0f MB", used, stats.vram_total_mb);
        }
    } else {
        snprintf(lines[n++], 96, "VRAM n/a");
    }
    if ( stats.cpu_percent >= 0 ) {
        snprintf(lines[n++], 96, "CPU %.0f%%", stats.cpu_percent);
    }
    if ( stats.ram_total_mb > 0 ) {
        snprintf(lines[n++], 96, "RAM %.0f MB  (system %.0f / %.0f MB)", stats.ram_used_mb,
                 stats.ram_system_used_mb, stats.ram_total_mb);
    }
    // One compact line at the bottom centre, on a faint backing so it reads on any canvas colour.
    char text[400] = "";
    for ( int i = 0; i < n; ++i ) {
        if ( i ) { strcat(text, "   |   "); }
        strcat(text, lines[i]);
    }
    f32 ui = milton->gui->scale;
    ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImFont* font = ImGui::GetFont();
    f32 fsize = ImGui::GetFontSize() * 0.8f;
    ImVec2 sz = font->CalcTextSizeA(fsize, FLT_MAX, 0.0f, text);
    f32 pad = ui * 5;
    f32 dot_space = ui * 14;
    ImVec2 p0 = ImVec2((ds.x - sz.x - dot_space) * 0.5f - pad, ds.y - sz.y - pad * 2 - ui * 4);
    ImVec2 p1 = ImVec2(p0.x + sz.x + dot_space + pad * 2, p0.y + sz.y + pad * 2);
    ImDrawList* dl = ImGui::GetOverlayDrawList();
    const bool light = milton->settings->light_theme != 0;
    dl->AddRectFilled(p0, p1, light ? IM_COL32(255, 255, 255, 70) : IM_COL32(0, 0, 0, 90), ui * 4);
    dl->AddText(font, fsize, ImVec2(p0.x + pad, p0.y + pad), light ? IM_COL32(30, 30, 30, 170) : IM_COL32(230, 230, 230, 160), text);
    gui_rendering_indicator(milton, ImVec2(p0.x + pad + sz.x + ui * 8, p0.y + pad + sz.y * 0.5f));
}

#define NEAREST_HIGHLIGHT_HOLD_MS 500
#define NEAREST_HIGHLIGHT_TOTAL_MS 1300

static Stroke*
gui_nearest_highlight_stroke(Milton* milton)
{
    MiltonGui* gui = milton->gui;
    if ( !gui->nearest_highlight_start_ms ) { return NULL; }
    Layer* layer = layer::get_by_id(milton->canvas->root_layer, gui->nearest_highlight_layer_id);
    if ( !layer ) { return NULL; }
    for ( i64 i = 0; i < layer->strokes.count; ++i ) {
        Stroke* stroke = get(&layer->strokes, i);
        if ( stroke->id == gui->nearest_highlight_stroke_id ) { return stroke; }
    }
    return NULL;
}

// Raster-space runs of the highlighted path; unrepresentable points split the path.
static void
gui_nearest_highlight_draw(Milton* milton, Stroke* stroke, ImDrawList* dl, f32 alpha)
{
    static ImVector<ImVec2> run;
    const f32 ui = milton->gui->scale;
    const ImU32 outline = IM_COL32(0, 0, 0, (int)(190 * alpha));
    const ImU32 glow = IM_COL32(255, 200, 40, (int)(255 * alpha));
    auto flush = [&]() {
        if ( run.Size == 1 ) {
            dl->AddCircleFilled(run[0], ui * 5, outline, 16);
            dl->AddCircleFilled(run[0], ui * 3.5f, glow, 16);
        } else if ( run.Size > 1 ) {
            dl->AddPolyline(run.Data, run.Size, outline, false, ui * 6);
            dl->AddPolyline(run.Data, run.Size, glow, false, ui * 3);
        }
        run.resize(0);
    };
    const double limit = 1 << 20;  // Keep ImGui's float vertices well conditioned.
    for ( i32 i = 0; i < stroke->num_points; ++i ) {
        v2l p;
        if ( !try_canvas_to_raster_with_scale(milton->view, stroke->points[i], milton->view->scale, &p)
             || !(fabs((double)p.x) <= limit && fabs((double)p.y) <= limit) ) {
            flush();
            continue;
        }
        ImVec2 v = ImVec2((f32)p.x, (f32)p.y);
        if ( run.Size == 0 || run.back().x != v.x || run.back().y != v.y ) { run.push_back(v); }
    }
    flush();
}

static void
gui_nearest_highlight(Milton* milton, PlatformState* platform)
{
    MiltonGui* gui = milton->gui;
    if ( !gui->nearest_highlight_start_ms ) { return; }
    u32 elapsed = SDL_GetTicks() - gui->nearest_highlight_start_ms;
    Stroke* stroke = gui_nearest_highlight_stroke(milton);
    if ( !stroke || elapsed >= NEAREST_HIGHLIGHT_TOTAL_MS ) {
        gui->nearest_highlight_start_ms = 0;
        return;
    }
    f32 alpha = elapsed <= NEAREST_HIGHLIGHT_HOLD_MS ? 1.0f
                : 1.0f - (f32)(elapsed - NEAREST_HIGHLIGHT_HOLD_MS)
                         / (f32)(NEAREST_HIGHLIGHT_TOTAL_MS - NEAREST_HIGHLIGHT_HOLD_MS);
    gui_nearest_highlight_draw(milton, stroke, ImGui::GetOverlayDrawList(), alpha);
    if ( platform ) { platform->force_next_frame = true; }
}

static b32
gui_canvas_up_direction(CanvasView* view, v2f* direction)
{
    f32 x = -sinf(view->angle);
    f32 y = -cosf(view->angle);
    if ( !(fabsf(x) <= 1.0f && fabsf(y) <= 1.0f) ) { return false; }
    if ( view->flipped ) { x = -x; }
    *direction = {x, y};
    return true;
}

void
milton_imgui_tick(MiltonInput* input, PlatformState* platform,  Milton* milton, PlatformSettings* prefs)
{
    CanvasState* canvas = milton->canvas;
    MiltonGui* gui = milton->gui;
    gui->background_picker_active = false;
    tool_state_tick(milton);
    // ImGui Section

    // Spawn below the picker
    const Rect pbounds = get_bounds_for_picker_and_colors(&gui->picker);

    int color_stack = 0;

    static auto color_window_background = ImVec4{.929f, .949f, .957f, 1};
    //static auto color_title_bg        = ImVec4{.957f,.353f, .286f,1};
    static auto color_title_bg          = color_window_background;
    static auto color_title_fg          = ImVec4{151/255.f, 184/255.f, 210/255.f, 1};

    static auto color_buttons         = ImVec4{.686f, .796f, 1.0f, 1};
    static auto color_buttons_active  = ImVec4{.886f, .796f, 1.0f, 1};
    static auto color_buttons_hovered = ImVec4{.706f, .816f, 1.0f, 1};

    static auto color_menu_bg        = ImVec4{.784f, .392f, .784f, 1};
    static auto color_text           = ImVec4{.2f,.2f,.2f,1};
    static auto color_slider         = ImVec4{ 148/255.f, 182/255.f, 182/255.f,1};
    static auto frame_background     = ImVec4{ 0.862745f, 0.862745f, 0.862745f,1};
    static auto color_text_selected  = ImVec4{ 0.509804f, 0.627451f, 0.823529f,1};
    static auto color_header_hovered = color_buttons;

    picker_set_fixed_triangle(&milton->gui->picker, milton->settings->picker_triangle_rotates ? 0 : 1);
    {
        v4f want = milton->settings->light_theme ? v4f{ 0.5f, 0.5f, 0.55f, 0.6f }
                                                  : v4f{ 0x25/255.f, 0x25/255.f, 0x26/255.f, 1.0f };
        ColorPicker* cp = &milton->gui->picker;
        const v3f canvas = milton->gui->background_picker_source != BackgroundPickerSource_NONE
                           ? milton->gui->pending_background_color : milton->view->background_color;
        if ( cp->bg_color.r != want.r || cp->bg_color.g != want.g || cp->bg_color.b != want.b || cp->bg_color.a != want.a ) {
            cp->bg_color = want;
            cp->canvas_color = canvas;
            gpu_update_picker(milton->renderer, cp);
            milton->render_settings.do_full_redraw = true;
        }
        else if ( cp->canvas_color != canvas ) {
            cp->canvas_color = canvas;
            gpu_update_picker(milton->renderer, cp);
        }
    }

    if ( !milton->settings->light_theme ) {
        // VS Code Dark+ inspired palette.
        color_window_background = ImVec4{ 0x25/255.f, 0x25/255.f, 0x26/255.f, 1 };
        color_title_bg          = ImVec4{ 0x1e/255.f, 0x1e/255.f, 0x1e/255.f, 1 };
        color_title_fg          = ImVec4{ 0x33/255.f, 0x33/255.f, 0x37/255.f, 1 };
        color_buttons           = ImVec4{ 0x3c/255.f, 0x3c/255.f, 0x3c/255.f, 1 };
        color_buttons_hovered   = ImVec4{ 0x50/255.f, 0x50/255.f, 0x52/255.f, 1 };
        color_buttons_active    = ImVec4{ 0x0e/255.f, 0x63/255.f, 0x9c/255.f, 1 };
        color_menu_bg           = color_title_bg;
        color_text              = ImVec4{ 0xcc/255.f, 0xcc/255.f, 0xcc/255.f, 1 };
        color_slider            = ImVec4{ 0x00/255.f, 0x7a/255.f, 0xcc/255.f, 1 };
        frame_background        = ImVec4{ 0x3c/255.f, 0x3c/255.f, 0x3c/255.f, 1 };
        color_text_selected     = ImVec4{ 0x26/255.f, 0x4f/255.f, 0x78/255.f, 1 };
        color_header_hovered    = color_buttons_hovered;
    }
    else {
        color_window_background = ImVec4{.929f, .949f, .957f, 1};
        color_title_bg          = color_window_background;
        color_title_fg          = ImVec4{151/255.f, 184/255.f, 210/255.f, 1};
        color_buttons           = ImVec4{.686f, .796f, 1.0f, 1};
        color_buttons_active    = ImVec4{.886f, .796f, 1.0f, 1};
        color_buttons_hovered   = ImVec4{.706f, .816f, 1.0f, 1};
        color_menu_bg           = ImVec4{.784f, .392f, .784f, 1};
        color_text              = ImVec4{.2f,.2f,.2f,1};
        color_slider            = ImVec4{ 148/255.f, 182/255.f, 182/255.f,1};
        frame_background        = ImVec4{ 0.862745f, 0.862745f, 0.862745f,1};
        color_text_selected     = ImVec4{ 0.509804f, 0.627451f, 0.823529f,1};
        color_header_hovered    = color_buttons;
    }

    // Helper Imgui code to select color scheme
#if 0
    ImGui::ColorEdit3("Window Background", (float*)&color_window_background);
    ImGui::ColorEdit3("Title background", (float*)&color_title_bg);
    ImGui::ColorEdit3("Title background active", (float*)&color_title_fg);

    ImGui::ColorEdit3("Buttons", (float*)&color_buttons);
    ImGui::ColorEdit3("Menu BG", (float*)&color_menu_bg);
    ImGui::ColorEdit3("text", (float*)&color_text);
    ImGui::ColorEdit3("frame background", (float*)&frame_background);
    ImGui::ColorEdit3("selected", (float*)&color_text_selected);
    if ( ImGui::Button("Print out") ) {
        auto print_color = [&](char* label, ImVec4 c) {
            milton_log("%s : %f, %f, %f \n", label, c.x, c.y, c.z);
        };
        print_color("window bg", color_window_background);
        print_color("title bg", color_title_bg);
        print_color("buttons", color_buttons);
        print_color("menu bg", color_menu_bg);
        print_color("text", color_text);
        print_color("selected", frame_background);
        print_color("selected", color_text_selected);
    }
#endif

    ImGui::PushStyleColor(ImGuiCol_WindowBg,        color_window_background); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_PopupBg,         color_window_background); ++color_stack;
    // Every panel's title bar uses the focused colour, so headers look the same whichever has focus.
    ImGui::PushStyleColor(ImGuiCol_TitleBg,         color_title_fg); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive,   color_title_fg); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_TitleBgCollapsed, color_title_fg); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_Text,            color_text); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_MenuBarBg,       color_title_bg); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg,  color_buttons_active); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_FrameBg,      frame_background); ++color_stack;

    ImGui::PushStyleColor(ImGuiCol_SliderGrab,      color_buttons); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,      color_buttons_active); ++color_stack;

    ImGui::PushStyleColor(ImGuiCol_Button,          color_buttons); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,      color_buttons_hovered); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,          color_buttons_active); ++color_stack;

    ImGui::PushStyleColor(ImGuiCol_Header,          color_buttons); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered,   color_buttons_hovered); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_HeaderActive,    color_buttons_active); ++color_stack;

    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab,   color_buttons); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered,      color_buttons_hovered); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive,      color_buttons_active); ++color_stack;

    ImGui::PushStyleColor(ImGuiCol_CheckMark,      color_slider); ++color_stack;


    static b32 show_settings = false;
    b32 reset_gui = false;

    static bool loaded_layout_state = false;
    if ( !loaded_layout_state ) {
        loaded_layout_state = true;
        gui->tool_options_collapsed = prefs->tool_options_collapsed != 0;
        gui->perspective_collapsed = prefs->perspective_collapsed != 0;
        gui->show_perspective = prefs->perspective_visible != 0;
    }
    gui_menu(input, platform, milton, show_settings, &reset_gui);
    if ( reset_gui ) {
        gui->tool_options_collapsed = false;
        gui->perspective_collapsed = false;
    }
    prefs->perspective_visible = gui->show_perspective;

    float ui_scale = milton->gui->scale;

    gui_nearest_highlight(milton, platform);
    gui_perspective_overlay(milton, platform);

    // Rotation gizmo: a circle around the pivot with a red line pointing at true (canvas) up.
    if ( milton->current_mode == MiltonMode::TRANSFORM ) {
        CanvasView* view = milton->view;
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const ImVec2 c = ImVec2((f32)view->screen_size.w * 0.5f, (f32)view->screen_size.h * 0.5f);
        const f32 r = ui_scale * 70;

        v2f direction;
        b32 valid_direction = gui_canvas_up_direction(view, &direction);

        ImDrawList* dl = ImGui::GetOverlayDrawList();
        const ImU32 dark = IM_COL32(0, 0, 0, 200);
        const ImU32 light = IM_COL32(255, 255, 255, 200);
        const ImU32 red = IM_COL32(230, 30, 30, 255);
        dl->AddCircle(c, r, light, 64, ui_scale * 4);
        dl->AddCircle(c, r, dark, 64, ui_scale * 2);
        dl->AddCircleFilled(c, ui_scale * 4, dark, 16);
        if ( valid_direction ) {
            ImVec2 tip = ImVec2(c.x + direction.x * r * 1.3f, c.y + direction.y * r * 1.3f);
            dl->AddLine(c, tip, light, ui_scale * 5);
            dl->AddLine(c, tip, red, ui_scale * 3);
        } else {
            milton_log("Cannot draw rotation indicator: canvas angle is invalid.\n");
        }
        (void)display;
    }

    // Zoom gizmo: an open box at the screen center. Neutral at the start of the drag; shrinks (red dot)
    // as you zoom out, down to a minimum, and grows (green dot) as you zoom in.
    if ( milton->current_mode == MiltonMode::DRAG_ZOOM ) {
        CanvasView* view = milton->view;
        const ImVec2 c = ImVec2((f32)view->screen_size.w * 0.5f, (f32)view->screen_size.h * 0.5f);
        double ratio = (double)milton->drag_zoom->start_size / (double)max((i64)1, (i64)view->scale);
        ratio = clamp(ratio, 0.2, 1000.0);
        const f32 half_w = ui_scale * 70 * (f32)ratio;
        const f32 half_h = ui_scale * 28 * (f32)ratio;
        const f32 th = ui_scale * 3;

        // Colour: red when smaller than neutral, blue when larger, white at neutral.
        f32 t = clamp((f32)(log(ratio) / log(4.0)), -1.0f, 1.0f);
        ImVec4 cf = t < 0 ? ImVec4(1.0f, 1.0f + t * 0.8f, 1.0f + t * 0.8f, 1) : ImVec4(1.0f - t * 0.8f, 1.0f - t * 0.5f, 1.0f, 1);
        if ( t < 0 ) { cf.x = 0.9f; } else if ( t > 0 ) { cf.z = 0.95f; }
        const ImU32 dot = ImGui::ColorConvertFloat4ToU32(cf);
        const ImU32 dark = IM_COL32(0, 0, 0, 200);
        const ImU32 light = IM_COL32(255, 255, 255, 230);

        ImDrawList* dl = ImGui::GetOverlayDrawList();
        ImVec2 tl = ImVec2(c.x - half_w, c.y - half_h);
        ImVec2 tr = ImVec2(c.x + half_w, c.y - half_h);
        ImVec2 bl = ImVec2(c.x - half_w, c.y + half_h);
        ImVec2 br = ImVec2(c.x + half_w, c.y + half_h);
        ImVec2 pts[4] = { tl, bl, br, tr };
        dl->AddPolyline(pts, 4, dark, false, th + ui_scale * 2);
        dl->AddPolyline(pts, 4, light, false, th);
        dl->AddCircleFilled(c, ui_scale * 6, dark, 16);
        dl->AddCircleFilled(c, ui_scale * 4.5f, dot, 16);
    }

    if ( milton->current_mode == MiltonMode::BLUR
         && platform->pointer.x >= 0 && platform->pointer.x < platform->width
         && platform->pointer.y >= 0 && platform->pointer.y < platform->height
         && !platform->imgui_pointer_captured
         && !gui_point_hovers(milton->gui, platform->pointer) ) {
        const char* marker = milton->settings->blur_opacity_smoothing ? "S" : "B";
        const ImFont* font = ImGui::GetFont();
        const f32 font_size = max(ui_scale * 10.0f, ImGui::GetFontSize() * 0.75f);
        const ImVec2 text_size = font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, marker);
        const i64 brush_radius = milton_get_brush_radius(milton);
        const f32 x = (f32)platform->pointer.x - text_size.x * 0.5f;
        const f32 y = min((f32)platform->pointer.y + (f32)brush_radius + ui_scale * 2,
                          (f32)platform->height - text_size.y - ui_scale * 2);
        ImDrawList* dl = ImGui::GetOverlayDrawList();
        const ImVec2 pos = ImVec2(x, y);
        dl->AddText(font, font_size, pos + ImVec2(ui_scale, ui_scale),
                    IM_COL32(0, 0, 0, 90), marker);
        dl->AddText(font, font_size, pos, IM_COL32(255, 255, 255, 120), marker);
    }

    // GUI Windows ----

    b32 should_show_windows = milton->current_mode != MiltonMode::EXPORTING
                                && milton->current_mode != MiltonMode::HISTORY;

    if ( gui->visible && should_show_windows ) {
        // While rotating (Alt held) keep showing the panels of the mode we came from.
        MiltonMode real_mode = milton->current_mode;
        if ( (real_mode == MiltonMode::TRANSFORM || real_mode == MiltonMode::EYEDROPPER
              || real_mode == MiltonMode::DRAG_ZOOM || real_mode == MiltonMode::DRAG_BRUSH_SIZE
              || real_mode == MiltonMode::PEEK_OUT) && milton->n_mode_stack > 0 ) {
            milton->current_mode = milton->mode_stack[milton->n_mode_stack - 1];
        }
        i32 brush_window_height = gui_brush_window(input, platform, milton, prefs, reset_gui);
        {
            // The auto-resizing pane takes its height from the previous frame's contents, so draw
            // again right away instead of waiting for the next input event.
            static MiltonMode shown_mode = MiltonMode::MODE_COUNT;
            static i32 shown_height = -1;
            if ( milton->current_mode != shown_mode || brush_window_height != shown_height ) {
                shown_mode = milton->current_mode;
                shown_height = brush_window_height;
                if ( platform ) { platform->force_next_frame = true; }
            }
        }
        milton->current_mode = real_mode;

        gui_layer_window(input, platform, milton, brush_window_height, prefs, reset_gui);

        if ( gui->show_perspective ) {
            const f32 menu_top = gui->menu_visible ? ImGui::GetFrameHeight() : 0.0f;
            gui_perspective_window(milton, input,
                                   menu_top + ui_scale*12.0f + (f32)brush_window_height, prefs);
        }

        if ( gui->show_flight_path ) {
            gui_flight_path_window(milton);
        }

        if ( gui->show_hotkeys ) {
            ImGui::SetNextWindowSize(ImVec2(ui_scale*420, ui_scale*400), ImGuiSetCond_FirstUseEver);
            bool open = true;
            if ( ImGui::Begin("Hotkeys", &open) ) {
                MiltonSettings* st = milton->settings;
                ImGui::TextWrapped("Type a key to assign it. Clear the field to unbind. Assigning a key that is already in use unbinds the old action.");
                ImGui::Separator();
                ImGui::BeginChild("HotkeyList");

                // Rotate (hold + drag)
                {
                    char buf[2] = { st->rotate_key, 0 };
                    ImGui::PushID("rotate_key");
                    ImGui::PushItemWidth(ui_scale*30);
                    if ( ImGui::InputText("##key", buf, sizeof(buf), ImGuiInputTextFlags_AutoSelectAll) ) {
                        st->rotate_key = hotkey_sanitize_char(buf[0]);
                        hotkey_resolve_rotate_conflicts(milton);
                    }
                    ImGui::PopItemWidth();
                    ImGui::SameLine();
                    ImGui::Text("Rotate canvas (hold + drag)");
                    ImGui::PopID();
                }

                MiltonBindings* bs = &st->bindings;
                for ( int i = Action_FIRST; i < Action_COUNT; ++i ) {
                    if ( i == Action_DRAG_BRUSH_SIZE || i == Action_DRAG_ZOOM || i == Action_TRANSFORM || i == Action_SELECT_COMMIT ) {
                        continue;  // Fixed modifier gestures.
                    }
                    Binding* b = &bs->bindings[i];
                    bool changed = false;
                    ImGui::PushID(i);

                    char buf[2] = {};
                    if ( b->bound_key >= 33 && b->bound_key <= 126 ) { buf[0] = b->bound_key; }

                    ImGui::PushItemWidth(ui_scale*30);
                    if ( ImGui::InputText("##key", buf, sizeof(buf), ImGuiInputTextFlags_AutoSelectAll) ) {
                        char c = hotkey_sanitize_char(buf[0]);
                        b->bound_key = c;
                        if ( c == 0 ) { b->modifiers = Modifier_NONE; }
                        changed = true;
                    }
                    ImGui::PopItemWidth();
                    ImGui::SameLine();
                    changed |= ImGui::CheckboxFlags("Ctrl", (unsigned int*)&b->modifiers, Modifier_CTRL);
                    ImGui::SameLine();
                    changed |= ImGui::CheckboxFlags("Alt", (unsigned int*)&b->modifiers, Modifier_ALT);
                    ImGui::SameLine();
                    changed |= ImGui::CheckboxFlags("Shift", (unsigned int*)&b->modifiers, Modifier_SHIFT);
                    ImGui::SameLine();
                    char label[64];
                    hotkey_label(b, label, sizeof(label));
                    ImGui::Text("%s [%s]", loc((Texts)(TXT_Action_FIRST + i - Action_FIRST)), label);
                    ImGui::PopID();

                    if ( changed ) {
                        if ( b->bound_key == Binding::UNBOUND ) { b->modifiers = Modifier_NONE; }
                        hotkey_resolve_conflicts(milton, (BindableAction)i);
                    }
                }
                ImGui::EndChild();
            } ImGui::End();
            if ( !open ) {
                gui->show_hotkeys = false;
                milton_settings_save(milton->settings);
            }
        }
        // Pen & input settings window. Changes apply live; Save persists them.
        if ( gui->show_pen_settings ) {
            MiltonSettings* s = milton->settings;
            ImGui::SetNextWindowSize(ImVec2(ui_scale*380, ui_scale*300), ImGuiSetCond_FirstUseEver);
            bool open = true;
            if ( ImGui::Begin("Pen & Input Settings", &open) ) {
                ImGui::Text("Pressure");
                ImGui::SliderFloat("Pressure smoothing", &s->pressure_smoothing, 0.05f, 1.0f, "%.2f");
                ImGui::TextWrapped("Lower = smoother, more lag. 1.0 = raw tablet pressure.");
                ImGui::SliderFloat("Minimum pressure", &s->pressure_min, 0.0f, 0.5f, "%.3f");
                ImGui::Text("Pressure response curve");
                gui_pressure_curve_editor(s, ui_scale);
                ImGui::Separator();
                ImGui::Text("Stroke");
                ImGui::SliderFloat("Position smoothing", &s->position_smoothing, 0.05f, 1.0f, "%.2f");
                ImGui::TextWrapped("Applied when brush smoothing is enabled. 1.0 = no smoothing.");
                ImGui::Separator();
                ImGui::Text("Shortcuts");
                ImGui::InputFloat("Brush resize speed (Alt+RMB)", &s->brush_scrub_speed, 0.05f, 0.25f, 2);
                ImGui::InputFloat("Zoom drag speed (Ctrl+Space+LMB)", &s->zoom_drag_speed, 0.001f, 0.005f, 4);
                ImGui::Separator();
                ImGui::Text("Brush");
                ImGui::SliderFloat("Minimum hardness (%)", &s->hardness_min_percent, 0.0f, 95.0f, "%.0f");
                ImGui::TextWrapped("The brush panel hardness slider spans this value (shown as 0%) to 100%.");
                s->pressure_smoothing = clamp(s->pressure_smoothing, 0.05f, 1.0f);
                s->pressure_min = clamp(s->pressure_min, 0.0f, 0.5f);
                s->position_smoothing = clamp(s->position_smoothing, 0.05f, 1.0f);
                s->brush_scrub_speed = clamp(s->brush_scrub_speed, 0.05f, 5.0f);
                s->zoom_drag_speed = clamp(s->zoom_drag_speed, 0.0005f, 0.05f);
                ImGui::Separator();
                if ( ImGui::Button("Save") ) {
                    milton_settings_save(s);
                }
                ImGui::SameLine();
                if ( ImGui::Button("Reset to defaults") ) {
                    MiltonSettings defaults = {};
                    settings_init(&defaults);
                    s->pressure_smoothing = defaults.pressure_smoothing;
                    s->pressure_min = defaults.pressure_min;
                    pressure_curve_reset(s);
                    s->position_smoothing = defaults.position_smoothing;
                    s->brush_scrub_speed = defaults.brush_scrub_speed;
                    s->zoom_drag_speed = defaults.zoom_drag_speed;
                    s->hardness_min_percent = defaults.hardness_min_percent;
                }
            } ImGui::End();
            if ( !open ) {
                gui->show_pen_settings = false;
                milton_settings_save(s);
            }
        }

        // Settings window
        if ( show_settings ) {
            ImGui::SetNextWindowSize(ImVec2(ui_scale*400, ui_scale*400),
                                     ImGuiSetCond_FirstUseEver);
            if ( ImGui::Begin(loc(TXT_settings)) ) {
                if (ImGui::Button(loc(TXT_ok))) {
                    milton_settings_save(milton->settings);
                    show_settings = false;
                }
                
                ImGui::SameLine();
                if (ImGui::Button(loc(TXT_cancel))) {
                    show_settings = false;
                    *milton->settings = *gui->original_settings;
                    milton->flight_video->ffmpeg_verified = false;
                    milton->flight_video->ffmpeg_version[0] = 0;
                }
                
                ImGui::Separator();
                ImGui::BeginChild("ScrollRegion");

                {
                    bool dark = !milton->settings->light_theme;
                    if ( ImGui::Checkbox("Dark mode", &dark) ) {
                        milton->settings->light_theme = dark ? 0 : 1;
                    }
                    bool rotates = milton->settings->picker_triangle_rotates != 0;
                    if ( ImGui::Checkbox("Rotate color triangle with hue", &rotates) ) {
                        milton->settings->picker_triangle_rotates = rotates ? 1 : 0;
                    }
                    const char* scrub_items[] = { "Alt + RMB hover scrub", "Ctrl + Alt + LMB / pen tip drag", "Both" };
                    int scrub = milton->settings->brush_scrub_trigger;
                    if ( scrub < 0 || scrub > 2 ) { scrub = 2; }
                    if ( ImGui::Combo("Brush size scrub", &scrub, scrub_items, 3) ) {
                        milton->settings->brush_scrub_trigger = (u8)scrub;
                    }
                    bool by_distance = milton->settings->brush_resize_by_distance != 0;
                    if ( ImGui::Checkbox("Ctrl + Alt resize by drag distance", &by_distance) ) {
                        milton->settings->brush_resize_by_distance = by_distance ? 1 : 0;
                    }
                    if ( ImGui::IsItemHovered() ) {
                        ImGui::SetTooltip("Like Paint Tool SAI: the brush becomes as wide on screen as the distance\n"
                                          "dragged from where the resize started. Off: drag sideways to grow or shrink.");
                    }
                    bool show_stats = milton->settings->show_perf_stats != 0;
                    if ( ImGui::Checkbox("Show performance stats", &show_stats) ) {
                        milton->settings->show_perf_stats = show_stats ? 1 : 0;
                    }
                    float gradient_opacity =
                        (1.0f - clamp(milton->settings->perspective_gradient_transparency,
                                      0.0f, 1.0f)) * 100.0f;
                    if ( ImGui::SliderFloat("Perspective gradient opacity",
                                            &gradient_opacity, 0.0f, 100.0f, "%.0f%%") ) {
                        milton->settings->perspective_gradient_transparency =
                            1.0f - gradient_opacity / 100.0f;
                    }
                    if ( ImGui::IsItemHovered() ) {
                        ImGui::SetTooltip("0%% is fully transparent; 100%% is fully opaque.");
                    }
                    {
                        bool vs = milton->settings->vsync_off == 0;
                        if ( ImGui::Checkbox("VSync", &vs) ) { milton->settings->vsync_off = vs ? 0 : 1; }
                        if ( !vs && milton->settings->max_fps == 0 ) { ImGui::TextDisabled("VSync off: the refresh-rate cap still applies."); }
                    }
                    {
                        int fps = milton->settings->max_fps;
                        if ( ImGui::SliderInt("Max FPS (0 = refresh rate)", &fps, 0, 240) ) {
                            if ( fps > 0 && fps < 20 ) { fps = 20; }
                            milton->settings->max_fps = (u8)fps;
                        }
                    }
                    {
                        int mb = clamp(milton->settings->navigation_cache_mb, 64, 2048);
                        if ( ImGui::SliderInt("Navigation cache", &mb, 64, 2048, "%d MiB") ) {
                            milton->settings->navigation_cache_mb = mb;
                        }
                        if ( ImGui::IsItemHovered() ) {
                            ImGui::SetTooltip("VRAM target for previously rendered navigation previews.\n"
                                              "Allocated on demand; rendering buffers and tile caches are additional.\n"
                                              "Higher values retain more visited canvas regions.");
                        }
                    }
                    bool auto_clean = milton->settings->auto_cleanup_erased != 0;
                    if ( ImGui::Checkbox("Auto-remove fully erased strokes", &auto_clean) ) {
                        milton->settings->auto_cleanup_erased = auto_clean ? 1 : 0;
                    }
                    if ( ImGui::Button("Clean up erased strokes (current layer)") ) {
                        selection_command(milton, SelCmd_CLEANUP);
                    }
                    ImGui::Separator();
                }

                ImGui::Text(loc(TXT_default_background_color));

                v3f* bg = &milton->settings->background_color;
                if (ImGui::ColorEdit3(loc(TXT_color), bg->d)) {
                    // TODO: Let milton know that we need to save the settings
                }

                if ( ImGui::Button(loc(TXT_set_current_background_color_as_default)) ) {
                    milton->settings->background_color = milton->view->background_color;
                }

                const float peek_range = 20;
                int peek_out_percent = 100 * (milton->settings->peek_out_increment / peek_range);
                if (ImGui::SliderInt(loc(TXT_peek_out_increment_percent), &peek_out_percent, 0, 100)) {
                    milton->settings->peek_out_increment = (peek_out_percent / 100.0f) * peek_range;
                }

                {
                    float* level = &milton->settings->default_zoom_level;
                    ImGui::InputFloat("Default zoom level", level, 0.1f, 1.0f, 2);
                    *level = clamp(*level, 0.01f, 60.0f);
                    if ( ImGui::IsItemHovered() ) {
                        ImGui::SetTooltip("Zoom level used by new documents and Reset Zoom.");
                    }
                    if ( ImGui::Button("Set current zoom as default") ) {
                        *level = clamp((float)milton_zoom_level(milton, milton->view->scale), 0.01f, 60.0f);
                    }
                }

                ImGui::Separator();
                ImGui::Text("Video export");
                ImGui::PushItemWidth(ImGui::GetContentRegionAvailWidth());
                if ( ImGui::InputText("FFmpeg executable", milton->settings->ffmpeg_path,
                                      sizeof(milton->settings->ffmpeg_path)) ) {
                    milton->flight_video->ffmpeg_verified = false;
                    milton->flight_video->ffmpeg_version[0] = 0;
                }
                ImGui::PopItemWidth();
                if ( ImGui::Button("Verify FFmpeg") ) {
                    milton->flight_video->ffmpeg_verified = platform_ffmpeg_verify(
                        milton->settings->ffmpeg_path,
                        milton->flight_video->ffmpeg_version,
                        sizeof(milton->flight_video->ffmpeg_version));
                    if ( milton->flight_video->ffmpeg_verified ) {
                        milton->flight_video->resolution = FlightVideoResolution_1080P;
                        milton->flight_video->fps_index = 1;
                        milton->flight_video->quality_index = 1;
                    }
                }
                ImGui::SameLine();
                if ( milton->flight_video->ffmpeg_verified ) {
                    ImGui::TextDisabled("%s", milton->flight_video->ffmpeg_version);
                } else if ( milton->settings->ffmpeg_path[0] ) {
                    ImGui::TextDisabled("Not verified");
                } else {
                    ImGui::TextDisabled("Optional: enables MP4 and WebM export");
                }
                ImGui::Separator();

                MiltonBindings* bs = &milton->settings->bindings;

                for (sz i = Action_FIRST; i < Action_COUNT; ++i ) {
                    Binding* b = bs->bindings + i;

                    char control_lbl[64] = {};
                    snprintf(control_lbl, array_count(control_lbl), "control##%d", (int)i);

                    char alt_lbl[64] = {};
                    snprintf(alt_lbl, array_count(alt_lbl), "alt##%d", (int)i);

                    char win_lbl[64] = {};
                    snprintf(win_lbl, array_count(win_lbl), "win##%d", (int)i);


                    ImGui::CheckboxFlags(control_lbl, (unsigned int*)&b->modifiers, Modifier_CTRL);
                    ImGui::SameLine();
                    ImGui::CheckboxFlags(alt_lbl, (unsigned int*)&b->modifiers, Modifier_ALT);
                    ImGui::SameLine();
                    ImGui::CheckboxFlags(win_lbl, (unsigned int*)&b->modifiers, Modifier_WIN);
                    ImGui::SameLine();

                    ImGui::PushItemWidth(60);
                    // mlt_assert(TXT_Action_FIRST + (int)i < TXT_Count);
                    char* action_str = (char*)loc((Texts)(TXT_Action_FIRST + (int)i - Action_FIRST));
                    if (ImGui::InputText(action_str,
                                         (char*)gui->scratch_binding_key[i],
                                         sizeof(gui->scratch_binding_key[i]),
                                         ImGuiInputTextFlags_AllowTabInput)) {
                        b->bound_key = gui->scratch_binding_key[i][0];
                    }
                    ImGui::PopItemWidth();
                }

                ImGui::EndChild();
            } ImGui::End();
        }

        // History window
        if ( milton->current_mode == MiltonMode::HISTORY ) {
            {
                Rect pb = picker_get_bounds(&gui->picker);
                auto width = 20 + pb.right - pb.left;
                ImGui::SetNextWindowPos(ImVec2(width, 30), ImGuiSetCond_FirstUseEver);
            }
            ImGui::SetNextWindowSize(ImVec2(ui_scale*500, ui_scale*100), ImGuiSetCond_FirstUseEver);
            if ( ImGui::Begin("History Slider") ) {
                ImGui::SliderInt("History", &gui->history, 0,
                                 layer::count_strokes(milton->canvas->root_layer));
            } ImGui::End();

        }
    } // Windows

    // Note: The export window is drawn regardless of gui visibility.
    if ( milton->current_mode == MiltonMode::EXPORTING ) {
        bool opened = true;
        b32 reset = false;

        ImGui::SetNextWindowPos(ImVec2(100, 30), ImGuiSetCond_FirstUseEver);
        ImGui::SetNextWindowSize({ui_scale*350, ui_scale*235}, ImGuiSetCond_FirstUseEver);  // We don't want to set it *every* time, the user might have preferences

        // Export window
        if ( ImGui::Begin(loc(TXT_export_DOTS), &opened, ImGuiWindowFlags_NoCollapse) ) {
            ImGui::Text(loc(TXT_MSG_click_and_drag_instruction));

            Exporter* exporter = &milton->gui->exporter;
            if ( exporter->state == ExporterState_SELECTED ) {
                i32 x = min( exporter->needle.x, exporter->pivot.x );
                i32 y = min( exporter->needle.y, exporter->pivot.y );
                int raster_w = MLT_ABS(exporter->needle.x - exporter->pivot.x);
                int raster_h = MLT_ABS(exporter->needle.y - exporter->pivot.y);

                ImGui::Text("%s: %dx%d\n",
                            loc(TXT_current_selection),
                            raster_w, raster_h);
                if (ImGui::InputInt(loc(TXT_scale_up), &exporter->scale, 1, /*step_fast=*/2)) {}
                if ( exporter->scale <= 0 ) {
                    exporter->scale = 1;
                }
                float viewport_limits[2] = {};
                gpu_get_viewport_limits(milton->renderer, viewport_limits);

                while ( exporter->scale*raster_w > viewport_limits[0]
                        || exporter->scale*raster_h > viewport_limits[1] ) {
                    --exporter->scale;
                }
                i32 max_scale = milton->view->scale / 2;
                if ( exporter->scale > max_scale) {
                    exporter->scale = max_scale;
                }
                ImGui::Text("%s: %dx%d\n", loc(TXT_final_image_resolution), raster_w*exporter->scale, raster_h*exporter->scale);

                ImGui::Text(loc(TXT_background_COLON));
                static int radio_v = 0;
                ImGui::RadioButton(loc(TXT_background_color), &radio_v, 0);
                ImGui::RadioButton(loc(TXT_transparent_background), &radio_v, 1);
                bool transparent_background = radio_v == 1;

                if ( ImGui::Button(loc(TXT_export_selection_to_image_DOTS)) ) {
                    // Render to buffer
                    int bpp = 4;  // bytes per pixel
                    i32 w = raster_w * exporter->scale;
                    i32 h = raster_h * exporter->scale;
                    size_t size = (size_t)w * h * bpp;
                    u8* buffer = (u8*)mlt_calloc(1, size, "Bitmap");
                    if ( buffer ) {
                        if ( gpu_render_to_buffer(milton, buffer, exporter->scale,
                                                  x,y, raster_w, raster_h, transparent_background ? 0.0f : 1.0f) ) {
                            opened = false;
                            PATH_CHAR* fname = platform_save_dialog(FileKind_IMAGE);
                            if ( fname ) {
                                milton_save_buffer_to_file(fname, buffer, w, h);
                            }
                        } else {
                            platform_dialog("Cannot export this selection: invalid dimensions or canvas coordinate limit.", "Export error");
                        }
                        mlt_free (buffer, "Bitmap");
                    } else {
                        platform_dialog(loc(TXT_MSG_memerr_did_not_write), loc(TXT_error));
                    }
                }
            }
        }

        if ( ImGui::Button(loc(TXT_cancel)) ) {
            reset = true;
            milton_leave_mode(milton);
        }
        ImGui::End(); // Export...
        if ( !opened ) {
            reset = true;
            milton_leave_mode(milton);
        }
        if ( reset ) {
            exporter_init(&milton->gui->exporter);
        }
    } // exporting
    gui_commit_background_picker(input, milton);

#if MILTON_ENABLE_PROFILING
    ImGui::SetNextWindowPos(ImVec2(ui_scale*300, ui_scale*205), ImGuiSetCond_FirstUseEver);
    ImGui::SetNextWindowSize({ui_scale*350, ui_scale*285}, ImGuiSetCond_FirstUseEver);  // We don't want to set it *every* time, the user might have preferences
    if ( milton->viz_window_visible ) {
        bool opened = true;
        if ( ImGui::Begin("Debug Data ([BACKQUOTE] to toggle)", &opened, ImGuiWindowFlags_NoCollapse) ) {
            float graph_height = 20;
            char msg[512] = {};

            float poll     = perf_count_to_sec(milton->graph_frame.polling) * 1000.0f;
            float update   = perf_count_to_sec(milton->graph_frame.update) * 1000.0f;
            float clipping = perf_count_to_sec(milton->graph_frame.clipping) * 1000.0f;
            float raster   = perf_count_to_sec(milton->graph_frame.raster) * 1000.0f;
            float GL       = perf_count_to_sec(milton->graph_frame.GL) * 1000.0f;
            float system   = perf_count_to_sec(milton->graph_frame.system) * 1000.0f;

            float sum = poll + update + raster + GL + system;

            snprintf(msg, array_count(msg),
                     "Input Polling %f ms\n",
                     poll);
            ImGui::Text(msg);

            snprintf(msg, array_count(msg),
                     "Milton Update %f ms\n",
                     update);
            ImGui::Text(msg);

            snprintf(msg, array_count(msg),
                     "Clipping & Update %f ms\n",
                     clipping);
            ImGui::Text(msg);

            snprintf(msg, array_count(msg),
                     "OpenGL commands %f ms\n",
                     GL);
            ImGui::Text(msg);

            snprintf(msg, array_count(msg),
                     "System %f ms \n",
                     system);
            ImGui::Text(msg);

            snprintf(msg, array_count(msg),
                     "Number of strokes in GPU memory: %d\n",
                     gpu_get_num_clipped_strokes(milton->canvas->root_layer));
            ImGui::Text(msg);

            float hist[] = { poll, update, raster, GL, system };
            ImGui::PlotHistogram("Graph",
                            (const float*)hist, array_count(hist));

            {
                static const int window_size = 100;
                static float moving_window[window_size] = {};
                static int window_i = 0;

                moving_window[window_i++] = sum;
                window_i %= window_size;

                float mavg = 0.0f;
                for ( int i =0; i < window_size; ++i ) {
                    mavg += moving_window[i];
                }
                mavg /= window_size;

                snprintf(msg, array_count(msg),
                         "Total %f ms (%f ms m. avg)\n",
                         sum,
                         mavg);

            }
            ImGui::Text(msg);

            ImGui::Dummy({0,30});

            i64 stroke_count = layer::count_strokes(milton->canvas->root_layer);

            auto* view = milton->view;
            i64 screen_height = (i64)view->screen_size.h * view->scale;
            i64 screen_width = (i64)view->screen_size.w * view->scale;

            if ( screen_height>0 && screen_width>0 ) {
                v2l pan = view->pan_center;

                i64 radius = ((i64)((1ull)<<63ull)-1);

                {
                    if ( pan.y > 0 ) {
                        i64 n_screens_below = ((i64)(radius) - (i64)pan.y)/(i64)screen_height;
                        snprintf(msg, array_count(msg),
                                 "Screens below: %I64d\n", n_screens_below);
                        ImGui::Text(msg);
                    } else {
                        i64 n_screens_above = ((i64)(radius) + (i64)pan.y)/(i64)screen_height;
                        snprintf(msg, array_count(msg),
                                 "Screens above: %I64d\n", n_screens_above);
                        ImGui::Text(msg);
                    }
                }
                {
                    if ( pan.x > 0 ) {
                        i64 n_screens_right = ((i64)(radius) - (i64)pan.x)/(i64)screen_width;
                        snprintf(msg, array_count(msg),
                                 "Screens to the right: %I64d\n", n_screens_right);
                        ImGui::Text(msg);
                    } else {
                        i64 n_screens_left = ((i64)(radius) + (i64)pan.x)/(i64)screen_width;
                        snprintf(msg, array_count(msg),
                                 "Screens to the left: %I64d\n", n_screens_left);
                        ImGui::Text(msg);
                    }
                }
            }
            snprintf(msg, array_count(msg),
                     "Scale: %lld", view->scale);
            ImGui::Text(msg);

            // Average stroke size.
            i64 avg = 0;
            {
                for ( Layer* l = milton->canvas->root_layer;
                      l != NULL;
                      l = l->next ) {
                    for ( i64 i = 0; i < l->strokes.count; ++i ) {
                        Stroke* s = get(&l->strokes, i);
                        avg += s->num_points;
                    }
                }
                if ( stroke_count > 0 ) {
                    avg /= stroke_count;
                }
            }
            snprintf(msg, array_count(msg),
                     "Average stroke size: %" PRIi64, avg);
            ImGui::Text(msg);

        } ImGui::End();
    } // profiling
#endif
    ImGui::PopStyleColor(color_stack);
}

static Rect
color_button_as_rect(const ColorButton* button)
{
    Rect rect = {};
    rect.left = button->x;
    rect.right = button->x + button->w;
    rect.top = button->y;
    rect.bottom = button->y + button->h;
    return rect;
}

static void
picker_update_points(ColorPicker* picker, float angle)
{
    picker->data.hsv.h = radians_to_degrees(angle);
    if ( picker->fixed_triangle ) { angle = 0; }
    // Update the triangle
    float radius = 0.9f * (picker->wheel_radius - picker->wheel_half_width);
    v2f center = v2l_to_v2f(VEC2L(picker->center));
    {
        v2f point = polar_to_cartesian(-angle, radius);
        point = point + center;
        picker->data.c = point;
    }
    {
        v2f point = polar_to_cartesian(-angle + 2 * kPi / 3.0f, radius);
        point = point + center;
        picker->data.b = point;
    }
    {
        v2f point = polar_to_cartesian(-angle + 4 * kPi / 3.0f, radius);
        point = point + center;
        picker->data.a = point;
    }
}


void
picker_set_fixed_triangle(ColorPicker* picker, int fixed)
{
    if ( picker->fixed_triangle != fixed ) {
        picker->fixed_triangle = fixed;
        picker_update_points(picker, picker->data.hsv.h * kPi / 180.0f);
    }
}

static void
picker_update_wheel(ColorPicker* picker, v2f polar_point)
{
    float angle = picker_wheel_get_angle(picker, polar_point);
    picker_update_points(picker, angle);
}

static b32
picker_hits_triangle(ColorPicker* picker, v2f fpoint)
{
    b32 result = is_inside_triangle(fpoint, picker->data.a, picker->data.b, picker->data.c);
    return result;
}

static void
picker_deactivate(ColorPicker* picker)
{
    picker->flags = ColorPickerFlags_NOTHING;
}

static Rect
picker_color_buttons_bounds(const ColorPicker* picker)
{
    Rect bounds = {};
    bounds.right = INT_MIN;
    bounds.left = INT_MAX;
    bounds.top = INT_MAX;
    bounds.bottom = INT_MIN;
    const ColorButton* button = picker->color_buttons;
    while ( button ) {
        bounds = rect_union(bounds, color_button_as_rect(button));
        button = button->next;
    }
    return bounds;
}

b32
gui_picker_shown(MiltonGui* gui)
{
    return gui->visible && !gui->picker_collapsed;
}

b32
gui_point_hovers(MiltonGui* gui, v2i point)
{
    if ( gui->hud_visible ) { return true; }  // The HUD takes all pointer input while it is up.
    return gui_picker_shown(gui) && is_inside_rect(get_bounds_for_picker_and_colors(&gui->picker), point);
}

void
gui_hud_picker_open(MiltonGui* gui, v2i point, v2i screen_size)
{
    i32 r = min((i32)(gui->scale * 110), min(screen_size.w, screen_size.h) / 2);
    if ( r < 8 ) { return; }
    ColorPicker* hud = &gui->hud;
    hud->bounds_radius_px = r;
    hud->wheel_half_width = r * 0.15f;
    hud->wheel_radius = r - r*0.0625f - hud->wheel_half_width;
    // Always centred on the cursor; near an edge the off-screen part is simply clipped.
    hud->center = point;
    hud->bounds = Rect{};
    hud->bounds.left = hud->center.x - r;
    hud->bounds.right = hud->center.x + r;
    hud->bounds.top = hud->center.y - r;
    hud->bounds.bottom = hud->center.y + r;
    hud->panel_left = hud->panel_right = 0;
    hud->color_buttons = NULL;
    hud->flags = ColorPickerFlags_NOTHING;
    hud->fixed_triangle = gui->picker.fixed_triangle;
    hud->data.hsv = gui->picker.data.hsv;
    picker_update_points(hud, hud->data.hsv.h * kPi / 180.0f);
    gui->hud_visible = true;
}

void
gui_hud_picker_close(MiltonGui* gui)
{
    gui->hud_visible = false;
    gui->hud.flags = ColorPickerFlags_NOTHING;
}

void
gui_picker_from_rgb(ColorPicker* picker, v3f rgb)
{
    v3f hsv = rgb_to_hsv(rgb);
    picker->data.hsv = hsv;
    float angle = hsv.h * 2*kPi;
    picker_update_points(picker, angle);
}

static void
update_button_bounds(ColorPicker* picker, f32 ui_scale)
{
    const bool has_panel = picker->panel_right > picker->panel_left;
    const i32 left = has_panel ? picker->panel_left : picker->bounds.left;
    i32 width = (has_panel ? picker->panel_right : picker->bounds.right) - left;
    i32 spacing = clamp((i32)(2 * ui_scale), 0, width / (2 * PICKER_HISTORY_COUNT));
    i32 button_size = (width - (PICKER_HISTORY_COUNT - 1) * spacing) / PICKER_HISTORY_COUNT;
    i32 row_width = PICKER_HISTORY_COUNT * button_size + (PICKER_HISTORY_COUNT - 1) * spacing;
    i32 current_x = left + (width - row_width) / 2;

    for ( ColorButton* cur_button = picker->color_buttons;
          cur_button != NULL;
          cur_button = cur_button->next ) {
        cur_button->x = current_x;
        cur_button->y = picker->bounds.bottom + picker->controls_height + spacing;
        cur_button->w = button_size;
        cur_button->h = button_size;

        current_x += spacing + button_size;
    }
}

static b32
picker_hit_history_buttons(ColorPicker* picker, f32 ui_scale, v2i point)
{
    b32 hits = false;
    ColorButton* first = picker->color_buttons;
    ColorButton* button = first;
    ColorButton* prev = NULL;
    while ( button ) {
        if ( button->rgba.a != 0 &&
             is_inside_rect(color_button_as_rect(button), point) ) {
            hits = true;

            gui_picker_from_rgb(picker, button->rgba.rgb);

            if ( prev ) {
                prev->next = button->next;
            }
            if ( button != picker->color_buttons ) {
                button->next = picker->color_buttons;
            }
            picker->color_buttons = button;

            update_button_bounds(picker, ui_scale);
            break;
        }
        prev = button;
        button = button->next;
    }
    return hits;
}

static ColorPickResult
picker_update(ColorPicker* picker, v2i point)
{
    ColorPickResult result = ColorPickResult_NOTHING;
    v2f fpoint = v2i_to_v2f(point);
    if ( picker->flags == ColorPickerFlags_NOTHING ) {
        if ( picker_hits_wheel(picker, fpoint) ) {
            picker->flags |= ColorPickerFlags_WHEEL_ACTIVE;
        }
        else if ( picker_hits_triangle(picker, fpoint) ) {
            picker->flags |= ColorPickerFlags_TRIANGLE_ACTIVE;
        }
    }
    if (( picker->flags & ColorPickerFlags_WHEEL_ACTIVE )) {
        if (!(picker->flags & ColorPickerFlags_TRIANGLE_ACTIVE))
        {
            picker_update_wheel(picker, fpoint);
            result = ColorPickResult_CHANGE_COLOR;
        }
    }
    if (( picker->flags & ColorPickerFlags_TRIANGLE_ACTIVE )) {
        PickerData& d = picker->data;  // Just shortening the identifier.

        // We don't want the chooser to "stick" if it goes outside the triangle
        // (i.e. picking black should be easy)
        f32 abp = orientation(d.a, d.b, fpoint);
        f32 bcp = orientation(d.b, d.c, fpoint);
        f32 cap = orientation(d.c, d.a, fpoint);
        int insideness = (abp < 0.0f) + (bcp < 0.0f) + (cap < 0.0f);

        // inside the triangle
        if ( insideness == 3 ) {
            float inv_area = 1.0f / orientation(d.a, d.b, d.c);
            d.hsv.v = 1.0f - (cap * inv_area);

            d.hsv.s = abp * inv_area / d.hsv.v;
            d.hsv.s = abp  / (orientation(d.a, d.b, d.c) - cap);
            d.hsv.s = 1 - (bcp * inv_area) / d.hsv.v;
        }
        // near a corner
        else if ( insideness < 2 ) {
            if (abp < 0.0f) {
                d.hsv.s = 1.0f;
                d.hsv.v = 1.0f;
            }
            else if (bcp < 0.0f) {
                d.hsv.s = 0.0f;
                d.hsv.v = 1.0f;
            }
            else {
                d.hsv.s = 0.5f;
                d.hsv.v = 0.0f;
            }
        }
        // near an edge
        else {
#define GET_T(A, B, C)                            \
    v2f perp = perpendicular(fpoint - C); \
    f32 t = DOT(C - A, perp) / DOT(B - A, perp);
            if (abp >= 0.0f) {
                GET_T(d.b, d.a, d.c)
                d.hsv.s = 0.0f;
                d.hsv.v = t;
            }
            else if (bcp >= 0.0f) {
                GET_T(d.b, d.c, d.a)
                d.hsv.s = 1.0f;
                d.hsv.v = t;
            }
            else {
                GET_T(d.a, d.c, d.b)
                d.hsv.s = t;
                d.hsv.v = 1.0f;
            }
        }
#undef GET_T
        result = ColorPickResult_CHANGE_COLOR;
    }

    return result;
}


b32
picker_hits_wheel(ColorPicker* picker, v2f point)
{
    v2f center = v2i_to_v2f(picker->center);
    v2f arrow = point - center;
    float dist = magnitude(arrow);

    b32 hits = (dist <= picker->wheel_radius + picker->wheel_half_width ) &&
               (dist >= picker->wheel_radius - picker->wheel_half_width );

    return hits;
}

b32
picker_hits_canvas_swatch(ColorPicker* picker, v2f point)
{
    // Matches the swatch drawn at (-0.80, 0.80), radius 0.17, in picker.f.glsl.
    float r = (float)picker->bounds_radius_px;
    v2f center = v2i_to_v2f(picker->center) + v2f{ -0.80f * r, 0.80f * r };
    return magnitude(point - center) <= 0.17f * r;
}

float
picker_wheel_get_angle(ColorPicker* picker, v2f point)
{
    v2f direction = point - v2i_to_v2f(picker->center);
    f32 angle = atan2f(direction.y, -direction.x) + kPi;
    return angle;
}

void
picker_init(ColorPicker* picker)
{
    v2f fpoint = {
        (f32)picker->center.x + (int)(picker->wheel_radius),
        (f32)picker->center.y
    };
    picker_update_wheel(picker, fpoint);
    picker->data.hsv = v3f{ 0, 1, 0 };
}

Rect
picker_get_bounds(ColorPicker* picker)
{
    Rect picker_rect;
    {
        picker_rect.left   = picker->center.x - picker->bounds_radius_px;
        picker_rect.right  = picker->center.x + picker->bounds_radius_px;
        picker_rect.bottom = picker->center.y + picker->bounds_radius_px;
        picker_rect.top    = picker->center.y - picker->bounds_radius_px;
    }
    mlt_assert (picker_rect.left >= 0);
    mlt_assert (picker_rect.top >= 0);

    return picker_rect;
}

void
exporter_init(Exporter* exporter)
{
    *exporter = Exporter{};
    exporter->scale = 1;
}

b32
exporter_input(Exporter* exporter, MiltonInput const* input)
{
    b32 changed = false;
    if ( input->input_count > 0 ) {
        changed = true;
        v2i point = VEC2I(input->points[input->input_count - 1]);
        if ( exporter->state == ExporterState_EMPTY ||
             exporter->state == ExporterState_SELECTED ) {
            exporter->pivot = point;
            exporter->needle = point;
            exporter->state = ExporterState_GROWING_RECT;
        }
        else if ( exporter->state == ExporterState_GROWING_RECT ) {
            exporter->needle = point;
        }
    }
    if ( (input->flags & MiltonInputFlags_END_STROKE) && exporter->state != ExporterState_EMPTY ) {
        exporter->state = ExporterState_SELECTED;
        changed = true;
    }
    return changed;
}

void
gui_imgui_set_ungrabbed(MiltonGui* gui)
{
    gui->flags &= ~MiltonGuiFlags_SHOWING_PREVIEW;
}

Rect
get_bounds_for_picker_and_colors(ColorPicker* picker)
{
    Rect result = rect_union(picker_get_bounds(picker), picker_color_buttons_bounds(picker));
    if ( picker->panel_right > picker->panel_left ) {
        result.left = min(result.left, picker->panel_left);
        result.right = max(result.right, picker->panel_right);
    }
    return result;
}

static b32
picker_is_active(ColorPicker* picker)
{
    b32 active = (picker->flags & ColorPickerFlags_TRIANGLE_ACTIVE) ||
            (picker->flags & ColorPickerFlags_WHEEL_ACTIVE);
    return active;
}

v3f
picker_hsv_from_point(ColorPicker* picker, v2f point)
{
    float area = orientation(picker->data.a, picker->data.b, picker->data.c);
    v3f hsv = {};
    if ( area != 0 ) {
        float inv_area = 1.0f / area;
        float v = 1 - (orientation(point, picker->data.c, picker->data.a) * inv_area);
        float s = orientation(picker->data.b, point, picker->data.a) * inv_area / v;

        hsv = v3f
        {
            picker->data.hsv.h,
            s,
            v,
        };
    }
    return hsv;
}

v3f
gui_get_picker_rgb(MiltonGui* gui)
{
    v3f rgb = hsv_to_rgb(gui->picker.data.hsv);
    return rgb;
}

// Returns true if the Picker consumed input. False if the GUI wasn't affected
b32
gui_consume_input(MiltonGui* gui, MiltonInput const* input)
{
    b32 accepts = false;
    v2i point = VEC2I(input->points[0]);
    if ( gui->hud_visible || gui->hud_owns_input ) {
        gui->hud_owns_input = true;
        gui->owns_user_input = true;
        if ( gui->hud_visible && input->input_count > 0
             && picker_update(&gui->hud, VEC2I(input->points[input->input_count - 1])) == ColorPickResult_CHANGE_COLOR ) {
            gui->picker.data.hsv = gui->hud.data.hsv;
            picker_update_points(&gui->picker, gui->picker.data.hsv.h * kPi / 180.0f);
        }
        return true;
    }
    if ( gui_picker_shown(gui) ) {
        accepts = gui_point_hovers(gui, point);
        if ( !picker_is_active(&gui->picker) &&
             !gui->did_hit_button &&
             picker_hits_canvas_swatch(&gui->picker, v2i_to_v2f(point)) ) {
            accepts = true;
            gui->did_hit_button = true;
            gui->owns_user_input = true;
        }
        if ( !picker_is_active(&gui->picker) &&
             !gui->did_hit_button &&
             picker_hit_history_buttons(&gui->picker, gui->scale, point) ) {
            accepts = true;
            gui->did_hit_button = true;
            gui->owns_user_input = true;
        }
        if ( accepts ) {
            gui->owns_user_input = true;
            picker_update(&gui->picker, point);
        }
    }
    return accepts;
}

b32
gui_background_picker_press(MiltonGui* gui, v2i point, b32 can_open)
{
    // Runs at event time: a quick click's points can be dropped before gui_consume_input sees them.
    ImGuiContext& g = *GImGui;
    if ( !gui || gui->hud_visible || !gui_picker_shown(gui) || !gui_point_hovers(gui, point) ) { return false; }
    if ( g.OpenPopupStack.Size > 0 ) {
        // ImGui would otherwise spend the whole press closing the popup.
        const ImGuiPopupRef& top = g.OpenPopupStack.back();
        if ( top.PopupId != gui->background_picker_popup_id ) { return false; }
        if ( top.Window && top.Window->Rect().Contains(ImVec2((f32)point.x, (f32)point.y)) ) { return false; }
        ImGui::ClosePopupToLevel(g.OpenPopupStack.Size - 1, false);
        return true;
    }
    if ( can_open && !picker_is_active(&gui->picker)
         && picker_hits_canvas_swatch(&gui->picker, v2i_to_v2f(point)) ) {
        gui->background_picker_requested = true;
    }
    return false;
}

void
gui_toggle_menu_visibility(MiltonGui* gui)
{
    gui->menu_visible = !gui->menu_visible;
}

void
gui_toggle_help(MiltonGui* gui)
{
    gui->show_help_widget = !gui->show_help_widget;
}

void
gui_init(Arena* root_arena, MiltonGui* gui, f32 ui_scale)
{
    gui->scale = ui_scale;
    gui->perspective_dragging = -1;
    gui->perspective_dragging_fixture = false;
    gui->pending_background_color = {};
    gui->background_picker_source = BackgroundPickerSource_NONE;
    gui->background_picker_active = false;
    gui->panel_width = ui_scale*240;
    gui->picker_size = 0;
    gui->bookmarks_height = 0;
    gui->panel_screen_w = (i32)gui->panel_width;
    gui->picker.data.hsv = v3f{ 0.0f, 1.0f, 0.7f };
    // The pixels buffer is not used for rendering. Size it for the largest panel.
    i32 max_radius = (i32)(ui_scale*GUI_PANEL_MAX_WIDTH/2);
    gui->picker.pixels = arena_alloc_array(root_arena, (4 * max_radius * max_radius), u32);
    gui->visible = true;
    gui->picker.color_buttons = arena_alloc_elem(root_arena, ColorButton);
    gui->original_settings = arena_alloc_elem(root_arena, MiltonSettings);

    auto* cur_button = gui->picker.color_buttons;
    for ( int i = 1; i < PICKER_HISTORY_COUNT; ++i ) {
        cur_button->next = arena_alloc_elem(root_arena, ColorButton);
        cur_button = cur_button->next;
    }
    gui_anchor_picker_top_right(gui, gui->panel_screen_w);
    picker_init(&gui->picker);

    gui->preview_pos      = v2i{-1, -1};
    gui->preview_pos_prev = v2i{-1, -1};


    exporter_init(&gui->exporter);
}

// Lays out the picker (and its color buttons) so that it spans the panel width at the top right.
void
gui_anchor_picker_top_right(MiltonGui* gui, i32 screen_width)
{
    ColorPicker* picker = &gui->picker;
    f32 ui_scale = gui->scale;

    gui->panel_screen_w = screen_width;
    f32 min_width = ui_scale*GUI_PANEL_MIN_WIDTH;
    f32 max_width = min(ui_scale*GUI_PANEL_MAX_WIDTH, (f32)(screen_width*0.6f));
    gui->panel_width = clamp(gui->panel_width, min_width, max(max_width, min_width));

    i32 half = (i32)(gui->panel_width / 2);
    if ( half > screen_width/2 ) { half = screen_width/2; }
    i32 r = half;
    if ( gui->picker_size > 0 ) { r = min(r, (i32)(gui->picker_size / 2)); }
    if ( gui->picker_max_size > 0 ) { r = min(r, (i32)(gui->picker_max_size / 2)); }
    r = clamp(r, min(half, gui_picker_min_radius(ui_scale)), half);
    // Sit flush under the menu bar and the picker's title bar so the canvas doesn't show through.
    const i32 top = gui_menu_bar_height(ui_scale) + gui_panel_title_height(ui_scale);
    picker->panel_left = screen_width - 2*half;
    picker->panel_right = screen_width;
    v2i new_center = { picker->panel_left + half, r + top };

    picker->bounds_radius_px = r;
    picker->wheel_half_width = r * 0.15f;
    picker->wheel_radius = r - r*0.0625f - picker->wheel_half_width;
    picker->center = new_center;
    picker->bounds.left   = new_center.x - r;
    picker->bounds.right  = new_center.x + r;
    picker->bounds.top    = new_center.y - r;
    picker->bounds.bottom = new_center.y + r;

    // The triangle follows the wheel and the new size.
    picker_update_points(picker, picker->data.hsv.h * kPi / 180.0f);
    update_button_bounds(picker, ui_scale);
}// When a selected color is used in a stroke, call this to update the color
// button list.
b32
gui_mark_color_used(MiltonGui* gui)
{
    b32 changed = false;
    ColorButton* start = gui->picker.color_buttons;
    v3f picker_color  = hsv_to_rgb(gui->picker.data.hsv);
    // Search for a color that is already in the list
    ColorButton* button = start;
    while ( button ) {
        if ( button->rgba.a != 0 ) {
            v3f diff =
            {
                fabsf(button->rgba.r - picker_color.r),
                fabsf(button->rgba.g - picker_color.g),
                fabsf(button->rgba.b - picker_color.b),
            };
            float epsilon = 0.000001f;
            if ( diff.r < epsilon && diff.g < epsilon && diff.b < epsilon ) {
                // Move this button to the start and return.
                changed = true;
                v4f tmp_color = button->rgba;
                button->rgba = start->rgba;
                start->rgba = tmp_color;
            }
        }
        button = button->next;
    }
    button = start;

    // If not found, add to list.
    if ( !changed ) {
        changed = true;
        v4f button_color = color_rgb_to_rgba(picker_color,1);
        // Pass data to the next one.
        while ( button ) {
            v4f tmp_color = button->rgba;
            button->rgba = button_color;
            button_color = tmp_color;
            button = button->next;
        }
    }

    return changed;
}

void
gui_deactivate(MiltonGui* gui)
{
    picker_deactivate(&gui->picker);
    picker_deactivate(&gui->hud);

    // Reset transient values
    gui->owns_user_input = false;
    gui->hud_owns_input = false;
    gui->did_hit_button = false;
}
