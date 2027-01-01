// SPDX-License-Identifier: GPL-3.0-or-later


#include "gui.h"

#include "imgui_internal.h"
#include "localization.h"
#include "color.h"
#include "renderer.h"
#include "milton.h"
#include "persist.h"
#include "platform.h"


void settings_init(MiltonSettings* s, u64 dedicated_vram_bytes = 0);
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

static bool
gui_pane_visible(const MiltonGui* gui, int pane)
{
    return pane < GuiPane_TOOL_OPTIONS || gui->panes[pane].height > 0.0f;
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
    for ( int i = 0; i < GuiPane_COUNT; ++i ) {
        if ( gui_pane_visible(gui, i) && gui->panes[i].side == outer ) {
            return min(pane_width, max(0.0f, screen_width - gui->scale*kToolsPanelWidth));
        }
    }
    return 0.0f;
}

static f32
gui_docked_pane_width(const MiltonGui* gui, f32 screen_width)
{
    return 2.0f * (i32)(min(gui_panel_width_limit(gui, screen_width), screen_width)*0.5f);
}

static f32
gui_toolbar_x(const MiltonGui* gui, f32 screen_width)
{
    const f32 width = gui_docked_pane_width(gui, screen_width);
    const f32 inset = gui_toolbar_inset(gui, screen_width, width);
    return gui->toolbar_on_right ? max(0.0f, screen_width - gui->scale*kToolsPanelWidth - inset) : inset;
}

static f32
gui_tool_options_x(const MiltonGui* gui, f32 screen_width)
{
    const f32 toolbar = gui_toolbar_x(gui, screen_width);
    const GuiDockSide inner = gui->toolbar_on_right ? GuiDock_RIGHT : GuiDock_LEFT;
    f32 gap = gui->scale*6;
    for ( int i = 0; i < GuiPane_COUNT; ++i ) {
        if ( gui_pane_visible(gui, i) && gui->panes[i].side == inner ) {
            const f32 width = gui_docked_pane_width(gui, screen_width);
            gap += width;
            break;
        }
    }
    return gui->toolbar_on_right ? max(0.0f, toolbar - gap - gui->scale*GUI_TOOL_OPTIONS_WIDTH)
                                 : toolbar + gui->scale*kToolsPanelWidth + gap;
}

static f32
gui_dock_pane_x(const MiltonGui* gui, GuiDockSide side, f32 screen_width, f32 pane_width)
{
    const bool left = gui_dock_is_left(side);
    const bool toolbar_at_side = left != (bool)gui->toolbar_on_right;
    f32 inset = 0.0f;
    if ( toolbar_at_side && (side == GuiDock_LEFT || side == GuiDock_RIGHT) ) {
        const f32 tools = gui->scale*kToolsPanelWidth;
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
gui_canvas_side_bounds(const MiltonGui* gui, f32 screen_width, f32* left, f32* right,
                       f32 top = -1.0f)
{
    // The toolbar spans the full height, even when the column behind it ends early.
    const f32 toolbar = gui_toolbar_x(gui, screen_width);
    const f32 width = gui_docked_pane_width(gui, screen_width);
    *left = gui->toolbar_on_right ? 0.0f : toolbar + gui->scale*kToolsPanelWidth;
    *right = gui->toolbar_on_right ? toolbar : screen_width;
    for ( int i = 0; i < GuiPane_COUNT; ++i ) {
        const GuiPanePlacement& pane = gui->panes[i];
        if ( !gui_pane_visible(gui, i) || pane.side == GuiDock_FLOATING || pane.bottom <= top ) { continue; }
        if ( pane.side == GuiDock_TOOLBAR ) {
            const f32 x = gui_tool_options_x(gui, screen_width);
            if ( gui->toolbar_on_right ) { *right = min(*right, x); }
            else { *left = max(*left, x + gui->scale*GUI_TOOL_OPTIONS_WIDTH); }
            continue;
        }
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

// Auto-sized tool panes sit above the rest of their dock column.
static f32
gui_dock_contents_top(const MiltonGui* gui, GuiDockSide side, f32 top, int before = GuiPane_COUNT)
{
    for ( int i = GuiPane_TOOL_OPTIONS; i < before; ++i ) {
        if ( gui_dock_column(gui, gui->panes[i].side) == side ) { top += gui->panes[i].height; }
    }
    return top;
}

static ImRect
gui_tool_pane_rect(const MiltonGui* gui, GuiPane pane, f32 top, f32 attached_top)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const GuiPanePlacement& placement = gui->panes[pane];
    const f32 title_h = ImGui::GetFrameHeight();
    const f32 toolbar_width = gui->scale*GUI_TOOL_OPTIONS_WIDTH;
    if ( placement.side == GuiDock_TOOLBAR ) {
        const f32 x = gui_tool_options_x(gui, display.x);
        return ImRect(x, attached_top, x + toolbar_width, max(attached_top + title_h, display.y));
    }
    if ( placement.side == GuiDock_FLOATING ) {
        const f32 x = clamp(placement.position.x, 0.0f, max(0.0f, display.x - toolbar_width));
        const f32 y = clamp(placement.position.y, top, max(top, display.y - max(title_h, placement.height)));
        return ImRect(x, y, x + toolbar_width, max(y + title_h, display.y));
    }

    const GuiDockSide side = gui_dock_column(gui, placement.side);
    const f32 width = gui_docked_pane_width(gui, display.x);
    const f32 x = gui_dock_pane_x(gui, side, display.x, width);
    const f32 y = gui_dock_contents_top(gui, side, top, pane);
    int column_count = 1;
    for ( int i = 0; i < GuiPane_COUNT; ++i ) {
        if ( i != pane && gui_pane_visible(gui, i) && gui_dock_column(gui, gui->panes[i].side) == side ) {
            ++column_count;
        }
    }
    // Cap auto-sized panes to their share of the column and let long contents scroll.
    const f32 bottom = min(display.y, y + (display.y - top) / column_count);
    return ImRect(x, y, x + width, max(y + title_h, bottom));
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
            title_h, size.y > 0.0f ? size.y : ImGui::GetIO().DisplaySize.y - pos.y));
        ImGui::SetNextWindowSize(ImVec2(size.x, 0));
        ImGui::SetNextWindowSizeConstraints(ImVec2(size.x, title_h), max_size);
    } else {
        ImGui::SetNextWindowSize(size);
    }
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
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
        placement.bottom = window->Rect().Max.y;
        bool hovered = false;
        bool held = false;
        // Begin clips widgets to the content area. The drag target is in the title bar.
        ImGui::PushClipRect(bar.Min, bar.Max, false);
        const ImGuiID move_id = window->GetID("##move_pane");
        // This title bar bypasses ItemAdd, so keep the press alive until the drag threshold is reached.
        ImGui::KeepAliveID(move_id);
        const bool clicked = ImGui::ButtonBehavior(bar, move_id, &hovered, &held);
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
                ImGui::GetForegroundDrawList()->AddRect(pos + inset, pos + ImGui::GetWindowSize() - inset,
                                                     ImGui::GetColorU32(ImGuiCol_NavHighlight), 0.0f, stroke);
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

