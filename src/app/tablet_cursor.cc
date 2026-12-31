// SPDX-License-Identifier: GPL-3.0-or-later

// The system mouse can be stationary while the pen moves. Keep its cursor
// hidden and draw the requested shape at the same coordinates used for input.
enum class TabletCursor { Hidden, Arrow, Move, Crosshair, Eyedropper, Icon };

struct CursorOverlay
{
    TabletCursor shape = TabletCursor::Hidden;
    GuiIcon icon = GuiIcon_COUNT;

    void select(const PlatformState& platform, SDL_Cursor* native, TabletCursor requested,
                GuiIcon image = GuiIcon_COUNT)
    {
        if ( platform.tablet.proximity && (image == GuiIcon_COUNT || g_icon_textures[image]) ) {
            platform_cursor_hide();
            shape = requested;
            icon = image;
        }
        else {
            shape = TabletCursor::Hidden;
            cursor_set_and_show(native);
        }
    }
};

static void
draw_tablet_icon(GLuint texture, v2i tip, int half_size)
{
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const ImTextureID id = gui_texture_id(texture);
    // Outline the white icon so it remains visible on light canvases.
    for ( int dy = -1; dy <= 1; ++dy ) {
        for ( int dx = -1; dx <= 1; ++dx ) {
            if ( !dx && !dy ) { continue; }
            draw->AddImage(id, ImVec2(tip.x + dx - half_size, tip.y + dy - half_size),
                           ImVec2(tip.x + dx + half_size, tip.y + dy + half_size),
                           ImVec2(0, 0), ImVec2(1, 1), IM_COL32_BLACK);
        }
    }
    draw->AddImage(id, ImVec2(tip.x - half_size, tip.y - half_size), ImVec2(tip.x + half_size, tip.y + half_size));
}

static void
draw_tablet_cursor(const CursorOverlay& overlay, v2i tip, MiltonGui* gui)
{
    const ImVec2 pos((float)tip.x, (float)tip.y);
    switch ( overlay.shape ) {
        case TabletCursor::Hidden: break;
        case TabletCursor::Arrow:
        case TabletCursor::Move:
            ImGui::RenderMouseCursor(pos, 1.0f, overlay.shape == TabletCursor::Move
                                     ? ImGuiMouseCursor_ResizeAll : ImGui::GetMouseCursor(),
                                     IM_COL32_WHITE, IM_COL32_BLACK, IM_COL32(0, 0, 0, 48));
            break;
        case TabletCursor::Icon:
            draw_tablet_icon(g_icon_textures[overlay.icon], tip, overlay.icon == GuiIcon_MEMBRANE ? 12 : 16);
            break;
        case TabletCursor::Crosshair:
        case TabletCursor::Eyedropper: {
            const bool swatch = overlay.shape == TabletCursor::Eyedropper;
            const int unit = swatch ? clamp((int)roundf(gui->scale), 1, 4) : 1;
            const v3f rgb = swatch ? gui_get_picker_rgb(gui) : v3f{};
            const u32 color = ImGui::ColorConvertFloat4ToU32(ImVec4(rgb.r, rgb.g, rgb.b, 1));
            ImDrawList* draw = ImGui::GetForegroundDrawList();
            pick_cursor_rects(swatch, IM_COL32_WHITE, IM_COL32_BLACK, color,
                [&](int x, int y, int w, int h, u32 value) {
                    ImVec2 p(pos.x + (x - 15)*unit, pos.y + (y - 15)*unit);
                    draw->AddRectFilled(p, ImVec2(p.x + w*unit, p.y + h*unit), value);
                });
        } break;
    }
}
