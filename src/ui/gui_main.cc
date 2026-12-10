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

    const bool light_theme = milton->settings->light_theme != 0;
    const ImVec4 slider_grab = light_theme ? ImVec4(0.10f, 0.32f, 0.63f, 1.0f)
                                          : ImVec4(0.43f, 0.76f, 0.99f, 1.0f);
    const ImVec4 slider_grab_active = light_theme ? ImVec4(0.06f, 0.22f, 0.48f, 1.0f)
                                                 : ImVec4(0.66f, 0.88f, 1.0f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_SliderGrab,       slider_grab); ++color_stack;
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, slider_grab_active); ++color_stack;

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

    // Brush preview icon colors - light theme defaults
    const auto color_preview_round     = ImVec4(0.68f, 0.796f, 1.0f, 255 * 0.32f);
    const auto color_preview_rect      = ImVec4(0.43f, 0.76f, 1.0f, 255 * 0.32f);

    static b32 show_settings = false;
    b32 reset_gui = false;

    static bool loaded_layout_state = false;
    if ( !loaded_layout_state ) {
        loaded_layout_state = true;
        gui->tool_options_collapsed = prefs->tool_options_collapsed != 0;
        gui->toolbar_on_right = prefs->toolbar_on_right != 0;
        for ( int i = 0; i < GuiPane_TOOL_OPTIONS; ++i ) {
            gui->panes[i].side = (GuiDockSide)clamp(prefs->pane_side[i], (i32)GuiDock_RIGHT, (i32)GuiDock_OUTER_RIGHT);
            gui->panes[i].position = {(f32)prefs->pane_x[i], (f32)prefs->pane_y[i]};
        }
        for ( int i = GuiPane_TOOL_OPTIONS; i < GuiPane_COUNT; ++i ) {
            const int index = i - GuiPane_TOOL_OPTIONS;
            const int side = prefs->tool_pane_side[index];
            gui->panes[i].side = side >= 1 && side <= GuiDock_OUTER_RIGHT + 1
                                 ? (GuiDockSide)(side - 1) : GuiDock_TOOLBAR;
            gui->panes[i].position = {(f32)prefs->tool_pane_x[index], (f32)prefs->tool_pane_y[index]};
        }
        gui->perspective_collapsed = prefs->perspective_collapsed != 0;
        gui->show_perspective = prefs->perspective_visible != 0;
    }
    gui_menu(input, platform, milton, show_settings, &reset_gui);
    if ( reset_gui ) {
        gui->tool_options_collapsed = false;
        gui->toolbar_on_right = false;
        gui->toolbar_dragging = false;
        for ( GuiPanePlacement& pane : gui->panes ) { pane = {}; }
        gui->panes[GuiPane_TOOL_OPTIONS].side = GuiDock_TOOLBAR;
        gui->panes[GuiPane_PERSPECTIVE].side = GuiDock_TOOLBAR;
        gui->perspective_collapsed = false;
    }
    prefs->perspective_visible = gui->show_perspective;

    float ui_scale = milton->gui->scale;

    gui_nearest_highlight(milton, platform);
    gui_perspective_overlay(milton, platform);
    gui_flight_path_overlay(milton, platform, input);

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
        const char* marker = milton->settings->blur_opacity_smoothing ? "S"
                           : milton->settings->blur_spectral_mixing ? "P" : "B";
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

        prefs->toolbar_on_right = gui->toolbar_on_right;
        if ( gui->show_perspective ) {
            const f32 menu_top = gui->menu_visible ? ImGui::GetFrameHeight() : 0.0f;
            const bool options_attached = gui->panes[GuiPane_TOOL_OPTIONS].side == GuiDock_TOOLBAR;
            gui_perspective_window(milton, input, platform,
                                   menu_top + ui_scale*12.0f + (options_attached ? (f32)brush_window_height : 0.0f),
                                   prefs);
        } else {
            gui->panes[GuiPane_PERSPECTIVE].height = 0.0f;
        }
        gui_layer_window(input, platform, milton, prefs, reset_gui);
        for ( int i = GuiPane_TOOL_OPTIONS; i < GuiPane_COUNT; ++i ) {
            const int index = i - GuiPane_TOOL_OPTIONS;
            const GuiPanePlacement& pane = gui->panes[i];
            prefs->tool_pane_side[index] = pane.side == GuiDock_TOOLBAR ? 0 : pane.side + 1;
            prefs->tool_pane_x[index] = (i32)pane.position.x;
            prefs->tool_pane_y[index] = (i32)pane.position.y;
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
                auto rotate_binding = [&](const char* label, char* key, char* other_key) {
                    char buf[2] = {*key, 0};
                    ImGui::PushID(label);
                    ImGui::PushItemWidth(ui_scale*30);
                    if ( ImGui::InputText("##key", buf, sizeof(buf), ImGuiInputTextFlags_AutoSelectAll) ) {
                        *key = hotkey_sanitize_char(buf[0]);
                        hotkey_resolve_rotate_conflicts(st, *key, other_key);
                    }
                    ImGui::PopItemWidth();
                    ImGui::SameLine();
                    ImGui::TextUnformatted(label);
                    ImGui::PopID();
                };
                rotate_binding("Rotate canvas (hold + drag)", &st->rotate_key, &st->rotate_alt_key);
                rotate_binding("Rotate canvas alternate (hold + drag)", &st->rotate_alt_key, &st->rotate_key);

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
        if ( show_settings ) { gui_settings_window(input, milton, &show_settings); }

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
        Exporter* exporter = &milton->gui->exporter;
        const StrokeMask* selection = exporter->use_selection ? selection_export_region(milton) : NULL;

        ImGui::SetNextWindowPos(ImVec2(100, 30), ImGuiSetCond_FirstUseEver);
        ImGui::SetNextWindowSize({ui_scale*350, ui_scale*275}, ImGuiSetCond_FirstUseEver);

        const char* title = exporter->use_selection ? "Export Selected Area" : loc(TXT_export_DOTS);
        if ( ImGui::Begin(title, &opened, ImGuiWindowFlags_NoCollapse) ) {
            Rect bounds = {};
            bool has_bounds = false;
            if ( exporter->use_selection ) {
                has_bounds = selection_export_bounds(milton->view, selection, &bounds);
                if ( !has_bounds ) {
                    ImGui::TextWrapped("The selected area cannot be exported at this zoom level.");
                }
            } else {
                ImGui::Text(loc(TXT_MSG_click_and_drag_instruction));
                has_bounds = exporter->state == ExporterState_SELECTED;
                bounds.left = min(exporter->needle.x, exporter->pivot.x);
                bounds.top = min(exporter->needle.y, exporter->pivot.y);
                bounds.right = max(exporter->needle.x, exporter->pivot.x);
                bounds.bottom = max(exporter->needle.y, exporter->pivot.y);
            }

            if ( has_bounds ) {
                i64 raster_w = bounds.right - bounds.left;
                i64 raster_h = bounds.bottom - bounds.top;
                float viewport_limits[2] = {};
                gpu_get_viewport_limits(milton->renderer, viewport_limits);
                v2l extent = {raster_w, raster_h};
                v2i limits = {(i32)viewport_limits[0], (i32)viewport_limits[1]};
                ImGui::Text("%s: %lldx%lld", loc(TXT_current_selection),
                            (long long)raster_w, (long long)raster_h);
                if ( !gui_export_resolution(exporter, extent, limits) ) {
                    ImGui::TextWrapped("The export area exceeds the image size limits at this zoom level.");
                } else {
                    i32 w = exporter->resolution.w;
                    i32 h = exporter->resolution.h;
                    ImGui::Text(loc(TXT_background_COLON));
                    static int radio_v = 0;
                    ImGui::RadioButton(loc(TXT_background_color), &radio_v, 0);
                    ImGui::RadioButton(loc(TXT_transparent_background), &radio_v, 1);

                    if ( ImGui::Button(loc(TXT_export_selection_to_image_DOTS)) ) {
                        u8* buffer = (u8*)mlt_calloc(1, (size_t)w * h * 4, "Bitmap");
                        if ( buffer ) {
                            if ( gpu_render_image_to_buffer(milton, buffer, bounds, exporter->resolution,
                                                            radio_v == 1 ? 0.0f : 1.0f, selection) ) {
                                opened = false;
                                PATH_CHAR* fname = platform_save_dialog(FileKind_IMAGE);
                                if ( fname ) {
                                    milton_save_buffer_to_file(fname, buffer, w, h);
                                }
                            } else {
                                platform_dialog("Cannot export this selection: invalid dimensions or canvas coordinate limit.",
                                                "Export error");
                            }
                            mlt_free(buffer, "Bitmap");
                        } else {
                            platform_dialog(loc(TXT_MSG_memerr_did_not_write), loc(TXT_error));
                        }
                    }
                }
            }
            if ( ImGui::Button(loc(TXT_cancel)) ) { opened = false; }
        }
        ImGui::End();
        if ( !opened ) { milton_leave_mode(milton); }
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
