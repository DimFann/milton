// Portions from upstream src/gui.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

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
    ImGui::TextWrapped("%s", loc(TXT_ui_x_input_pressure_y_output_pressure_click));
    if ( ImGui::Button(loc(TXT_ui_reset_curve)) ) { pressure_curve_reset(s); }
}

static void
gui_dock_toolbar(MiltonGui* gui, f32 mouse_x, f32 screen_width)
{
    gui->toolbar_on_right = mouse_x >= screen_width*0.5f;
    const GuiDockSide inner = gui->toolbar_on_right ? GuiDock_RIGHT : GuiDock_LEFT;
    const GuiDockSide outer = gui->toolbar_on_right ? GuiDock_OUTER_RIGHT : GuiDock_OUTER_LEFT;
    const f32 pane_width = gui_docked_pane_width(gui, screen_width);
    const f32 toolbar_left = mouse_x - gui->toolbar_grab_offset;
    const f32 edge_distance = gui->toolbar_on_right
                              ? screen_width - toolbar_left - gui->scale*kToolsPanelWidth
                              : toolbar_left;
    const bool behind = edge_distance >= pane_width*0.5f;
    const bool has_outer = gui_toolbar_inset(gui, screen_width, pane_width) > 0.0f;
    for ( int i = 0; i < GuiPane_COUNT; ++i ) {
        if ( !gui_pane_visible(gui, i) ) { continue; }
        GuiPanePlacement& pane = gui->panes[i];
        if ( !behind && pane.side == outer ) {
            pane.side = inner;
        } else if ( behind && !has_outer && pane.side == inner ) {
            pane.side = outer;
        } else if ( behind && pane.side == GuiDock_FLOATING ) {
            const f32 pane_edge_distance = gui->toolbar_on_right ? screen_width - pane.position.x - pane_width
                                                                 : pane.position.x;
            if ( pane_edge_distance <= gui->scale*40 ) { pane.side = outer; }
        }
    }
}

static void
gui_tools_window(MiltonInput* input, PlatformState* platform, Milton* milton)
{
    const f32 s = milton->gui->scale;
    const f32 top = milton->gui->menu_visible ? ImGui::GetFrameHeight() : 0.0f;
    const ImVec2 display = ImGui::GetIO().DisplaySize;

    MiltonGui* gui = milton->gui;
    const f32 width = s*kToolsPanelWidth;
    const f32 right = max(0.0f, display.x - width);
    const ImVec2 mouse = ImGui::GetMousePos();
    if ( gui->toolbar_dragging && !ImGui::IsMouseDown(0) ) {
        if ( ImGui::IsMousePosValid() ) { gui_dock_toolbar(gui, mouse.x, display.x); }
        gui->toolbar_dragging = false;
        if ( platform ) { platform->force_next_frame = true; }
    }
    const f32 x = gui->toolbar_dragging ? clamp(mouse.x - gui->toolbar_grab_offset, 0.0f, right)
                                        : gui_toolbar_x(gui, display.x);
    ImGui::SetNextWindowPos(ImVec2(x, top));
    ImGui::SetNextWindowSize(ImVec2(width, display.y - top));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(s*4, s*4));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    if ( ImGui::Begin(loc_window(TXT_tools), NULL, flags) ) {
        ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());
        const ImVec2 grip_pos = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##move_toolbar", ImVec2(s*kToolButtonSize, s*10));
        const bool held = ImGui::IsItemActive();
        const bool hovered = ImGui::IsItemHovered();
        if ( held && ImGui::IsMouseClicked(0) ) { gui->toolbar_grab_offset = mouse.x - x; }
        if ( held && ImGui::IsMouseDragging(0) ) {
            gui->toolbar_dragging = true;
            if ( platform ) { platform->force_next_frame = true; }
        }
        if ( held || hovered ) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if ( hovered && !held ) { ImGui::SetTooltip("%s", loc(TXT_ui_drag_to_an_edge_or_just_inside)); }
        }
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const f32 center = grip_pos.x + s*kToolButtonSize*0.5f;
        for ( int i = 0; i < 2; ++i ) {
            const f32 y = grip_pos.y + s*(3 + i*3);
            draw->AddLine(ImVec2(center - s*7, y), ImVec2(center + s*7, y),
                          ImGui::GetColorU32(held || hovered ? ImGuiCol_Text : ImGuiCol_TextDisabled));
        }

        struct Tool { Texts text; BindableAction action; MiltonMode mode; const char* label; GuiIcon icon; };
        const Tool tools[] = {
            { TXT_switch_to_brush,               Action_MODE_PEN,                 MiltonMode::PEN,                 loc(TXT_pen_name),  GuiIcon_BRUSH },
            { TXT_switch_to_eraser,              Action_MODE_ERASER,              MiltonMode::ERASER,              loc(TXT_eraser_name), GuiIcon_ERASE },
            { TXT_Action_MODE_BLUR,              Action_MODE_BLUR,                MiltonMode::BLUR,                loc(TXT_blur),   GuiIcon_BLUR  },
            { TXT_Action_MODE_LIQUEFY,           Action_MODE_LIQUEFY,             MiltonMode::LIQUEFY,             loc(TXT_Action_MODE_LIQUEFY), GuiIcon_LIQUEFY },
            { TXT_switch_to_primitive_line,      Action_MODE_PRIMITIVE_LINE,      MiltonMode::PRIMITIVE_LINE,      loc(TXT_ui_line),   GuiIcon_LINE  },
            { TXT_switch_to_primitive_rectangle, Action_MODE_PRIMITIVE_RECTANGLE, MiltonMode::PRIMITIVE_RECTANGLE, loc(TXT_ui_rect),   GuiIcon_RECT  },
            { TXT_switch_to_primitive_grid,      Action_MODE_PRIMITIVE_GRID,      MiltonMode::PRIMITIVE_GRID,      loc(TXT_switch_to_primitive_grid),   GuiIcon_GRID  },
            { TXT_Action_MODE_FILL,              Action_MODE_FILL,                MiltonMode::FILL,                loc(TXT_ui_fill),   GuiIcon_FILL  },
            { TXT_Action_MODE_MEMBRANE,          Action_MODE_MEMBRANE,            MiltonMode::MEMBRANE,          loc(TXT_Action_MODE_MEMBRANE), GuiIcon_MEMBRANE },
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
            if ( gui_icon_button(loc(TXT_ui_lasso), GuiIcon_LASSO, loc(TXT_ui_lasso), button, tool_icon) ) {
                selection_command(milton, SelCmd_ARM_LASSO);
            }
            if ( armed ) { ImGui::PopStyleColor(); }
            if ( ImGui::IsItemHovered() ) {
                char key[64];
                hotkey_label(&milton->settings->bindings.bindings[Action_SELECT_LASSO], key, sizeof(key));
                ImGui::SetTooltip(loc(TXT_ui_select_an_area_s_shift_drag_adds), key);
            }
        }

        // Optimize pinned to the bottom of the panel.
        {
            ImGui::SetCursorPosY(ImGui::GetWindowHeight() - button.y - ImGui::GetStyle().WindowPadding.y);
            if ( gui_icon_button(loc(TXT_ui_optimize_label), GuiIcon_WRENCH, loc(TXT_ui_optimize_label), button, tool_icon) ) {
                optimize_request(milton);
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_optimize_the_view_selected_layer_or_canvas));
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

// Compact options for the selected tool sit next to the toolbar.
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
preset_apply(Milton* milton, const BrushPreset* p, f32 corner_radius = 0)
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
    b->corner_radius = corner_radius;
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
static f32 g_tool_saved_corners[3];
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
    f32 corners[3] = {};
    if ( bytes ) {
        const size_t corner_bytes = fread(corners, 1, sizeof(corners), fd);
        if ( ferror(fd) || (corner_bytes != 0 && corner_bytes != sizeof(corners)) ) { return false; }
        for ( f32 corner : corners ) {
            if ( !(corner >= 0 && corner <= 1) ) { return false; }
        }
    }
    for ( int i = 0; i < (bytes ? 3 : 2); ++i ) { preset_apply(milton, &in[i], corners[i]); }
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
        for ( int i = 0; i < 3; ++i ) { g_tool_saved_corners[i] = milton->brushes[g_tool_saved[i].kind].corner_radius; }
        return;
    }
    BrushPreset cur[3];
    memset(cur, 0, sizeof(cur));
    preset_capture(milton, &cur[0], BrushEnum_PEN);
    preset_capture(milton, &cur[1], BrushEnum_ERASER);
    preset_capture(milton, &cur[2], BrushEnum_BLUR);
    const f32 corners[] = {milton->brushes[BrushEnum_PEN].corner_radius,
                           milton->brushes[BrushEnum_ERASER].corner_radius,
                           milton->brushes[BrushEnum_BLUR].corner_radius};
    if ( memcmp(cur, g_tool_saved, sizeof(cur)) == 0
         && memcmp(corners, g_tool_saved_corners, sizeof(corners)) == 0 ) { return; }
    // Writes are throttled while a slider is dragged; the frame is kept alive so the last value is written.
    if ( milton->platform ) { milton->platform->force_next_frame = true; }
    u32 now = SDL_GetTicks();
    if ( !flush && now - g_tool_last_write < 400 ) { return; }
    g_tool_last_write = now;
    FILE* fd = platform_fopen(fname, TO_PATH_STR("wb"));
    if ( fd ) {
        u32 sz = sizeof(BrushPreset);
        bool ok = fwrite(&sz, sizeof(sz), 1, fd) == 1
                  && fwrite(cur, sizeof(BrushPreset), 3, fd) == 3
                  && fwrite(corners, sizeof(corners), 1, fd) == 1;
        if ( fclose(fd) != 0 ) { ok = false; }
        if ( ok ) {
            memcpy(g_tool_saved, cur, sizeof(cur));
            memcpy(g_tool_saved_corners, corners, sizeof(corners));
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

static bool
gui_save_brush_library(const BrushLibrary& library)
{
    if ( brush_library_save(library) ) { return true; }
    platform_dialog(loc(TXT_dialog_could_not_save_the_brush_library_the_previous), loc(TXT_dialog_brush_library));
    return false;
}

static bool
gui_select_bitmap_pattern(BrushLibrary& library, i32& selection, i32 pattern)
{
    if ( selection == pattern ) { return true; }
    const i32 previous = selection;
    selection = pattern;
    if ( gui_save_brush_library(library) ) { return true; }
    selection = previous;
    return false;
}

static constexpr int BRUSH_THUMBNAIL_SIZE = 64;

static GLuint
gui_upload_brush_thumbnail(const BrushPattern& pattern)
{
    const int size = BRUSH_THUMBNAIL_SIZE;
    const u32 longest_edge = max(pattern.width, pattern.height);
    const int width = max(1, (int)(pattern.width * size / longest_edge));
    const int height = max(1, (int)(pattern.height * size / longest_edge));
    const int left = (size - width) / 2;
    const int top = (size - height) / 2;
    u8 pixels[BRUSH_THUMBNAIL_SIZE * BRUSH_THUMBNAIL_SIZE * 4] = {};

    // Average each thumbnail pixel's source area so fine bristles and dots survive downsampling.
    for (int y = 0; y < height; ++y) {
        const u32 y0 = y * pattern.height / height;
        const u32 y1 = max(y0 + 1, (y + 1) * pattern.height / height);
        for (int x = 0; x < width; ++x) {
            const u32 x0 = x * pattern.width / width;
            const u32 x1 = max(x0 + 1, (x + 1) * pattern.width / width);
            u32 coverage = 0;
            for (u32 source_y = y0; source_y < y1; ++source_y) {
                for (u32 source_x = x0; source_x < x1; ++source_x) {
                    coverage += pattern.coverage[source_y * pattern.width + source_x];
                }
            }
            u8* pixel = pixels + 4 * ((y + top) * size + x + left);
            pixel[0] = pixel[1] = pixel[2] = 255;
            pixel[3] = (u8)(coverage / ((x1 - x0) * (y1 - y0)));
        }
    }

    return gui_upload_thumbnail(pixels, size);
}

static void
gui_brush_patterns(BrushLibrary& library, i32& selection, f32 scale)
{
    static std::vector<GLuint> thumbnails;

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(loc(TXT_ui_patterns));
    ImGui::SameLine();
    if ( gui_small_icon_button("import_pattern", GuiIcon_ADD, "+") ) {
        if ( PATH_CHAR* path = platform_open_dialog(FileKind_BRUSH_PATTERN) ) {
            BrushPattern pattern = {};
            const bool imported = brush_pattern_load_png(path, &pattern);
            mlt_free(path, "Strings");
            if ( !imported ) {
                platform_dialog(loc(TXT_dialog_select_a_readable_png_with_dimensions_up_to), loc(TXT_dialog_brush_library));
            } else if ( !brush_library_add_pattern(&library, std::move(pattern)) ) {
                platform_dialog(loc(TXT_dialog_the_brush_pattern_library_is_full), loc(TXT_dialog_brush_library));
            } else if ( !gui_select_bitmap_pattern(library, selection, (i32)library.patterns.size()) ) {
                library.patterns.pop_back();
            }
        }
    }
    if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_import_a_png_pattern)); }

    thumbnails.resize(library.patterns.size());
    if ( selection > 0 ) {
        ImGui::SameLine();
        if ( gui_small_icon_button("delete_pattern", GuiIcon_TRASH, "-") ) {
            const i32 index = selection - 1;
            if ( brush_library_remove_pattern(&library, selection) ) {
                vulkan_presenter.forget(thumbnails[index]);
                if (!vulkan_presenter.renderer) glDeleteTextures(1, &thumbnails[index]);
                thumbnails.erase(thumbnails.begin() + index);
            } else {
                platform_dialog(loc(TXT_dialog_could_not_delete_the_pattern_the_previous_file), loc(TXT_dialog_brush_library));
            }
        }
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_delete_selected_pattern_from_the_library)); }
    }

    if ( library.patterns.empty() ) {
        ImGui::TextUnformatted(loc(TXT_ui_no_patterns));
        return;
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const float image_size = floorf(BRUSH_THUMBNAIL_SIZE * scale);
    const int padding = max(2, (int)(3 * scale));
    const float cell_size = image_size + 2 * padding;
    const float row_height = cell_size + style.ItemSpacing.y;
    const float column_width = cell_size + style.ItemSpacing.x;
    const float available_width = ImGui::GetContentRegionAvail().x - style.ScrollbarSize - 2 * style.WindowPadding.x;
    const int columns = max(1, (int)((available_width + style.ItemSpacing.x) / column_width));
    const int rows = ((int)library.patterns.size() + columns - 1) / columns;
    const float grid_height = min(rows, 2) * row_height - style.ItemSpacing.y + 2 * style.WindowPadding.y;
    if ( ImGui::BeginChild("pattern_grid", ImVec2(0, grid_height), true, ImGuiWindowFlags_AlwaysVerticalScrollbar) ) {
        ImGuiListClipper clipper;
        clipper.Begin(rows, row_height);
        while ( clipper.Step() ) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const int end = min((int)library.patterns.size(), (row + 1) * columns);
                for (int i = row * columns; i < end; ++i) {
                    if ( i > row * columns ) { ImGui::SameLine(); }
                    const BrushPattern& pattern = library.patterns[i];
                    GLuint& thumbnail = thumbnails[i];
                    if ( !thumbnail ) { thumbnail = gui_upload_brush_thumbnail(pattern); }

                    ImGui::PushID(i);
                    const bool selected = selection == i + 1;
                    if ( selected ) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    }
                    const auto image = gui_texture_id(thumbnail);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2((float)padding, (float)padding));
                    if ( ImGui::ImageButton("##pattern", image, ImVec2(image_size, image_size), ImVec2(0, 0), ImVec2(1, 1),
                                            ImVec4(0.12f, 0.12f, 0.12f, 1.0f)) ) {
                        gui_select_bitmap_pattern(library, selection, i + 1);
                    }
                    ImGui::PopStyleVar();
                    if ( selected ) { ImGui::PopStyleColor(); }
                    if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", pattern.name); }
                    ImGui::PopID();
                }
            }
        }
    }
    ImGui::EndChild();
}

static void
gui_presets_section(Milton* milton)
{
    int kind = milton_get_brush_enum(milton);
    if ( kind != BrushEnum_PEN && kind != BrushEnum_ERASER ) { return; }
    BrushLibrary& library = milton->brush_library ? *milton->brush_library : user_brush_library();
    if ( !library.writable ) {
        ImGui::TextWrapped("%s", loc(TXT_ui_brush_library_could_not_be_opened));
        return;
    }
    const bool bitmap_enabled = milton->settings->enable_bitmap_brushes != 0;
    auto& presets = library.presets;
    bool changed = false;
    std::vector<NamedBrushPreset> previous;
    auto begin_edit = [&] {
        if ( !changed ) { previous = presets; }
        changed = true;
    };

    static int rename_idx = -1;
    static int rename_grace = 0;
    static char rename_buffer[sizeof(BrushPreset::name)] = {};

    ImGui::Separator();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s", loc(TXT_ui_presets));
    ImGui::SameLine();
    if ( gui_small_icon_button("add_preset", GuiIcon_ADD, "+") && presets.size() < MAX_BRUSH_PRESETS ) {
        begin_edit();
        int n = 0;
        for (const BrushPreset& preset : presets) { n += preset.kind == kind; }
        presets.emplace_back();
        NamedBrushPreset* p = &presets.back();
        snprintf(p->name, sizeof(p->name), "%s %d", kind == BrushEnum_PEN ? loc(TXT_pen_name) : loc(TXT_eraser_name), n + 1);
        preset_capture(milton, p, kind);
        p->corner_radius = milton->brushes[kind].corner_radius;
        p->bitmap_pattern = bitmap_enabled ? library.bitmap_patterns[kind] : 0;
        p->bitmap_spacing = library.bitmap_spacing[kind];
        p->bristles = library.bristles;
        p->bristle_overlap = p->shape == BrushShape_BRISTLE && library.bristle_overlap;
    }
    if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_new_preset_from_the_current_settings)); }
    ImGui::SameLine();
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x);
    gui_brush_preview_slider(milton->settings, true);
    ImGui::PopItemWidth();

    const ImGuiStyle& st = ImGui::GetStyle();
    const f32 small_w = ImGui::GetFrameHeight();
    const f32 buttons_w = 3 * (small_w + st.ItemSpacing.x);
    const f32 pad = floorf(3 * milton->gui->scale);
    const f32 controls_height = 2 * small_w + pad;
    const i32 preview_size = milton->settings->brush_preview_size;
    const f32 side = preview_size == BRUSH_PREVIEW_FIT ? controls_height : floorf(preview_size * milton->gui->scale);
    int to_remove = -1;
    for ( int i = 0; i < (int)presets.size(); ++i ) {
        NamedBrushPreset* p = &presets[i];
        if ( p->kind != kind || (p->bitmap_pattern && !bitmap_enabled) ) { continue; }
        ImGui::PushID(i);
        const bool preview = side > 0 && !p->bitmap_pattern;
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const f32 available = ImGui::GetContentRegionAvail().x;
        const ImVec2 end = origin + ImVec2(available, max(side, controls_height) + 2 * pad);
        bool use_stamp = false;
        f32 w = max(available - buttons_w, small_w);
        if ( preview ) {
            const f32 border_alpha = milton->settings->light_theme ? 0.45f : 0.8f;
            ImGui::GetWindowDrawList()->AddRect(origin, end, ImGui::GetColorU32(ImVec4(0, 0, 0, border_alpha)));
            ImGui::SetCursorScreenPos(origin + ImVec2(pad, floorf((end.y - origin.y - side) * 0.5f)));
            use_stamp = gui_preset_preview(i, *p, side);
            ImGui::SetCursorScreenPos(origin + ImVec2(side + 2 * pad, pad));
            w = available - side - small_w - 4 * pad;
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(pad, pad));
        }
        if ( rename_idx == i ) {
            if ( rename_grace == 2 ) { ImGui::SetKeyboardFocusHere(); }
            ImGui::PushItemWidth(w);
            bool done = ImGui::InputText("##rename", rename_buffer, sizeof(rename_buffer), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            ImGui::PopItemWidth();
            if ( rename_grace > 0 ) { --rename_grace; }
            else if ( !ImGui::IsItemActive() ) { done = true; }
            if ( done ) {
                begin_edit();
                snprintf(p->name, sizeof(p->name), "%s", rename_buffer[0] ? rename_buffer : loc(TXT_ui_preset));
                rename_idx = -1;
            }
        }
        else {
            bool selected;
            if ( preview ) {
                ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, 0.5f));
                ImGui::PushStyleColor(ImGuiCol_Button, st.Colors[ImGuiCol_FrameBg]);
                selected = ImGui::Button(p->name, ImVec2(w, small_w));
                ImGui::PopStyleColor();
                ImGui::PopStyleVar();
            } else {
                ImGui::AlignTextToFramePadding();
                selected = ImGui::Selectable(p->name, false, 0, ImVec2(w, 0));
            }
            if ( selected || use_stamp ) {
                i32& pattern = library.bitmap_patterns[kind];
                f32& spacing = library.bitmap_spacing[kind];
                const i32 previous_pattern = pattern;
                const f32 previous_spacing = spacing;
                const SpeckleMap previous_map = library.bristles;
                const bool previous_overlap = library.bristle_overlap;
                if ( p->shape == BrushShape_BRISTLE ) {
                    library.bristles = p->bristles;
                    library.bristle_overlap = p->bristle_overlap;
                }
                if ( bitmap_enabled ) {
                    pattern = p->bitmap_pattern;
                    spacing = p->bitmap_spacing;
                }
                if ( (pattern == previous_pattern && spacing == previous_spacing
                      && previous_overlap == library.bristle_overlap && speckle_map_equal(previous_map, library.bristles)) || gui_save_brush_library(library) ) {
                    preset_apply(milton, p, p->corner_radius);
                    milton->gui->flags |= (i32)MiltonGuiFlags_SHOWING_PREVIEW;
                } else {
                    pattern = previous_pattern;
                    spacing = previous_spacing;
                    library.bristles = previous_map;
                    library.bristle_overlap = previous_overlap;
                }
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip(loc(TXT_ui_use_s), p->name); }
        }
        ImGui::SameLine();
        if ( gui_small_icon_button("rename", GuiIcon_RENAME, "r") ) {
            memcpy(rename_buffer, p->name, sizeof(rename_buffer));
            rename_idx = i;
            rename_grace = 2;
        }
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_rename)); }
        if ( preview ) {
            ImGui::SetCursorScreenPos(end - ImVec2(2 * (small_w + pad), small_w + pad));
        } else { ImGui::SameLine(); }
        if ( gui_small_icon_button("save", GuiIcon_SAVE, "s") ) {
            begin_edit();
            preset_capture(milton, p, kind);
            p->corner_radius = milton->brushes[kind].corner_radius;
            p->bitmap_pattern = bitmap_enabled ? library.bitmap_patterns[kind] : 0;
            p->bitmap_spacing = library.bitmap_spacing[kind];
            p->bristles = library.bristles;
            p->bristle_overlap = p->shape == BrushShape_BRISTLE && library.bristle_overlap;
        }
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_save_the_current_settings_to_this_preset)); }
        ImGui::SameLine();
        if ( gui_small_icon_button("delete", GuiIcon_TRASH, "-") ) { to_remove = i; }
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_delete)); }
        if ( preview ) {
            ImGui::PopStyleVar();
            ImGui::SetCursorScreenPos(origin);
            ImGui::Dummy(end - origin);
        }
        ImGui::PopID();
    }
    if ( to_remove >= 0 ) {
        begin_edit();
        presets.erase(presets.begin() + to_remove);
        rename_idx = -1;
    }
    if ( changed && !gui_save_brush_library(library) ) { presets = std::move(previous); }
}
// Returns the height of the window.
i32
gui_brush_window(MiltonInput* input, PlatformState* platform, Milton* milton, PlatformSettings* prefs, b32 reset_gui)
{
    MiltonGui* gui = milton->gui;
    GuiPanePlacement& placement = gui->panes[GuiPane_TOOL_OPTIONS];
    const bool membrane = milton->current_mode == MiltonMode::MEMBRANE;
    if ( !current_mode_is_for_drawing(milton) && milton->current_mode != MiltonMode::FILL && !membrane ) {
        placement.height = 0.0f;
        return 0;
    }
    const f32 s = gui->scale;
    gui_tools_window(input, platform, milton);
    const f32 menu_top = gui->menu_visible ? ImGui::GetFrameHeight() : 0.0f;
    const ImRect rect = gui_tool_pane_rect(gui, GuiPane_TOOL_OPTIONS, (f32)gui_menu_bar_height(s), menu_top + s*6);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(s*6, s*4));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(s*6, s*3));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(s*4, s*2));

    const char* title = loc(TXT_brush_options);
    switch ( milton->current_mode ) {
        case MiltonMode::PEN:                 title = loc(TXT_ui_tool_options_brush);  break;
        case MiltonMode::ERASER:              title = loc(TXT_ui_tool_options_eraser); break;
        case MiltonMode::LIQUEFY:             title = loc(TXT_ui_tool_options_liquefy); break;
        case MiltonMode::BLUR:                title = loc(TXT_ui_tool_options_blur);   break;
        case MiltonMode::PRIMITIVE_LINE:      title = loc(TXT_ui_tool_options_line);   break;
        case MiltonMode::PRIMITIVE_RECTANGLE: title = loc(TXT_ui_tool_options_rect);   break;
        case MiltonMode::PRIMITIVE_GRID:      title = loc(TXT_ui_tool_options_grid);   break;
        case MiltonMode::FILL:                title = loc(TXT_ui_tool_options_fill);   break;
        case MiltonMode::MEMBRANE:          title = loc(TXT_ui_tool_options_membrane); break;
        default: break;
    }
    if ( selection_lasso_armed(milton) ) { title = loc(TXT_ui_tool_options_lasso); }
    char title_id[64];
    snprintf(title_id, sizeof(title_id), "%s###brush_options", title);

    const bool open = gui_begin_docked_panel(title_id, rect.Min, rect.GetSize(), &gui->tool_options_collapsed,
                                             true, gui, GuiPane_TOOL_OPTIONS, platform);
    placement.height = ImGui::GetWindowHeight();
    const i32 window_height = (i32)placement.height;
    if ( prefs ) { prefs->tool_options_collapsed = gui->tool_options_collapsed; }
    if ( open ) {
        if ( milton->current_mode == MiltonMode::LIQUEFY ) {
            ImGui::PushItemWidth(s*110);
            i32 radius = milton_get_brush_radius(milton);
            if ( ImGui::SliderInt(loc(TXT_brush_size), &radius, 1, MILTON_MAX_BRUSH_SIZE) ) {
                milton_set_brush_size(milton, radius);
            }
            ImGui::SliderInt(loc(TXT_ui_strength), &milton->liquefy_strength, 0, 100, "%d%%");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_push_strength_at_the_center_fading_smoothly));
            }
            ImGui::Checkbox(loc(TXT_ui_all_visible_layers), &milton->liquefy_all_layers);
            bool fast_preview = milton->settings->liquefy_fast_preview != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_fast_preview), &fast_preview) ) {
                milton->settings->liquefy_fast_preview = fast_preview;
                if ( !fast_preview ) { gpu_clear_liquefy_preview(milton->renderer); }
                milton_settings_save(milton->settings);
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_warp_the_last_completed_canvas_while_dragging));
            }
            ImGui::PopItemWidth();
            ImGui::End();
            ImGui::PopStyleVar(3);
            return window_height;
        }
        if ( membrane || selection_lasso_armed(milton) ) {
            const bool selected = selection_region(milton) != NULL;
            if ( !selected ) { ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f); }
            if ( ImGui::Button(loc(TXT_ui_invert), ImVec2(ImGui::GetContentRegionAvail().x, 0)) && selected ) {
                selection_command(milton, SelCmd_INVERT);
            }
            if ( !selected ) { ImGui::PopStyleVar(); }
            if ( ImGui::IsItemHovered() ) {
                char key[64] = {};
                const Binding* invert = &milton->settings->bindings.bindings[Action_SELECT_INVERT];
                if ( invert->bound_key ) { hotkey_label(invert, key, sizeof(key)); }
                ImGui::SetTooltip("%s%s%s", selected ? loc(TXT_ui_invert_selection_within_the_current_view) : loc(TXT_ui_needs_an_active_selection),
                                  key[0] ? "  " : "", key);
            }
        }
        if ( membrane ) {
            const f32 gap = ImGui::GetStyle().ItemSpacing.x;
            const f32 width = floorf((ImGui::GetContentRegionAvail().x - gap)*0.5f);
            if ( ImGui::Button(loc(TXT_ui_grow), ImVec2(width, 0)) ) { selection_command(milton, SelCmd_MEMBRANE_GROW); }
            ImGui::SameLine();
            if ( ImGui::Button(loc(TXT_ui_shrink), ImVec2(width, 0)) ) { selection_command(milton, SelCmd_MEMBRANE_SHRINK); }
            ImGui::PushItemWidth(-FLT_MIN);
            ImGui::TextUnformatted(loc(TXT_ui_wrap_tension));
            ImGui::SliderInt("##membrane_tension", &gui->membrane_tension, 0, 100, "%d%%");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_higher_tension_bridges_more_valleys_between_strokes));
            }
            ImGui::TextUnformatted(loc(TXT_ui_outside_pressure));
            ImGui::SliderInt("##membrane_outside_pressure", &gui->membrane_outside_pressure, 0, 100, "%d%%");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_seal_narrow_breaks_in_the_ink_higher));
            }
            ImGui::TextUnformatted(loc(TXT_ui_result_smoothness));
            ImGui::SliderInt("##membrane_smoothness", &gui->membrane_smoothness, 0, 100, "%d%%");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_fit_a_smoother_vector_outline_to_the));
            }
            ImGui::TextUnformatted(loc(TXT_ui_click_gap));
            ImGui::SliderInt("##membrane_gap", &gui->membrane_gap, 0, 24, "%d px");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_close_small_gaps_when_clicking_an_enclosed));
            }
            ImGui::TextUnformatted(loc(TXT_ui_offset));
            ImGui::SliderInt("##membrane_step", &gui->membrane_step, 1, 16, "%d px");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_grow_or_shrink_by_this_many_screen));
            }
            ImGui::PopItemWidth();
            ImGui::End();
            ImGui::PopStyleVar(3);
            return window_height;
        }
        if ( selection_lasso_armed(milton) ) {
            bool whole = milton->settings->lasso_whole != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_select_whole_strokes), &whole) ) { milton->settings->lasso_whole = whole ? 1 : 0; milton_settings_save(milton->settings); }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_transform_entire_strokes_instead_of_cutting_them)); }
            ImGui::End();
            ImGui::PopStyleVar(3);
            return window_height;
        }
        if ( milton->current_mode == MiltonMode::FILL ) {
            const bool has_selection = selection_region(milton) != NULL;
            const Binding* fill_key = &milton->settings->bindings.bindings[Action_MODE_FILL];
            char key[64];
            hotkey_label(fill_key, key, sizeof(key));
            ImGui::Text(loc(TXT_ui_hotkey_s), fill_key->bound_key == Binding::UNBOUND ? loc(TXT_ui_unbound) : key);
            if ( !has_selection ) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
                ImGui::TextWrapped("%s", loc(TXT_ui_fill_can_only_be_used_when_there));
                ImGui::PopStyleColor();
            }
            if ( !has_selection ) { ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f); }
            if ( gui_icon_button("fill_selection", GuiIcon_FILL, loc(TXT_ui_fill), ImVec2(ImGui::GetContentRegionAvail().x, s*24), s*20)
                 && has_selection ) {
                selection_command(milton, SelCmd_FILL);
            }
            if ( !has_selection ) { ImGui::PopStyleVar(); }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", has_selection ? loc(TXT_ui_fill_the_selection_with_the_current_colour)
                                                : loc(TXT_ui_needs_an_active_selection));
            }
            ImGui::PushItemWidth(s*110);
            float opacity = milton->settings->fill_opacity * 100.0f;
            if ( ImGui::SliderFloat(loc(TXT_ui_fill_opacity), &opacity, 1, 100, "%.0f%%") ) {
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
                ImGui::SetTooltip("%s", loc(TXT_ui_fill_without_exceeding_the_opacity_already_on));
            }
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
            ImGui::SliderFloat(blur ? loc(TXT_ui_strength) : loc(TXT_opacity), &mut_alpha, 1, 100, "%.0f%%");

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
            if ( ImGui::Checkbox(loc(TXT_ui_opacity_smoothing_mode), &opacity_smoothing) ) {
                milton->settings->blur_opacity_smoothing = opacity_smoothing ? 1 : 0;
                milton_settings_save(milton->settings);
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::BeginTooltip();
                const ImVec4 highlight = milton->settings->light_theme ? ImVec4(0.65f, 0.25f, 0.02f, 1)
                                                                      : ImVec4(1, 0.68f, 0.26f, 1);
                ImGui::TextColored(highlight, "%s", loc(TXT_experimental));
                ImGui::TextUnformatted(loc(TXT_ui_moves_paint_opacity_toward_the_most_common));
                ImGui::EndTooltip();
            }
            if ( !opacity_smoothing ) {
                bool spectral = milton->settings->blur_spectral_mixing != 0;
                if ( ImGui::Checkbox(loc(TXT_ui_spectral_mixing), &spectral) ) {
                    milton->settings->blur_spectral_mixing = spectral;
                    milton_settings_save(milton->settings);
                }
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("%s", loc(TXT_ui_mix_nearby_colors_like_pigments_blue_and));
                }
            }
            Brush* brush = &milton->brushes[BrushEnum_BLUR];
            bool size_pressure = brush->pressure_size != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_size_from_pressure), &size_pressure) ) {
                brush->pressure_size = size_pressure;
            }
            if ( size_pressure ) {
                float minimum = brush->pressure_size_min * 100.0f;
                if ( ImGui::SliderFloat(loc(TXT_ui_min_size), &minimum, 0, 100, "%.0f%%") ) {
                    brush->pressure_size_min = minimum / 100.0f;
                }
            }
            ImGui::Checkbox(loc(TXT_ui_strength_from_pressure), &milton->blur_pressure_opacity);
            bool continuous = milton->settings->blur_continuous != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_continuous), &continuous) ) {
                milton->settings->blur_continuous = continuous ? 1 : 0;
                milton_settings_save(milton->settings);
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_keep_applying_the_current_blur_mode_where));
            }
            if ( continuous ) {
                float rate = clamp(milton->settings->blur_continuous_rate, 1.0f, 30.0f);
                if ( ImGui::SliderFloat(loc(TXT_ui_rate), &rate, 1.0f, 30.0f, "%.0f / s") ) {
                    milton->settings->blur_continuous_rate = clamp(rate, 1.0f, 30.0f);
                }
                if ( ImGui::IsItemDeactivatedAfterEdit() ) { milton_settings_save(milton->settings); }
            }
        }

        if ( milton->current_mode == MiltonMode::PEN || milton->current_mode == MiltonMode::ERASER ) {
            Brush* shape_brush = &milton->brushes[milton_get_brush_enum(milton)];
            bool size_pressure = shape_brush->pressure_size != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_size_from_pressure), &size_pressure) ) {
                shape_brush->pressure_size = size_pressure ? 1 : 0;
            }
            if ( size_pressure ) {
                f32 min_percent = shape_brush->pressure_size_min * 100.0f;
                if ( ImGui::SliderFloat(loc(TXT_ui_min_size), &min_percent, 0.0f, 100.0f, "%.0f%%") ) {
                    shape_brush->pressure_size_min = clamp(min_percent, 0.0f, 100.0f) / 100.0f;
                }
            }
            BrushLibrary& library = milton->brush_library ? *milton->brush_library : user_brush_library();
            const int brush_kind = milton_get_brush_enum(milton);
            i32& pattern = library.bitmap_patterns[brush_kind];
            const bool bitmap_enabled = milton->settings->enable_bitmap_brushes != 0;
            constexpr int bitmap_type = BrushShape_COUNT;
            int shape = bitmap_enabled && pattern ? bitmap_type : shape_brush->shape;
            const bool pen = brush_kind == BrushEnum_PEN;
            const char* shapes[] = {loc(TXT_ui_round), loc(TXT_switch_to_primitive_rectangle), loc(TXT_ui_bristle), loc(TXT_ui_bitmap)};
            const char* eraser_shapes[] = {loc(TXT_ui_round), loc(TXT_switch_to_primitive_rectangle), loc(TXT_ui_bitmap)};
            if ( !pen && shape == bitmap_type ) { shape = 2; }
            const int shape_count = (pen ? 3 : 2) + (bitmap_enabled ? 1 : 0);
            if ( ImGui::Combo(loc(TXT_ui_brush_type), &shape, pen ? shapes : eraser_shapes, shape_count) ) {
                if ( !pen && shape == 2 ) { shape = bitmap_type; }
                const i32 next_pattern = shape == bitmap_type ? (library.patterns.empty() ? -1 : 1) : 0;
                if ( !bitmap_enabled || gui_select_bitmap_pattern(library, pattern, next_pattern) ) {
                    shape_brush->shape = shape == bitmap_type ? BrushShape_ROUND : shape;
                }
            }
            const bool bitmap_selected = bitmap_enabled && pattern;
            const bool bristle = pen && !bitmap_selected && shape_brush->shape == BrushShape_BRISTLE;
            if ( bitmap_selected ) {
                ImGui::Separator();
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.68f, 0.26f, 1.0f));
                ImGui::TextWrapped("%s", loc(TXT_ui_experimental_bitmap_brush));
                ImGui::TextWrapped("%s", loc(TXT_ui_very_expensive_to_render));
                ImGui::PopStyleColor();
                ImGui::Separator();
                f32& spacing = library.bitmap_spacing[brush_kind];
                ImGui::SliderFloat(loc(TXT_ui_spacing), &spacing, BITMAP_SPACING_MIN, BITMAP_SPACING_MAX, "%.2f%%");
                if ( ImGui::IsItemDeactivatedAfterEdit() ) { gui_save_brush_library(library); }
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("%s", loc(TXT_ui_stamp_spacing_relative_to_the_full_pressure));
                }
            } else if ( bristle ) {
                if ( ImGui::Checkbox(loc(TXT_ui_bristle_overlap), &library.bristle_overlap) ) {
                    if ( !gui_save_brush_library(library) ) { library.bristle_overlap = !library.bristle_overlap; }
                }
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("%s", loc(TXT_ui_let_bristles_build_up_opacity_within_a));
                }
                gui_spkl_controls(milton, library, s);
            }
            if ( bristle || (!bitmap_selected && shape_brush->shape == BrushShape_RECTANGLE) ) {
                f32 aspect_percent = shape_brush->shape_aspect * 100.0f;
                if ( ImGui::SliderFloat(loc(TXT_ui_aspect), &aspect_percent, 5.0f, 100.0f, "%.0f%%") ) {
                    shape_brush->shape_aspect = clamp(aspect_percent, 5.0f, 100.0f) / 100.0f;
                }
                shape_brush->shape_aspect = clamp(shape_brush->shape_aspect, 0.05f, 1.0f);
                if ( !bristle ) {
                    f32 corner_percent = shape_brush->corner_radius * 100.0f;
                    if ( ImGui::SliderFloat(loc(TXT_ui_corner_radius), &corner_percent, 0.0f, 100.0f, "%.0f%%") ) {
                        shape_brush->corner_radius = corner_percent / 100.0f;
                        gui->flags |= MiltonGuiFlags_SHOWING_PREVIEW;
                    }
                    if ( ImGui::IsItemHovered() ) {
                        ImGui::SetTooltip("%s", loc(TXT_ui_rounds_the_four_corners_0_keeps_a));
                    }
                }
            }
            if ( bitmap_selected || bristle || shape_brush->shape == BrushShape_RECTANGLE ) {
                bool tilt = shape_brush->tilt_angle != 0;
                if ( ImGui::Checkbox(loc(TXT_ui_tilt_rotates_tip), &tilt) ) {
                    shape_brush->tilt_angle = tilt ? 1 : 0;
                }
                const f32 max_angle = bristle ? 360.0f : 180.0f;
                ImGui::SliderFloat(tilt ? loc(TXT_ui_angle_offset) : loc(TXT_ui_angle), &shape_brush->shape_angle, 0.0f, max_angle, "%.0f deg");
                shape_brush->shape_angle = clamp(shape_brush->shape_angle, 0.0f, max_angle);
            }
            if ( bitmap_selected ) { gui_brush_patterns(library, pattern, s); }
        }

        if ( milton->current_mode == MiltonMode::PRIMITIVE_GRID ) {
            ImGui::SliderInt(loc(TXT_grid_columns), &milton->grid_columns, 1, MILTON_MAX_GRID_SIZE);
            ImGui::SliderInt(loc(TXT_grid_rows), &milton->grid_rows, 1, MILTON_MAX_GRID_SIZE);
        }

        if ( !cut_eraser ) {
            int brush_enum = milton_get_brush_enum(milton);
            const bool bitmap = milton->settings->enable_bitmap_brushes
                             && (brush_enum == BrushEnum_PEN || brush_enum == BrushEnum_ERASER)
                             && milton->brush_library && milton->brush_library->bitmap_patterns[brush_enum];
            if ( bitmap ) {
                milton->working_stroke.flags &= ~StrokeFlag_DISTANCE_TO_OPACITY;
            } else {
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
                    ImGui::SetTooltip("%s", loc(TXT_ui_overlaps_don_t_build_up_past_the));
                }
            }
            }
        }

        if ( milton->working_stroke.flags & StrokeFlag_ERASER ) {
            bool cut = milton->settings->eraser_cut != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_cut_strokes), &cut) ) {
                milton->settings->eraser_cut = cut ? 1 : 0;
                milton_settings_save(milton->settings);
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_splits_strokes_along_the_eraser_path_instead));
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

        gui_presets_section(milton);

        ImVec2 pos  = ImGui::GetWindowPos();
        ImVec2 size_w = ImGui::GetWindowSize();
        if ( gui->flags & MiltonGuiFlags_SHOWING_PREVIEW ) {
            gui->preview_pos = {
                (i32)(pos.x + size_w.x + milton_get_brush_radius(milton)),
                (i32)(pos.y),
            };
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);

    return window_height;
}
