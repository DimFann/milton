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
    if ( ImGui::Begin("Tools", NULL, flags) ) {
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
            if ( hovered && !held ) { ImGui::SetTooltip("Drag to an edge or just inside the docked panes"); }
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
            { TXT_switch_to_brush,               Action_MODE_PEN,                 MiltonMode::PEN,                 "Brush",  GuiIcon_BRUSH },
            { TXT_switch_to_eraser,              Action_MODE_ERASER,              MiltonMode::ERASER,              "Eraser", GuiIcon_ERASE },
            { TXT_Action_MODE_BLUR,              Action_MODE_BLUR,                MiltonMode::BLUR,                "Blur",   GuiIcon_BLUR  },
            { TXT_switch_to_primitive_line,      Action_MODE_PRIMITIVE_LINE,      MiltonMode::PRIMITIVE_LINE,      "Line",   GuiIcon_LINE  },
            { TXT_switch_to_primitive_rectangle, Action_MODE_PRIMITIVE_RECTANGLE, MiltonMode::PRIMITIVE_RECTANGLE, "Rect",   GuiIcon_RECT  },
            { TXT_switch_to_primitive_grid,      Action_MODE_PRIMITIVE_GRID,      MiltonMode::PRIMITIVE_GRID,      "Grid",   GuiIcon_GRID  },
            { TXT_Action_MODE_FILL,              Action_MODE_FILL,                MiltonMode::FILL,                "Fill",   GuiIcon_FILL  },
            { TXT_Action_MODE_MEMBRANE,          Action_MODE_MEMBRANE,            MiltonMode::MEMBRANE,          "Membrane", GuiIcon_MEMBRANE },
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

// Compact options for the selected tool sit next to the toolbar.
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

    const char* title = "Brush Options";
    switch ( milton->current_mode ) {
        case MiltonMode::PEN:                 title = "Tool Options (Brush)";  break;
        case MiltonMode::ERASER:              title = "Tool Options (Eraser)"; break;
        case MiltonMode::BLUR:                title = "Tool Options (Blur)";   break;
        case MiltonMode::PRIMITIVE_LINE:      title = "Tool Options (Line)";   break;
        case MiltonMode::PRIMITIVE_RECTANGLE: title = "Tool Options (Rect)";   break;
        case MiltonMode::PRIMITIVE_GRID:      title = "Tool Options (Grid)";   break;
        case MiltonMode::FILL:                title = "Tool Options (Fill)";   break;
        case MiltonMode::MEMBRANE:          title = "Tool Options (Membrane)"; break;
        default: break;
    }
    if ( selection_lasso_armed(milton) ) { title = "Tool Options (Lasso)"; }
    char title_id[64];
    snprintf(title_id, sizeof(title_id), "%s###brush_options", title);

    const bool open = gui_begin_docked_panel(title_id, rect.Min, rect.GetSize(), &gui->tool_options_collapsed,
                                             true, gui, GuiPane_TOOL_OPTIONS, platform);
    placement.height = ImGui::GetWindowHeight();
    const i32 window_height = (i32)placement.height;
    if ( prefs ) { prefs->tool_options_collapsed = gui->tool_options_collapsed; }
    if ( open ) {
        if ( membrane ) {
            const f32 gap = ImGui::GetStyle().ItemSpacing.x;
            const f32 width = floorf((ImGui::GetContentRegionAvail().x - gap)*0.5f);
            if ( ImGui::Button("Grow", ImVec2(width, 0)) ) { selection_command(milton, SelCmd_MEMBRANE_GROW); }
            ImGui::SameLine();
            if ( ImGui::Button("Shrink", ImVec2(width, 0)) ) { selection_command(milton, SelCmd_MEMBRANE_SHRINK); }
            ImGui::PushItemWidth(-FLT_MIN);
            ImGui::TextUnformatted("Wrap tension");
            ImGui::SliderInt("##membrane_tension", &gui->membrane_tension, 0, 100, "%d%%");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Higher tension bridges more valleys between strokes when you drag a loop. Zero follows the artwork closely.");
            }
            ImGui::TextUnformatted("Outside pressure");
            ImGui::SliderInt("##membrane_outside_pressure", &gui->membrane_outside_pressure, 0, 100, "%d%%");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Seal narrow breaks in the ink. Higher settings also round the outer edge after wrapping.");
            }
            ImGui::TextUnformatted("Result smoothness");
            ImGui::SliderInt("##membrane_smoothness", &gui->membrane_smoothness, 0, 100, "%d%%");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Fit a smoother vector outline to the next selection or offset. Zero keeps the exact raster contour.");
            }
            ImGui::TextUnformatted("Click gap");
            ImGui::SliderInt("##membrane_gap", &gui->membrane_gap, 0, 24, "%d px");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Close small gaps when clicking an enclosed area. Zero keeps gaps open.");
            }
            ImGui::TextUnformatted("Offset");
            ImGui::SliderInt("##membrane_step", &gui->membrane_step, 1, 16, "%d px");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Grow or shrink by this many screen pixels at the current zoom.");
            }
            ImGui::PopItemWidth();
            ImGui::End();
            ImGui::PopStyleVar(3);
            return window_height;
        }
        if ( selection_lasso_armed(milton) ) {
            bool whole = milton->settings->lasso_whole != 0;
            if ( ImGui::Checkbox("Select whole strokes", &whole) ) { milton->settings->lasso_whole = whole ? 1 : 0; milton_settings_save(milton->settings); }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Transform entire strokes instead of cutting them at the selection boundary"); }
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
