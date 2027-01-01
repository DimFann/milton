test_panel_docking()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = ImVec2(1000, 700);
    io.Fonts->AddFontDefault();
    io.Fonts->Build();

    MiltonGui gui = {};
    gui.scale = 1;
    GuiPanePlacement& pane = gui.panes[GuiPane_COLOR];
    b32 collapsed = false;
    auto frame = [&](f32 x, f32 y, bool down) {
        io.MousePos = ImVec2(x, y);
        io.MouseDown[0] = down;
        ImGui::NewFrame();
        const ImVec2 pos = pane.side == GuiDock_FLOATING
                           ? ImVec2(pane.position.x, pane.position.y)
                           : ImVec2(gui_dock_pane_x(&gui, pane.side, io.DisplaySize.x, 240), 0);
        gui_begin_docked_panel("Color", pos, ImVec2(240, 240), &collapsed, false, &gui);
        ImGui::End();
        const bool highlighted = ImGui::GetForegroundDrawList()->VtxBuffer.Size > 0;
        ImGui::Render();
        return highlighted;
    };

    frame(800, 8, false);
    frame(800, 8, true);
    frame(800, 8, true);
    frame(800, 8, false);
    bool passed = collapsed && pane.side == GuiDock_RIGHT;
    frame(800, 8, true);
    // A normal drag takes several input frames to cross the drag threshold.
    frame(799, 8, true);
    frame(797, 9, true);
    passed = !frame(500, 200, true) && passed;
    frame(500, 200, false);
    passed = passed && collapsed && pane.side == GuiDock_FLOATING
             && pane.position.x == 460 && pane.position.y == 192;

    frame(500, 200, false);
    frame(500, 200, true);
    frame(499, 200, true);
    frame(497, 201, true);
    // The left dock is inset by the toolbar. Neither the pointer nor the pane
    // needs to reach the outside of the application.
    const f32 left_drop = gui_dock_pane_x(&gui, GuiDock_LEFT, io.DisplaySize.x, 240) + 40 + 20;
    passed = frame(left_drop, 200, true) && passed;
    frame(left_drop, 200, false);
    passed = passed && collapsed && pane.side == GuiDock_LEFT
             && gui.panes[GuiPane_LAYERS].side == GuiDock_RIGHT;

    const f32 left_title = gui_dock_pane_x(&gui, GuiDock_LEFT, io.DisplaySize.x, 240) + 40;
    frame(left_title, 8, false);
    frame(left_title, 8, true);
    // The pane's right edge is twenty pixels from the screen edge, but the pointer is far inside.
    const f32 right_drop = gui_dock_pane_x(&gui, GuiDock_RIGHT, io.DisplaySize.x, 240) + 40 - 20;
    passed = frame(right_drop, 200, true) && passed;
    frame(right_drop, 200, false);
    passed = passed && pane.side == GuiDock_RIGHT;
    pane.side = GuiDock_LEFT;

    Milton milton = {};
    milton.gui = &gui;
    MiltonInput input = {};
    auto toolbar_frame = [&](f32 x, bool down) {
        io.MousePos = ImVec2(x, 8);
        io.MouseDown[0] = down;
        ImGui::NewFrame();
        gui_tools_window(&input, NULL, &milton);
        ImGui::Render();
    };
    toolbar_frame(12, false);
    toolbar_frame(12, true);
    toolbar_frame(980, true);
    toolbar_frame(980, false);
    passed = passed && gui.toolbar_on_right && !gui.toolbar_dragging;

    gui.panel_width = 240;
    passed = passed && gui_dock_pane_x(&gui, GuiDock_RIGHT, io.DisplaySize.x, 240)
                       + 240 == gui_toolbar_x(&gui, io.DisplaySize.x);
    toolbar_frame(980, false);
    toolbar_frame(980, true);
    toolbar_frame(745, true);
    toolbar_frame(745, false);
    passed = passed && gui.toolbar_on_right && gui.panes[GuiPane_LAYERS].side == GuiDock_OUTER_RIGHT
             && gui_toolbar_x(&gui, io.DisplaySize.x) + kToolsPanelWidth == 760;
    toolbar_frame(740, false);
    toolbar_frame(740, true);
    toolbar_frame(980, true);
    toolbar_frame(980, false);
    passed = passed && gui.panes[GuiPane_LAYERS].side == GuiDock_RIGHT
             && gui_toolbar_x(&gui, io.DisplaySize.x) == io.DisplaySize.x - kToolsPanelWidth;
    gui_anchor_picker_top_right(&gui, (i32)io.DisplaySize.x);
    passed = passed && gui.picker.panel_left == 0 && gui.picker.panel_right == 240;
    const f32 options_x = gui_tool_options_x(&gui, io.DisplaySize.x);
    passed = passed && options_x + GUI_TOOL_OPTIONS_WIDTH + 6
                       == gui_dock_pane_x(&gui, GuiDock_RIGHT, io.DisplaySize.x, 240);
    gui.visible = true;
    gui.picker.controls_height = 80;
    ColorButton swatch = {};
    gui.picker.color_buttons = &swatch;
    pane.side = GuiDock_FLOATING;
    pane.position = {750, 100};
    gui_anchor_picker_top_right(&gui, (i32)io.DisplaySize.x);
    const ImVec2 picker_pos((f32)gui.picker.panel_left, (f32)gui.picker_title_y);
    const Rect picker_bounds = get_bounds_for_picker_and_colors(&gui.picker);
    auto overlap_frame = [&](v2i mouse) {
        io.MousePos = ImVec2((f32)mouse.x, (f32)mouse.y);
        ImGui::NewFrame();
        gui_begin_docked_panel("Color###color_picker", picker_pos,
                               ImVec2(240, (f32)picker_bounds.bottom - picker_pos.y),
                               &gui.picker_collapsed, false, &gui);
        ImGuiWindow* color = ImGui::GetCurrentWindow();
        gui_draw_picker_contents(&input, &milton);
        ImGui::End();
        gui_begin_docked_panel("Docked layers", ImVec2(760, 0), ImVec2(240, 700),
                               &gui.layers_collapsed, false, &gui, GuiPane_LAYERS);
        ImGuiWindow* docked = ImGui::GetCurrentWindow();
        ImGui::End();

        const bool picker_input = gui_picker_pointer_passthrough(&gui, mouse);
        ImGui::Render();
        ImDrawData* draw_data = ImGui::GetDrawData();
        int color_order = -1;
        int dock_order = -1;
        for ( int i = 0; i < draw_data->CmdListsCount; ++i ) {
            if ( draw_data->CmdLists[i] == docked->DrawList ) { dock_order = i; }
            if ( draw_data->CmdLists[i] == color->DrawList ) {
                for ( const ImDrawCmd& cmd : color->DrawList->CmdBuffer ) {
                    if ( cmd.UserCallback ) { color_order = i; }
                }
            }
        }
        passed = passed && dock_order >= 0 && color_order > dock_order;
        return picker_input;
    };
    overlap_frame(gui.picker.center);
    passed = overlap_frame(gui.picker.center) && passed;
    passed = !overlap_frame({gui.picker.center.x, (i32)gui.picker.bounds.bottom + 10}) && passed;

    gui.toolbar_on_right = false;
    pane.side = GuiDock_RIGHT;
    frame(800, 8, false);
    frame(800, 8, true);
    passed = frame(55, 100, true) && passed;
    frame(55, 100, false);
    passed = passed && pane.side == GuiDock_OUTER_LEFT
             && gui_dock_pane_x(&gui, pane.side, io.DisplaySize.x, 240) == 0
             && gui_toolbar_x(&gui, io.DisplaySize.x) == 240
             && gui_tool_options_x(&gui, io.DisplaySize.x) == 240 + kToolsPanelWidth + 6;

    gui.panes[GuiPane_LAYERS].side = GuiDock_LEFT;
    const f32 left_inner = gui_dock_pane_x(&gui, GuiDock_LEFT, io.DisplaySize.x, 240);
    passed = passed && left_inner == 240 + kToolsPanelWidth
             && gui_tool_options_x(&gui, io.DisplaySize.x) == left_inner + 240 + 6;
    gui.panes[GuiPane_LAYERS].side = GuiDock_RIGHT;

    gui.toolbar_on_right = true;
    passed = passed && gui_dock_column(&gui, pane.side) == GuiDock_LEFT;
    gui.panes[GuiPane_LAYERS].side = GuiDock_FLOATING;
    gui.panes[GuiPane_BOOKMARKS].side = GuiDock_FLOATING;
    frame(40, 8, false);
    frame(40, 8, true);
    passed = frame(785, 100, true) && passed;
    frame(785, 100, false);
    const f32 toolbar_x = gui_toolbar_x(&gui, io.DisplaySize.x);
    passed = passed && pane.side == GuiDock_OUTER_RIGHT
             && gui_dock_pane_x(&gui, pane.side, io.DisplaySize.x, 240) == 760
             && toolbar_x + kToolsPanelWidth == 760
             && gui_tool_options_x(&gui, io.DisplaySize.x) + GUI_TOOL_OPTIONS_WIDTH + 6 == toolbar_x;

    gui.panes[GuiPane_LAYERS].side = GuiDock_RIGHT;
    const f32 right_inner = gui_dock_pane_x(&gui, GuiDock_RIGHT, io.DisplaySize.x, 240);
    passed = passed && right_inner + 240 == toolbar_x
             && gui_tool_options_x(&gui, io.DisplaySize.x) + GUI_TOOL_OPTIONS_WIDTH + 6 == right_inner;

    pane.side = GuiDock_FLOATING;
    pane.position = {15, 250};
    gui.panes[GuiPane_LAYERS].side = GuiDock_LEFT;
    gui_dock_toolbar(&gui, 255, io.DisplaySize.x);
    passed = passed && !gui.toolbar_on_right && pane.side == GuiDock_OUTER_LEFT
             && gui.panes[GuiPane_LAYERS].side == GuiDock_OUTER_LEFT
             && gui_toolbar_x(&gui, io.DisplaySize.x) == 240;
    gui_dock_toolbar(&gui, 15, io.DisplaySize.x);
    passed = passed && pane.side == GuiDock_LEFT
             && gui_dock_pane_x(&gui, GuiDock_LEFT, io.DisplaySize.x, 240) == kToolsPanelWidth;

    AnimationDock dock;
    gui.show_animation = true;
    gui.panes[GuiPane_COLOR].side = GuiDock_RIGHT;
    gui.panes[GuiPane_LAYERS].side = GuiDock_LEFT;
    gui.panes[GuiPane_COLOR].bottom = 480;
    gui.panes[GuiPane_LAYERS].bottom = 700;
    gui.panes[GuiPane_BOOKMARKS].bottom = 120;
    gui.panel_width = 300;
    auto panel_frame = [&](float x, float y, bool down) {
        io.MousePos = ImVec2(x,y);
        io.MouseDown[0] = down;
        ImGui::NewFrame();
        gui_begin_animation_panel("Animation dock test",&gui,dock,NULL);
        const ImRect bounds = ImGui::GetCurrentWindow()->Rect();
        ImGui::End();
        ImGui::Render();
        return bounds;
    };
    ImRect bounds = panel_frame(450,468,false);
    passed = passed && bounds.Min.x == kToolsPanelWidth+300 && bounds.Max.x == 700 && bounds.Max.y == 700;
    panel_frame(450,468,false);
    panel_frame(450,468,true);
    panel_frame(451,466,true);
    panel_frame(510,248,true);
    bounds = panel_frame(510,248,false);
    passed = passed && dock.floating && bounds.Min.y == 240 && bounds.Min.x == kToolsPanelWidth+360;
    panel_frame(510,248,false);
    panel_frame(510,248,true);
    panel_frame(480,468,true);
    passed = passed && ImGui::GetForegroundDrawList()->VtxBuffer.Size > 0;
    panel_frame(480,468,false);
    gui.panel_width = 240;
    bounds = panel_frame(480,468,false);
    passed = passed && !dock.floating && bounds.Min.x == kToolsPanelWidth+240 && bounds.Max.x == 760;

    // Short panes leave room underneath them. The full-height toolbar still limits the dock.
    gui.panes[GuiPane_COLOR].bottom = 460;
    gui.panes[GuiPane_LAYERS].bottom = 200;
    bounds = panel_frame(480,468,false);
    passed = passed && bounds.Min.x == kToolsPanelWidth && bounds.Max.x == 1000;
    gui.panes[GuiPane_LAYERS].side = GuiDock_OUTER_LEFT;
    bounds = panel_frame(480,468,false);
    passed = passed && bounds.Min.x == 240+kToolsPanelWidth && bounds.Max.x == 1000;
    gui.toolbar_on_right = true;
    gui.panes[GuiPane_LAYERS].side = GuiDock_LEFT;
    gui.panes[GuiPane_COLOR].side = GuiDock_OUTER_RIGHT;
    bounds = panel_frame(480,468,false);
    passed = passed && bounds.Min.x == 0 && bounds.Max.x == 760-kToolsPanelWidth;
    gui.panes[GuiPane_BOOKMARKS].side = GuiDock_RIGHT;
    gui.panes[GuiPane_BOOKMARKS].bottom = 461;
    bounds = panel_frame(480,468,false);
    passed = passed && bounds.Min.x == 0 && bounds.Max.x == 520-kToolsPanelWidth;

    AnimationTimeline timeline;
    passed = passed && timeline.zoom == 2.0f && timeline.playback_start == 0
             && timeline.playback_end == 24 && timeline.fps == 12 && timeline.new_length == 3;
    // The pointer coordinates below use the unscaled frame width.
    timeline.zoom = 1.0f;
    static Layer upper = {}, lower = {};
    upper.id = 4;
    lower.id = 7;
    upper.flags = lower.flags = LayerFlags_VISIBLE | LayerFlags_ANIMATION;
    upper.prev = &lower;
    timeline.layer = upper.id;
    float row_y = 0.5f;
    float cell = 3.8f;
    auto timeline_frame = [&](bool down) {
        io.MouseDown[0] = down;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20, 300));
        ImGui::SetNextWindowSize(ImVec2(700, 200));
        ImGui::Begin("Timeline test");
        ImVec2 start = ImGui::GetCursorScreenPos();
        gui_animation_grid(timeline, &upper, false);
        io.MousePos = ImVec2(start.x + (8+cell)*ImGui::GetFontSize()*1.45f,
                             start.y + row_y*ImGui::GetFrameHeight());
        ImGui::End();
        ImGui::Render();
    };
    timeline_frame(false);
    timeline_frame(false);
    timeline_frame(true);
    timeline_frame(false);
    passed = passed && timeline.frame == 4;
    // Zoom around a ruler point far enough from the origin to detect drift.
    cell = 12.1f;
    timeline_frame(false);
    io.AddMouseWheelEvent(0,1);
    timeline_frame(false);
    passed = passed && timeline.zoom > 1.0f;
    timeline_frame(true);
    timeline_frame(false);
    passed = passed && timeline.frame == 12;
    io.AddMouseWheelEvent(0,-1);
    timeline_frame(false);
    passed = passed && fabsf(timeline.zoom-1.0f) < 0.001f;
    cell = 3.8f;
    // The same pointer position selects the containing cell below the ruler.
    row_y = 2.25f;
    timeline_frame(false);
    timeline_frame(false);
    timeline_frame(true);
    timeline_frame(false);
    passed = passed && timeline.layer == upper.id && timeline.frame == 3;
    row_y = 2.8f;
    timeline_frame(false);
    timeline_frame(true);
    timeline_frame(false);
    passed = passed && timeline.layer == lower.id && timeline.frame == 3;
    timeline.playing = true;
    timeline.advance(2.5);
    passed = passed && timeline.frame == 9 && timeline.playing;
    timeline.loop = false;
    timeline.advance(10);
    passed = passed && timeline.frame == 23 && !timeline.playing;
    timeline.seek(23);
    timeline.loop = timeline.playing = true;
    timeline.advance(0.25);
    passed = passed && timeline.frame == 2 && timeline.playing;
    timeline.set_range_end(60);

    auto& blocks = timeline.keys[lower.id];
    timeline.seek(3);
    timeline.insert_frame(false);
    passed = passed && blocks.size() == 1 && !blocks[0].filled && blocks[0].end == 6;
    auto drag_frame = [&](float from, float to) {
        cell = from;
        timeline_frame(false);
        timeline_frame(false);
        cell = to;
        timeline_frame(true);
        timeline_frame(true);
        timeline_frame(false);
    };
    auto shift_drag = [&](float from, float to) {
        io.AddKeyEvent(ImGuiMod_Shift,true);
        drag_frame(from,to);
        io.AddKeyEvent(ImGuiMod_Shift,false);
    };
    // Drag each half-circle by its head, including across the opposite boundary.
    row_y = 0.5f;
    timeline.set_range_end(12);
    drag_frame(-0.25f,6.75f);
    passed = passed && timeline.playback_start == 7 && timeline.frame == 7
             && blocks[0].start == 3 && blocks[0].end == 6;
    drag_frame(12.25f,10.25f);
    passed = passed && timeline.playback_end == 10;
    timeline.seek(20);
    passed = passed && timeline.frame == 9;
    timeline.playing = true;
    timeline.advance(0.25);
    passed = passed && timeline.frame == 9 && timeline.playing;
    drag_frame(6.75f,14.75f);
    passed = passed && timeline.playback_start == 9 && timeline.playback_end == 10;
    drag_frame(8.75f,6.75f);
    drag_frame(10.25f,2.25f);
    passed = passed && timeline.playback_start == 7 && timeline.playback_end == 8 && timeline.frame == 7;
    row_y = 2.8f;
    drag_frame(1.5f,1.5f);
    passed = passed && timeline.edit_cell == 1 && timeline.frame == 7;
    timeline.set_range_start(0);
    timeline.set_range_end(60);
    timeline.seek(3);
    drag_frame(5.9f, 10.9f);
    passed = passed && blocks[0].end == 11;
    timeline.seek(6);
    timeline.split_frame(false);
    passed = passed && blocks.size() == 2 && blocks[0].end == 6 && blocks[1].start == 6
             && blocks[1].end == 11 && !blocks[1].filled;
    // Give the second block distinct content for the swap checks below.
    blocks[1].filled = true;
    shift_drag(6.1f, 8.1f);
    passed = passed && blocks[0].end == 8 && blocks[1].start == 8 && blocks[1].end == 11;
    drag_frame(4.5f, 9.5f);
    passed = passed && !blocks[0].filled && blocks[0].start == 3 && blocks[1].start == 8;
    shift_drag(4.5f, 9.5f);
    passed = passed && blocks[0].filled && blocks[0].start == 3 && blocks[0].end == 6
             && !blocks[1].filled && blocks[1].start == 6 && blocks[1].end == 11;
    timeline.original = blocks;
    timeline.source = 1;
    timeline.press = 6;
    timeline.handle = AnimationTimeline::Start;
    timeline.drag(2, true);
    passed = passed && blocks[0].end == 6 && blocks[1].start == 8 && animation_block_at(blocks,7) == -1;
    timeline.handle = AnimationTimeline::NoDrag;
    shift_drag(8.1f, 9.1f);
    passed = passed && blocks[0].end == 6 && blocks[1].start == 9;
    // Drag through the gap and past the previous edge. Only a new press can move it.
    shift_drag(9.1f, 4.1f);
    passed = passed && blocks[0].end == 6 && blocks[1].start == 6;
    shift_drag(6.1f, 4.1f);
    passed = passed && blocks[0].end == 4 && blocks[1].start == 4;
    drag_frame(5.5f, 14.5f);
    passed = passed && blocks[1].start == 13 && blocks[1].end == 20;
    shift_drag(3.9f, 22.9f);
    passed = passed && blocks[0].end == 13 && blocks[1].start == 13 && blocks[1].end == 20;

    // Full-cell handles on long holds, then swap across a gap in both directions.
    shift_drag(12.3f, 8.3f);
    shift_drag(13.7f, 15.7f);
    passed = passed && blocks[0].end == 9 && blocks[1].start == 15;
    shift_drag(17.5f, 5.5f);
    passed = passed && !blocks[0].filled && blocks[0].start == 3 && blocks[0].end == 8
             && blocks[1].filled && blocks[1].start == 8 && blocks[1].end == 14;
    drag_frame(10.5f, 16.5f);
    shift_drag(5.5f, 16.5f);
    passed = passed && blocks[0].filled && blocks[0].start == 9 && blocks[0].end == 15
             && !blocks[1].filled && blocks[1].start == 15 && blocks[1].end == 20;
    drag_frame(19.5f, 16.5f);
    drag_frame(16.7f, 17.7f);
    passed = passed && blocks[1].start == 15 && blocks[1].end == 18;
    timeline.seek(12);
    timeline.split_frame(false);
    const int split = timeline.frame;
    passed = passed && split == 12 && blocks.size() == 3 && blocks[0].start == 9
             && blocks[0].end == split && blocks[1].start == split && blocks[1].end == 15
             && blocks[0].filled && blocks[1].filled && blocks[2].start == 15;

    timeline.seek(14);
    timeline.split_frame(true);
    passed = passed && blocks[1].filled && blocks[1].end == 14 && !blocks[2].filled
             && blocks[2].end == 15 && blocks[3].start == 15;
    blocks = {{1,6,true}, {8,10,true}, {118,120,false}};
    timeline.new_length = 4;
    timeline.seek(3);
    timeline.insert_frame(true);
    passed = passed && timeline.frame == 6 && blocks[1].filled && blocks[1].end == 11
             && blocks[2].start == 11 && blocks[3].start == 121 && timeline.length == 123;
    timeline.insert_frame(false);
    passed = passed && timeline.frame == 11 && !blocks[2].filled && blocks[2].end == 15
             && blocks[3].start == 15 && blocks[4].end == 127;
    timeline.split_frame(false);
    passed = passed && blocks.size() == 5 && !timeline.can_split();
    animation_clear_selection(blocks);
    timeline.seek(0);
    timeline.insert_frame(true);
    passed = passed && blocks.size() == 5;
    timeline.insert_frame(false);
    passed = passed && blocks[0].end == 4 && blocks[1].start == 4 && blocks.back().end == 130;
    timeline.new_length = 1;
    timeline.insert_frame(false);
    timeline.split_frame(true);
    passed = passed && blocks.size() == 7 && blocks[1].end == 5 && !timeline.can_split();

    blocks = {{1,3,true}, {3,5,false}, {8,10,true}, {14,16,false}};
    drag_frame(1.5f,1.5f);
    io.AddKeyEvent(ImGuiMod_Shift,true);
    drag_frame(8.5f,8.5f);
    io.AddKeyEvent(ImGuiMod_Shift,false);
    passed = passed && animation_selection_count(blocks) == 3 && !blocks[3].selected;
    drag_frame(3.5f,5.5f);
    passed = passed && blocks[0].start == 3 && blocks[1].start == 5 && blocks[2].start == 10;
    io.AddKeyEvent(ImGuiMod_Ctrl,true);
    drag_frame(5.5f,5.5f);
    passed = passed && blocks[0].selected && !blocks[1].selected && blocks[2].selected;
    drag_frame(5.5f,5.5f);
    passed = passed && animation_selection_count(blocks) == 3;
    io.AddKeyEvent(ImGuiMod_Ctrl,false);
    // A stationary block can now fit between the selected holds.
    drag_frame(3.5f,9.5f);
    passed = passed && blocks[0].start == 9 && blocks[1].start == 11
             && blocks[2].start == 14 && !blocks[2].selected && blocks[3].start == 16;
    drag_frame(9.5f,19.5f);
    passed = passed && blocks[0].start == 14 && !blocks[0].selected
             && blocks[1].start == 19 && blocks[2].start == 21 && blocks[3].start == 26;
    io.AddKeyEvent(ImGuiMod_Ctrl,true);
    drag_frame(21.5f,21.5f);
    io.AddKeyEvent(ImGuiMod_Ctrl,false);
    drag_frame(19.5f,1.5f);
    passed = passed && blocks[0].start == 1 && blocks[1].start == 8 && blocks[0].selected
             && blocks[1].selected && blocks[2].start == 14 && blocks[3].start == 21;

    // The phantom must flag a blocked request even if the real group can move partway.
    timeline.original = blocks;
    timeline.press = 1;
    timeline.handle = AnimationTimeline::Group;
    const bool blocked = timeline.drag(6,false);
    passed = passed && !blocked && blocks[1].end == 14;
    const bool clear = timeline.drag(9,false);
    passed = passed && clear && blocks[0].start == 10 && blocks[1].start == 14 && blocks[2].start == 17;
    timeline.handle = AnimationTimeline::NoDrag;
    shift_drag(10.5f,14.5f);
    passed = passed && blocks[0].start == 10 && !blocks[0].selected
             && blocks[1].start == 12 && !blocks[1].selected
             && blocks[2].start == 14 && blocks[2].selected
             && blocks[3].start == 21 && blocks[3].selected;
    blocks = {{2,4,true,true,true}, {4,7,false,true}, {10,11,true}};
    shift_drag(2.5f,10.5f);
    passed = passed && !blocks[0].selected && blocks[0].start == 5 && blocks[1].start == 6
             && blocks[2].start == 8 && blocks[2].end == 11 && animation_selection_count(blocks) == 2;
    const AnimationMotion& displaced = timeline.motion[2];
    const AnimationMotion& released = timeline.motion[0];
    const ImVec2 mid = displaced.sample(displaced.began+0.075);
    passed = passed && mid.x > 5 && mid.x < 10 && mid.y > 0 && mid.y < 0.25f
             && displaced.sample(displaced.began+0.151).x == 5
             && released.sample(released.began).x > 9 && released.sample(released.began+0.180).x > 6
             && released.sample(released.began+0.100).y == 0
             && released.sample(released.began+0.201).x == 6;

    // Grab the far edge: the group crosses the target while the pointer is still inside it.
    shift_drag(10.8f, 8.8f);
    passed = passed && blocks[0].selected && blocks[0].start == 5 && blocks[1].start == 7
             && blocks[2].start == 10 && !blocks[2].selected;
    shift_drag(5.1f, 6.1f);
    passed = passed && !blocks[0].selected && blocks[1].start == 6 && blocks[2].end == 11;

    blocks = {{1,4,true}, {6,9,false}, {10,12,true}};
    drag_frame(2.5f,2.5f);
    shift_drag(7.5f,7.5f);
    shift_drag(2.5f,4.5f);
    passed = passed && !blocks[0].selected && blocks[0].start == 2 && blocks[0].end == 4
             && blocks[1].selected && blocks[1].start == 4 && blocks[1].end == 7
             && blocks[2].selected && blocks[2].start == 9 && blocks[2].end == 12;

    blocks = {{1,5,true}, {5,9,false}, {11,14,true}, {130,133,false}};
    drag_frame(5.1f, 10.1f);
    passed = passed && blocks[0].end == 10 && blocks[1].start == 10 && blocks[1].end == 14
             && blocks[2].start == 16 && blocks[2].end == 19 && blocks[3].start == 135
             && timeline.length == 138;
    drag_frame(10.1f, 3.1f);
    passed = passed && blocks[0].end == 3 && blocks[1].start == 3 && blocks[1].end == 7
             && blocks[2].start == 9 && blocks[3].start == 128;
    drag_frame(9.1f, 4.1f);
    passed = passed && blocks[1].end == 7 && blocks[2].start == 7 && blocks[2].end == 10;
    drag_frame(6.8f, 10.8f);
    passed = passed && blocks[1].end == 11 && blocks[2].start == 11 && blocks[2].end == 14
             && blocks[3].start == 130;
    shift_drag(10.8f, 1.8f);
    passed = passed && blocks[1].end == 4 && blocks[2].start == 11 && blocks[2].end == 14
             && blocks[3].start == 130 && timeline.playback_end == 60;

    // Ordinary right-edge drags preserve gaps and shift by the actual, clamped resize.
    drag_frame(3.9f, 6.9f);
    passed = passed && blocks[1].end == 7 && blocks[2].start == 14 && blocks[3].start == 133;
    drag_frame(6.9f, 1.9f);
    passed = passed && blocks[1].end == 4 && blocks[2].start == 11 && blocks[3].start == 130;

    blocks = {{1,4,true}, {5,9,false}, {10,12,true}, {13,15,false}, {20,21,true}};
    io.AddKeyEvent(ImGuiMod_Ctrl,true);
    drag_frame(6.5f, 10.5f);
    passed = passed && blocks[1].start == 9 && blocks[1].end == 13 && blocks[2].start == 13
             && blocks[3].start == 15 && blocks[4].start == 20;
    drag_frame(12.8f, 4.8f);
    passed = passed && blocks[0].start == 0 && blocks[0].end == 3
             && blocks[1].start == 3 && blocks[1].end == 7 && blocks[2].start == 13;
    drag_frame(3.2f, 5.2f);
    passed = passed && blocks[0].end == 3 && blocks[1].start == 5 && blocks[1].end == 7;
    io.AddKeyEvent(ImGuiMod_Ctrl,false);

    // Sweep a held pair through four neighbors and back without permuting them.
    blocks = {{0,2,false}, {2,4,true,true,true}, {4,6,true,true},
              {6,8,false}, {8,10,false}, {10,12,false}};
    timeline.begin_motion(blocks);
    timeline.original = blocks;
    timeline.source = 1;
    timeline.press = 2;
    timeline.handle = AnimationTimeline::Group;
    for (int offset : {1,3,5,3,1,-1}) {
        timeline.drag(offset,false,true);
        const int order[] = {0,3,4,5};
        int stationary = 0;
        for (const auto& b : blocks) {
            if (!b.selected) { passed = passed && b.drag_index == order[stationary++]; }
        }
        const int slot = offset < 0 ? 0 : 2+offset/2;
        passed = passed && stationary == 4 && blocks[slot].drag_index == 1 && blocks[slot+1].drag_index == 2;
    }

    // Crossing a gap or a second key must not restart the first key's swap.
    for (int direction : {1,-1}) {
        blocks = direction > 0 ? AnimationRow{{0,3,true,true,true}, {3,5,false}, {12,14,false}}
                               : AnimationRow{{4,6,false}, {13,15,false}, {15,18,true,true,true}};
        timeline.begin_motion(blocks);
        timeline.original = blocks;
        timeline.source = direction > 0 ? 0 : 2;
        timeline.press = blocks[timeline.source].start;
        timeline.handle = AnimationTimeline::Body;
        timeline.original_length = timeline.length;
        double now = 100.0;
        for (int distance : {1,6,10,16,10,6,1}) {
            const int offset = direction*distance;
            timeline.drag(offset,false,true);
            timeline.update_motion(++now,true,true,(float)offset);
            const auto& first = blocks[timeline.source];
            const int second = 2-timeline.source;
            const int shift = distance >= 10 ? -3*direction : 0;
            passed = passed && timeline.motion[second].target == timeline.original[second].start+shift;
            passed = passed && first.drag_index == 1 && first.start == (direction > 0 ? 0 : 16)
                     && timeline.motion[1].began == 101.0;
        }
        timeline.drag(0,false,true);
        passed = passed && blocks[1].start == timeline.original[1].start;
    }

    // Exercise the toolbar and grid together, including typed percentages.
    ImVec2 slider_point, field_point;
    auto zoom_frame = [&](bool down) {
        io.MouseDown[0] = down;
        ImGui::NewFrame();
        ImGui::Begin("Timeline test");
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float slider_x = p.x+ImGui::CalcTextSize("Zoom").x+ImGui::GetStyle().ItemSpacing.x;
        slider_point = ImVec2(slider_x+50,p.y+ImGui::GetFrameHeight()*0.5f);
        field_point = ImVec2(slider_x+125+ImGui::GetStyle().ItemSpacing.x,slider_point.y);
        const float zoom = gui_animation_zoom(timeline.zoom,100,50);
        gui_animation_grid(timeline,&upper,false,zoom);
        ImGui::End();
        ImGui::Render();
    };
    zoom_frame(false);
    io.MousePos = slider_point;
    zoom_frame(true);
    zoom_frame(false);
    passed = passed && timeline.zoom > 2.6f && timeline.zoom < 3.0f;
    io.MousePos = field_point;
    zoom_frame(true);
    zoom_frame(false);
    io.AddInputCharactersUTF8("175");
    zoom_frame(false);
    io.MousePos = ImVec2(slider_point.x-20,slider_point.y+40);
    zoom_frame(true);
    zoom_frame(false);
    passed = passed && timeline.zoom == 1.75f;

    // Drive the whole panel with both a drawing undo and a pending redo.
    io.DisplaySize.x = 1500;
    CanvasState canvas{};
    PlatformState platform{};
    milton.platform = &platform;
    milton.canvas = &canvas;
    canvas.root_layer = canvas.working_layer = &lower;
    canvas.animation = &timeline;
    timeline = AnimationTimeline{};
    timeline.layer = lower.id;
    push(&canvas.history,HistoryElement{HistoryElement_STROKE_ADD,lower.id});
    push(&canvas.redo_stack,HistoryElement{HistoryElement_STROKE_ADD,upper.id});
    int edits = 0;
    auto edit_frame = [&](ImVec2 point, bool down, bool commit) {
        io.MousePos = point;
        io.MouseDown[0] = down;
        input.flags = 0;
        ImGui::NewFrame();
        gui_animation_window(&milton,&input,false);
        ImGui::Render();
        passed = passed && input.flags == (commit ? MiltonInputFlags_ANIMATION_CHANGED : 0)
                 && canvas.history.count == 1+edits && canvas.history[0].layer_id == lower.id
                 && (edits ? canvas.redo_stack.count == 0 :
                     canvas.redo_stack.count == 1 && canvas.redo_stack[0].layer_id == upper.id);
    };
    edit_frame({0,0},false,false);
    edit_frame({0,0},false,false);
    auto* panel = ImGui::FindWindowByName(loc_window(TXT_ui_animation));
    if (panel && panel->DC.ChildWindows.Size) {
        const auto& style = ImGui::GetStyle();
        const float height = ImGui::GetFrameHeight();
        const ImVec2 add(panel->Pos.x+style.WindowPadding.x+ImGui::CalcTextSize(loc(TXT_ui_animation_frame)).x+
                         style.ItemSpacing.x+5,panel->Pos.y+style.WindowPadding.y+height*1.5f);
        lower.flags = LayerFlags_VISIBLE;
        edit_frame(add,true,false);
        edit_frame(add,false,false);
        passed = passed && timeline.keys[lower.id].empty() && !lower.animated();
        lower.flags |= LayerFlags_ANIMATION;
        edit_frame(add,true,false);
        ++edits;
        edit_frame(add,false,true);
        auto& row = timeline.keys[lower.id];
        const ImVec2 origin = panel->DC.ChildWindows[0]->Pos;
        const float unit = ImGui::GetFontSize()*1.45f;
        auto gesture = [&](float from, float to, float y, bool changed = true) {
            auto point = [&](float at) { return ImVec2(origin.x+(7+(1+at)*2)*unit,origin.y+y*height); };
            edit_frame(point(from),true,false);
            for (int i=1; i<=4; ++i) { edit_frame(point(from+(to-from)*i/4),true,false); }
            if (changed) { ++edits; }
            edit_frame(point(to),false,true);
            edit_frame(point(to),false,false);
        };
        gesture(2.8f,5.8f,1.5f); // Extend the block.
        gesture(2.5f,4.5f,1.5f); // Move it.
        gesture(2.1f,3.1f,1.5f); // Ripple from its left edge.
        passed = passed && row.size()==1 && row[0].start==3 && row[0].end==9;
        gesture(4,6,0.5f,false); // Scrub to an interior cell.
        const float spacing = style.ItemSpacing.x+2*style.FramePadding.x;
        const ImVec2 split(add.x+ImGui::CalcTextSize(loc(TXT_ui_animation_add)).x+
                           ImGui::CalcTextSize(loc(TXT_ui_animation_copy)).x+2*spacing,add.y);
        edit_frame(split,true,false);
        ++edits;
        edit_frame(split,false,true);
        passed = passed && row.size()==2 && row[1].start==6;
        io.AddKeyEvent(ImGuiKey_Delete,true);
        ++edits;
        edit_frame(split,false,true);
        io.AddKeyEvent(ImGuiKey_Delete,false);
        edit_frame(split,false,false);
        passed = passed && row.size()==1 && row[0].end==6;
        timeline.set_range_end(8);
        gesture(-0.1f,2.9f,0.5f,true);
        gesture(8.1f,5.1f,0.5f,true);
        passed = passed && timeline.playback_start==3 && timeline.playback_end==5;
        timeline.fps = 18;
        timeline.zoom = 1.5f;
        if (canvas.history.count==9 && canvas.history[7].type==HistoryElement_ANIMATION_RANGE &&
            canvas.history[8].type==HistoryElement_ANIMATION_RANGE && timeline.undo_rows.size()==6) {
            milton_apply_animation_range(&canvas,pop(&canvas.history),false);
            passed = passed && timeline.playback_start==3 && timeline.playback_end==8;
            milton_apply_animation_range(&canvas,pop(&canvas.history),false);
            passed = passed && timeline.playback_start==0 && timeline.playback_end==8;
            const int starts[] = {0,0,2,3,3,3};
            const int ends[] = {3,6,8,9,6,6};
            auto matches = [&](int i) {
                return row.size()==(i==4 ? 2 : 1) && row[0].start==starts[i] && row[0].end==ends[i]
                    && (i!=4 || (row[1].start==6 && row[1].end==9));
            };
            for (int i=5; i>=0; --i) {
                const auto h = pop(&canvas.history);
                const bool ok = milton_apply_animation_row(&canvas,h,false);
                passed = passed && h.type==HistoryElement_ANIMATION_ROW && ok && (i ? matches(i-1) : row.empty());
            }
            for (int i=0; i<6; ++i) {
                const bool ok = milton_apply_animation_row(&canvas,pop(&canvas.redo_stack),true);
                passed = passed && ok && matches(i);
            }
            milton_apply_animation_range(&canvas,pop(&canvas.redo_stack),true);
            milton_apply_animation_range(&canvas,pop(&canvas.redo_stack),true);
            passed = passed && timeline.playback_start==3 && timeline.playback_end==5 &&
                     timeline.fps==18 && timeline.zoom==1.5f && row.size()==1 && row[0].end==6;

            // Undo the ranges and deletion, then swap the two identical halves.
            milton_apply_animation_range(&canvas,pop(&canvas.history),false);
            milton_apply_animation_range(&canvas,pop(&canvas.history),false);
            milton_apply_animation_row(&canvas,pop(&canvas.history),false);
            timeline.begin_motion(row);
            timeline.original = row;
            timeline.original_length = timeline.length;
            timeline.source = 1;
            timeline.press = 7;
            timeline.handle = AnimationTimeline::Body;
            timeline.drag(-3,false,true);
            timeline.drag(0,false,true);
            milton_commit_animation_row(&milton,timeline.original);
            passed = passed && canvas.history.count==6 && canvas.redo_stack.count==3;
            timeline.drag(-3,false,true);
            timeline.handle = AnimationTimeline::NoDrag;
            milton_commit_animation_row(&milton,timeline.original);
            passed = passed && canvas.history.count==7 && !canvas.redo_stack.count && row[0].selected;
            milton_apply_animation_row(&canvas,pop(&canvas.history),false);
            passed = passed && row[1].selected && !row[0].selected && timeline.fps==18 && timeline.zoom==1.5f;
        } else { passed = false; }
    } else { passed = false; }
    release(&canvas.history);
    release(&canvas.redo_stack);

    ImGui::DestroyContext();
    fprintf(passed ? stdout : stderr, "Panel docking: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_background_picker_deferred()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = ImVec2(600, 500);
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    Milton milton = {};
    milton_init(&milton, 600, 500, 1, TO_PATH_STR("background-picker-test.mlt"), MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    bool passed = true;
    auto check = [&](bool ok, const char* message) {
        if ( !ok ) { fprintf(stderr, "Background picker FAILED: %s\n", message); passed = false; }
    };
    for ( int source = BackgroundPickerSource_SWATCH; source <= BackgroundPickerSource_MENU; ++source ) {
        milton_set_background_color(&milton, v3f{0.7f, 0.3f, 0.2f});
        v3f original = milton.view->background_color;
        ImVec2 pos = {};
        auto frame = [&](ImVec2 mouse, bool down, bool show = true) {
            io.MousePos = mouse;
            io.MouseDown[0] = down;
            ImGui::NewFrame();
            milton.gui->background_picker_active = false;
            MiltonInput input = {};
            ImGui::SetNextWindowPos(ImVec2(20, 20));
            ImGui::SetNextWindowSize(ImVec2(500, 450));
            ImGui::Begin("##background-test", NULL, ImGuiWindowFlags_NoDecoration);
            ImGui::PushItemWidth(200);
            pos = ImGui::GetCursorScreenPos();
            if ( show ) { gui_background_picker(&milton, (BackgroundPickerSource)source); }
            ImGui::PopItemWidth();
            gui_commit_background_picker(&input, &milton);
            ImGui::End();
            ImGui::Render();
            return input.flags;
        };
        frame(ImVec2(0, 0), false);
        ImVec2 start = source == BackgroundPickerSource_SWATCH
                       ? ImVec2(pos.x + 45, pos.y + 45) : ImVec2(pos.x + 30, pos.y + 10);
        frame(start, true);
        int flags = frame(ImVec2(start.x + 35, start.y + 12), true);
        check(milton.gui->background_picker_source == source, "drag must retain a pending color");
        check(milton.view->background_color == original && !(flags & MiltonInputFlags_FULL_REFRESH),
              "drag must not change the canvas or request reconstruction");
        check(milton.renderer->background_color == original, "renderer background must remain unchanged during drag");
        check(milton.renderer->preview_background, "drag must show a live canvas preview");
        v3f pending = milton.gui->pending_background_color;
        check(pending != original, "drag must update the picker preview");
        flags = frame(ImVec2(start.x + 35, start.y + 12), false);
        check(milton.view->background_color == pending && (flags & MiltonInputFlags_FULL_REFRESH)
              && (flags & MiltonInputFlags_BACKGROUND_CHANGED)
              && milton.gui->background_picker_source == BackgroundPickerSource_NONE
              && !milton.renderer->preview_background,
              "release must apply the final color once");
        check(milton.canvas->history.count > 0
              && peek(&milton.canvas->history)->type == HistoryElement_BACKGROUND_COLOR,
              "completed adjustment must create a background undo entry");
        flags = frame(ImVec2(0, 0), false);
        check(!(flags & MiltonInputFlags_FULL_REFRESH), "idle frames must not request another refresh");
        original = milton.view->background_color;
        // A second independent drag must start outside ImGui's double-click interval.
        io.DeltaTime = io.MouseDoubleClickTime + 0.01f;
        frame(start, true);
        io.DeltaTime = 1.0f / 60.0f;
        frame(ImVec2(start.x + 20, start.y + 10), true);
        pending = milton.gui->pending_background_color;
        frame(ImVec2(start.x + 20, start.y + 10), true, false);
        check(milton.view->background_color == original, "closing while held must not apply before release");
        flags = frame(ImVec2(start.x + 20, start.y + 10), false, false);
        check(milton.view->background_color == pending && (flags & MiltonInputFlags_FULL_REFRESH),
              "closing the picker must commit the pending color on release");
        milton.gui->pending_background_color = milton.view->background_color;
        milton.gui->background_picker_source = source;
        flags = frame(ImVec2(0, 0), false, false);
        check(!(flags & MiltonInputFlags_FULL_REFRESH), "unchanged color must not trigger reconstruction");
    }
    const f32 scales[] = {0.5f, 0.75f, 1.0f, 1.5f, 2.0f};
    for ( f32 scale : scales ) {
        milton.gui->scale = scale;
        io.FontGlobalScale = scale;
        io.DisplaySize = ImVec2(max(400.0f, scale*600), max(320.0f, scale*500));
        gui_anchor_picker_top_right(milton.gui, (i32)io.DisplaySize.x);
        ImGuiWindow* popup = NULL;
        for ( int frame = 0; frame < 4; ++frame ) {
            io.MousePos = ImVec2(0, 0);
            io.MouseDown[0] = false;
            ImGui::NewFrame();
            ImGui::Begin("##background-layout");
            if ( frame == 0 ) { ImGui::OpenPopup("bg_picker"); }
            gui_background_picker_popup(&milton);
            if ( GImGui->OpenPopupStack.Size > 0 ) {
                popup = GImGui->OpenPopupStack.back().Window;
            }
            ImGui::End();
            ImGui::Render();
        }
        check(popup != NULL, "anchored picker must open");
        if ( popup ) {
            check(fabsf(popup->Pos.x + popup->Size.x - (milton.gui->picker.panel_left - scale*6)) <= 1.0f,
                  "picker must sit just left of the colour panel");
            check(fabsf(popup->Pos.y - scale*6) <= 1.0f,
                  "picker must stay pinned to the top margin");
            check(fabsf(popup->Size.x - scale*230) <= 1.0f,
                  "picker must be no wider than Tool Options");
            check(popup->Pos.y >= 0 && popup->Pos.x + popup->Size.x <= io.DisplaySize.x,
                  "picker must fit entirely inside the canvas viewport");
            check(popup->ContentSize.x <= popup->Size.x + 1.0f,
                  "picker controls and hint must not overflow at small scales");
        }
    }
    {
        // Clicking the wheel's bottom-left background swatch requests the popup; elsewhere it doesn't.
        milton.gui->visible = true;
        milton.gui->picker_collapsed = false;
        gui_anchor_picker_top_right(milton.gui, (i32)io.DisplaySize.x);
        const ColorPicker& picker = milton.gui->picker;
        const f32 r = (f32)picker.bounds_radius_px;
        auto click = [&](f32 nx, f32 ny) {
            if ( GImGui->OpenPopupStack.Size > 0 ) { ImGui::ClosePopupToLevel(0, false); }
            milton.gui->background_picker_requested = false;
            gui_deactivate(milton.gui);
            const v2i point = { (i32)(picker.center.x + nx*r), (i32)(picker.center.y + ny*r) };
            gui_background_picker_press(milton.gui, point, true);
            const b32 requested = milton.gui->background_picker_requested;
            milton.gui->background_picker_requested = false;
            MiltonInput input = {};
            input.input_count = 1;
            input.points[0] = v2l{ point.x, point.y };
            gui_consume_input(milton.gui, &input);
            return requested && !milton.gui->background_picker_requested;
        };
        const v3f hsv = milton.gui->picker.data.hsv;
        check(click(-0.80f, 0.80f) && milton.gui->picker.data.hsv == hsv,
              "pressing the background swatch must request the popup once without changing the colour");
        check(!click(0.80f, 0.80f) && !click(-0.80f, -0.80f),
              "clicks away from the background swatch must not open the popup");

        // A press on the wheel while the popup is open closes it right away and reaches the wheel.
        auto open_frame = [&](ImVec2 mouse, bool down) {
            io.MousePos = mouse;
            io.MouseDown[0] = down;
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(20, 20));
            ImGui::Begin("##picker_hsv_test", NULL, ImGuiWindowFlags_NoDecoration);
            if ( milton.gui->background_picker_requested ) {
                milton.gui->background_picker_requested = false;
                ImGui::OpenPopup("bg_picker");
                milton.gui->background_picker_popup_id = ImGui::GetID("bg_picker");
            }
            gui_background_picker_popup(&milton);
            ImGui::End();
            ImGui::Render();
        };
        milton.gui->background_picker_requested = true;
        open_frame(ImVec2(0, 0), false);
        open_frame(ImVec2(0, 0), false);
        ImGuiWindow* popup = GImGui->OpenPopupStack.Size ? GImGui->OpenPopupStack.back().Window : NULL;
        check(popup != NULL, "background popup must open");
        const v2i wheel = { (i32)picker.center.x, (i32)(picker.center.y - 0.85f*r) };
        const v2i canvas_point = { 5, (i32)io.DisplaySize.y - 5 };
        if ( popup ) {
            const v2i inside = { (i32)(popup->Pos.x + popup->Size.x*0.5f), (i32)(popup->Pos.y + popup->Size.y*0.5f) };
            check(!gui_background_picker_press(milton.gui, inside, true)
                  && !gui_background_picker_press(milton.gui, canvas_point, true)
                  && GImGui->OpenPopupStack.Size == 1,
                  "presses inside the popup or on the canvas must leave it to ImGui");
        }
        check(gui_background_picker_press(milton.gui, wheel, true) && GImGui->OpenPopupStack.Size == 0,
              "a press on the wheel must close the popup immediately");
        open_frame(ImVec2((f32)wheel.x, (f32)wheel.y), true);
        check(!io.WantCaptureMouse, "the closing press must not be captured by ImGui");
        open_frame(ImVec2((f32)wheel.x, (f32)wheel.y), false);
        check(!gui_background_picker_press(milton.gui, wheel, true) && !milton.gui->background_picker_requested,
              "a closed popup must not be closed again");

        // Swatch presses toggle the popup at press time, with no frames needed in between (Milton only
        // renders on events, and a quick click's points never reach gui_consume_input).
        const v2i swatch = { (i32)(picker.center.x - 0.80f*r), (i32)(picker.center.y + 0.80f*r) };
        for ( int i = 0; i < 3; ++i ) {
            check(!gui_background_picker_press(milton.gui, swatch, true) && milton.gui->background_picker_requested,
                  "a swatch press must open the closed popup");
            open_frame(ImVec2(0, 0), false);
            check(GImGui->OpenPopupStack.Size == 1, "background popup must reopen");
            check(gui_background_picker_press(milton.gui, swatch, true) && GImGui->OpenPopupStack.Size == 0
                  && !milton.gui->background_picker_requested,
                  "a swatch press must close the open popup without reopening it");
        }
        check(!gui_background_picker_press(milton.gui, swatch, false) && !milton.gui->background_picker_requested,
              "an Alt press on the swatch must not open the popup");
    }
    arena_free(&milton.root_arena);
    ImGui::DestroyContext();
    fprintf(passed ? stdout : stderr, "Background picker deferred swatch/menu drag and close: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_picker_slider_input()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = ImVec2(320, 160);
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    v3f hsv = {240.0f, 0.0f, 1.0f};
    ImVec2 track = {}, field = {};
    auto frame = [&](ImVec2 mouse, bool down, bool enter = false) {
        io.MousePos = mouse;
        io.MouseDown[0] = down;
        io.AddKeyEvent(ImGuiKey_Enter, enter);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(5, 5));
        ImGui::SetNextWindowSize(ImVec2(300, 140));
        ImGui::Begin("##test_picker_slider", NULL, ImGuiWindowFlags_NoDecoration);
        const auto& style = ImGui::GetStyle();
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const f32 y = start.y + ImGui::GetFrameHeight() * 0.5f;
        const f32 x = start.x + ImGui::CalcTextSize("S").x + style.ItemSpacing.x;
        track = ImVec2(x + 50, y);
        field = ImVec2(x + 100 + style.ItemSpacing.x + 15, y);
        gui_picker_slider_row("S", "%", &hsv, 1, 100, 30);
        ImGui::End();
        ImGui::Render();
    };
    frame(ImVec2(0, 0), false);
    frame(track, true);
    bool passed = fabsf(hsv.s - 0.5f) < 0.01f;
    frame(track, false);
    frame(field, true);
    frame(field, false);
    io.AddInputCharactersUTF8("75");
    frame(field, false);
    frame(field, false, true);
    passed = passed && fabsf(hsv.s - 0.75f) < 0.01f && hsv.h == 240.0f && hsv.v == 1.0f;
    ImGui::DestroyContext();
    if ( !passed ) {
        fprintf(stderr, "HSV slider did not respond to dragging or typed input\n");
    }
    return passed;
}

static bool
test_hud_picker()
{
    MiltonGui gui = {};
    gui.scale = 1.0f;
    gui.picker.data.hsv = {0.0f, 1.0f, 1.0f};
    v2i screen = {800, 600};

    // The HUD stays centred on the cursor, even near a corner.
    gui_hud_picker_open(&gui, v2i{5, 5}, screen);
    bool passed = gui.hud_visible && gui.hud.center.x == 5 && gui.hud.center.y == 5;

    gui_hud_picker_open(&gui, v2i{400, 300}, screen);
    passed = passed && gui_point_hovers(&gui, v2i{0, 0}) && gui.hud.data.hsv.s == 1.0f;

    // Dragging on the top of the wheel picks hue 90 and writes it through to the main picker.
    MiltonInput input = {};
    input.input_count = 1;
    input.points[0] = v2l{400, 300 - (i64)gui.hud.wheel_radius};
    passed = passed && gui_consume_input(&gui, &input) && gui.owns_user_input;
    passed = passed && fabsf(gui.picker.data.hsv.h - 90.0f) < 1.0f && gui.picker.data.hsv.s == 1.0f;

    // Releasing the chord mid-drag still swallows the rest of the stroke without changing colour.
    gui_hud_picker_close(&gui);
    input.points[0] = v2l{400 + (i64)gui.hud.wheel_radius, 300};
    passed = passed && !gui_point_hovers(&gui, v2i{0, 0}) && gui_consume_input(&gui, &input);
    passed = passed && fabsf(gui.picker.data.hsv.h - 90.0f) < 1.0f;
    gui_deactivate(&gui);
    passed = passed && !gui.hud_owns_input && !gui.owns_user_input;
    if ( !passed ) {
        fprintf(stderr, "Shift+Alt HUD picker did not place, pick, or release correctly\n");
    }
    return passed;
}

static bool
test_eyedropper_preview()
{
    if ( !SDL_Init(SDL_INIT_VIDEO) ) {
        fprintf(stderr, "Cannot initialize eyedropper cursor test: %s\n", SDL_GetError());
        return false;
    }
    SDL_Window* window = SDL_CreateWindow("Eyedropper cursor test", 64, 64, SDL_WINDOW_HIDDEN);
    if ( !window ) {
        fprintf(stderr, "Cannot create eyedropper test window: %s\n", SDL_GetError());
        SDL_Quit();
        return false;
    }
    MiltonGui gui = {};
    PlatformState platform = {};
    gui.picker.bounds_radius_px = 40;
    platform.cursor_pick = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
    if ( !platform.cursor_pick ) {
        fprintf(stderr, "Cannot create eyedropper test crosshair: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    SDL_SetCursor(platform.cursor_pick);
    u32 pixels[4] = {};
    Eyedropper eyedropper = {};
    eyedropper.buffer = (u8*)pixels;
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Eyedropper preview FAILED: %s\n", message); passed = false; }
    };
    const v4i colors[] = {{0, 0, 255, 255}, {255, 0, 0, 255},
                          {23, 147, 211, 255}, {102, 102, 102, 255}};
    for ( int unit = 1; unit <= 2; ++unit ) {
        for ( v4i color : colors ) {
            pixels[3] = (u32)color.r | ((u32)color.g << 8) | ((u32)color.b << 16) | (255u << 24);
            eyedropper_input(&eyedropper, &gui, 2, 2, v2i{1, 1});
            const v3f selected = gui_get_picker_rgb(&gui);
            check((i32)roundf(selected.r * 255) == color.r && (i32)roundf(selected.g * 255) == color.g
                  && (i32)roundf(selected.b * 255) == color.b, "resulting HSV must preserve the sampled RGB channels");
            platform_update_eyedropper_cursor(&platform, gui_get_picker_rgb(&gui), (f32)unit);
            check(platform.cursor_eyedropper && SDL_GetCursor() == platform.cursor_eyedropper,
                  "sampled color must install a native cursor without presenting a GPU frame");
            SDL_Cursor* cursor = platform.cursor_eyedropper;
            platform.pointer = {319, 199};
            platform_update_eyedropper_cursor(&platform, gui_get_picker_rgb(&gui), (f32)unit);
            check(platform.cursor_eyedropper == cursor, "cursor movement must not rebuild swatch resources");
            SDL_Surface* surface = pick_cursor_surface(unit, true, platform.cursor_eyedropper_color);
            check(surface != NULL, "native cursor pixels must be available");
            if ( surface ) {
                auto pixel = [&](int x, int y) {
                    return ((u32*)((u8*)surface->pixels + y * unit * surface->pitch))[x * unit];
                };
                check(pixel(35, 35) == SDL_MapSurfaceRGBA(surface, (u8)color.r, (u8)color.g, (u8)color.b, 255)
                      && pixel(33, 33) == SDL_MapSurfaceRGBA(surface, 0, 0, 0, 255)
                      && pixel(34, 34) == SDL_MapSurfaceRGBA(surface, 255, 255, 255, 255),
                      "native swatch must preserve the sampled color and contrasting borders");
                check(pixel(15, 15) == 0, "native swatch must not cover the sampling hotspot");
                SDL_DestroySurface(surface);
            }
            pixels[0] = color_v4f_to_u32(v4f{0, 1, 0, 1});
            eyedropper_input(&eyedropper, &gui, 2, 2, v2i{0, 0});
            check(gui_get_picker_rgb(&gui) == v3f{0, 1, 0}, "top-left pixel must be sampled using zero-based bounds");
            eyedropper_input(&eyedropper, &gui, 2, 2, v2i{2, 2});
            check(gui_get_picker_rgb(&gui) == v3f{0, 1, 0}, "out-of-bounds tablet coordinates must not read past the sample image");
            pixels[1] = color_v4f_to_u32(v4f{0, 0, 1, 1});
            eyedropper.sample_view.scale = 100;
            eyedropper.sample_view.screen_size = {2, 2};
            eyedropper.sample_view.zoom_center = {1, 1};
            CanvasView transformed = eyedropper.sample_view;
            transformed.pan_center.x = 100;
            eyedropper_input(&eyedropper, &gui, 2, 2, v2i{0, 0}, &transformed);
            check(gui_get_picker_rgb(&gui) == v3f{0, 0, 1}, "sampling a cached frame must account for a newer camera pan");
            transformed = eyedropper.sample_view;
            transformed.flipped = true;
            eyedropper_input(&eyedropper, &gui, 2, 2, v2i{0, 0}, &transformed);
            check(gui_get_picker_rgb(&gui) == v3f{0, 0, 1}, "sampling a cached frame must account for a flipped camera");
        }
    }
    Milton mode = {};
    Eyedropper empty = {};
    mode.current_mode = MiltonMode::EYEDROPPER;
    mode.eyedropper = &empty;
    mode.platform = &platform;
    milton_leave_mode(&mode);
    check(SDL_GetCursor() == platform.cursor_pick, "leaving eyedropper mode must remove the color swatch immediately");
    SDL_SetCursor(SDL_GetDefaultCursor());
    platform_update_eyedropper_cursor(&platform, v3f{0, 1, 0}, 1);
    check(SDL_GetCursor() == SDL_GetDefaultCursor(), "color updates must not replace the normal UI cursor");
    if ( platform.cursor_eyedropper ) { SDL_DestroyCursor(platform.cursor_eyedropper); }
    SDL_DestroyCursor(platform.cursor_pick);
    SDL_DestroyWindow(window);
    SDL_Quit();
    fprintf(passed ? stdout : stderr, "Native eyedropper color, DPI and pointer-independent caching: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_blur_tool_ui()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = ImVec2(1000, 800);
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    Milton milton = {};
    milton_init(&milton, 1000, 800, 1, NULL, MiltonInit_FOR_TEST);
    milton.current_mode = MiltonMode::BLUR;
    u8 saved_spectral = milton.settings->blur_spectral_mixing;
    milton.settings->blur_spectral_mixing = 0;
    milton.settings->blur_opacity_smoothing = 0;
    milton.brushes[BrushEnum_BLUR].alpha = 0.9f;
    MiltonInput input = {};
    input.mode_to_set = MiltonMode::MODE_COUNT;
    auto frame = [&](ImVec2 mouse, bool down) {
        io.MousePos = mouse;
        io.MouseDown[0] = down;
        ImGui::NewFrame();
        gui_brush_window(&input, nullptr, &milton, nullptr, false);
        ImGui::Render();
    };
    frame(ImVec2(900, 700), false);
    frame(ImVec2(900, 700), false);
    ImGuiWindow* tools = ImGui::FindWindowByName(loc_window(TXT_tools));
    ImGuiWindow* options = ImGui::FindWindowByName("Tool Options (Blur)###brush_options");
    bool passed = tools && options;
    if ( passed ) {
        ImVec2 strength(options->Pos.x + 6 + 55,
                        options->Pos.y + options->TitleBarHeight + 4 + ImGui::GetFrameHeight() * 0.5f);
        frame(strength, true);
        frame(strength, false);
        passed = milton.brushes[BrushEnum_BLUR].alpha > 0.4f
                 && milton.brushes[BrushEnum_BLUR].alpha < 0.6f;
        ImVec2 spectral_option(options->Pos.x + 14, strength.y + 3 * (ImGui::GetFontSize() + 7));
        frame(spectral_option, true);
        frame(spectral_option, false);
        passed = passed && milton.settings->blur_spectral_mixing;
        milton.settings->blur_spectral_mixing = saved_spectral;
        milton_settings_save(milton.settings);
        ImVec2 blur_button(tools->Pos.x + 4 + 15,
                           tools->Pos.y + 4 + 2 * (30 + ImGui::GetStyle().ItemSpacing.y) + 15);
        frame(blur_button, true);
        frame(blur_button, false);
        passed = passed && input.mode_to_set == MiltonMode::BLUR;

        const ImVec2 title = options->Pos + ImVec2(30, options->TitleBarHeight*0.5f);
        const ImVec2 floating(500, 120);
        frame(title, false);
        frame(title, true);
        frame(floating, true);
        frame(floating, false);
        const auto& placement = milton.gui->panes[GuiPane_TOOL_OPTIONS];
        passed = passed && placement.side == GuiDock_FLOATING && !milton.gui->tool_options_collapsed;
        frame(floating, false);
        frame(floating, true);
        frame(ImVec2(795, 120), true);
        frame(ImVec2(795, 120), false);
        frame(ImVec2(795, 120), false);
        gui_anchor_picker_top_right(milton.gui, 1000);
        passed = passed && placement.side == GuiDock_RIGHT
                 && milton.gui->picker_title_y >= options->Pos.y + options->Size.y;

        PlatformSettings prefs = {};
        auto perspective_frame = [&](ImVec2 mouse, bool down) {
            io.MousePos = mouse;
            io.MouseDown[0] = down;
            ImGui::NewFrame();
            gui_perspective_window(&milton, &input, nullptr, 20.0f, &prefs);
            ImGui::Render();
        };
        perspective_frame(ImVec2(500, 120), false);
        ImGuiWindow* perspective = ImGui::FindWindowByName(loc_window(TXT_ui_perspective));
        const ImVec2 perspective_title = perspective->Pos + ImVec2(30, perspective->TitleBarHeight*0.5f);
        perspective_frame(perspective_title, false);
        perspective_frame(perspective_title, true);
        perspective_frame(floating, true);
        perspective_frame(floating, false);
        passed = passed && milton.gui->panes[GuiPane_PERSPECTIVE].side == GuiDock_FLOATING
                 && placement.side == GuiDock_RIGHT;
    }
    if ( !passed ) {
        fprintf(stderr, "Blur UI: tools=%p options=%p alpha=%f mode=%d scale=%f\n",
                tools, options, milton.brushes[BrushEnum_BLUR].alpha, (int)input.mode_to_set, milton.gui->scale);
    }
    fprintf(passed ? stdout : stderr, "Blur toolbar, tool-pane title, strength and spectral mixing: %s\n", passed ? "passed" : "FAILED");
    arena_free(&milton.root_arena);
    ImGui::DestroyContext();
    return passed;
}

static bool
test_navigation_preview()
{
    RenderSettings settings = {};
    CanvasView view = {};
    view.scale = 512;
    auto update = [&](bool navigating, bool drawing, u32 now) {
        return update_navigation_preview(&settings, view, view.scale, navigating, drawing, now);
    };
    bool passed = !update(false, false, 0);
    view.pan_center.x = 100;
    passed = passed && update(false, false, 100);
    settings.do_full_redraw = false;
    passed = passed && update(false, false, 219);
    passed = passed && !update(false, false, 220)
             && settings.do_full_redraw;
    settings.do_full_redraw = false;
    passed = passed && !update(false, false, 221)
             && !settings.do_full_redraw;
    view.scale /= 2;
    passed = passed && update(false, false, 230);
    passed = passed && !update(false, true, 231);

    passed = passed && update(true, false, 300);
    passed = passed && update(true, false, 5300);
    passed = passed && update(true, true, 10300);
    passed = passed && update(false, false, 10301);
    view.angle = 0.05f;
    passed = passed && update(false, false, 10400);
    passed = passed && update(false, false, 10519);
    passed = passed && !update(false, false, 10520);
    passed = passed && update(true, false, 10600);
    passed = passed && !update(false, true, 10601);

    view.angle = 0.1f;
    passed = passed && update(true, false, 0xFFFFFFD0u);
    passed = passed && update(false, false, 20);
    passed = passed && !update(false, false, 80);
    passed = passed && update(true, false, 200);
    passed = passed && update(false, false, 319);
    passed = passed && !update(false, false, 320);

    Selection selection = {};
    Milton milton = {};
    milton.selection = &selection;
    auto selection_preview = [&](u32 now) {
        return update(selection_is_dragging(&milton), false, now);
    };
    selection.armed = true;
    selection.state = SelState_LASSO;
    passed = passed && !selection_preview(400);
    selection.state = SelState_MOVE;
    passed = passed && selection_preview(500) && selection_preview(5500);
    selection.state = SelState_IDLE;
    passed = passed && selection_preview(5619) && !selection_preview(5620);
    selection.xform_mode = true;
    passed = passed && !selection_preview(5700);
    selection.state = SelState_XFORM_DRAG;
    passed = passed && selection_preview(5800) && selection_preview(10800);
    selection.state = SelState_IDLE;
    passed = passed && selection_preview(10919) && !selection_preview(10920);
    fprintf(passed ? stdout : stderr, "Navigation preview held controls, settling, redraw, drawing cancellation and timer wrap: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

// Exercise the event stream without moving the system mouse. Pen down and
// motion can be coalesced into one editor frame, followed by unrelated axes.
static bool
test_pen_shortcuts()
{
    Milton m{};
    MiltonSettings settings{};
    PlatformState p{};
    MiltonGui gui{};
    CanvasView view{};
    MiltonDragZoom zoom{};
    MiltonDragBrush brush{};
    auto renderer = std::make_unique<RenderBackend>();
    renderer->portable_canvas = true;
    m.renderer = renderer.get();
    m.gui = &gui;
    m.view = &view;
    m.settings = &settings;
    m.platform = &p;
    m.drag_zoom = &zoom;
    m.drag_brush = &brush;
    m.current_mode = MiltonMode::PEN;
    m.brush_sizes[BrushEnum_PEN] = 9;
    settings.brush_scrub_trigger = 1;
    settings.zoom_drag_speed = 0.01f;
    settings.brush_scrub_speed = 1;
    view.scale = 1024;
    view.screen_size = {800,600};
    auto pen = [](SDL_EventType type,int x,int y) {
        SDL_Event e{};
        e.type = type;
        e.pmotion.which = 1;
        e.pmotion.pen_state = type==SDL_EVENT_PEN_UP ? 0 : SDL_PEN_INPUT_DOWN;
        e.pmotion.x = float(x);
        e.pmotion.y = float(y);
        if (type==SDL_EVENT_PEN_DOWN) e.ptouch.down = true;
        if (type==SDL_EVENT_PEN_AXIS) {
            e.paxis.axis = SDL_PEN_AXIS_XTILT;
            e.paxis.value = 35;
        }
        return SDL_PushEvent(&e);
    };
    SDL_SetModState(SDL_KMOD_LCTRL);
    set_default_bindings(&settings.bindings);
    SDL_Event space{};
    space.type = SDL_EVENT_KEY_DOWN;
    space.key.key = SDLK_SPACE;
    space.key.scancode = SDL_SCANCODE_SPACE;
    space.key.mod = SDL_KMOD_LCTRL;
    SDL_Event hover{};
    hover.type = SDL_EVENT_PEN_MOTION;
    hover.pmotion.which = 1;
    hover.pmotion.x = 10;
    hover.pmotion.y = 20;
    if (!SDL_PushEvent(&hover) || !SDL_PushEvent(&space)
        || !pen(SDL_EVENT_PEN_DOWN,100,120) || !pen(SDL_EVENT_PEN_MOTION,150,120)) return false;
    auto input = sdl_event_loop(&m,&p);
    if (!p.pen_zoom_hold || p.num_point_results || m.current_mode!=MiltonMode::DRAG_ZOOM) return false;
    p.pointer = {0,0};
    drag_zoom_tick(&m,&input);
    if (view.scale>=1024 || view.zoom_center!=v2i{100,120} || view.pan_center!=v2l{102400,122880}) return false;
    if (!pen(SDL_EVENT_PEN_MOTION,75,120)) return false;
    input = sdl_event_loop(&m,&p);
    drag_zoom_tick(&m,&input);
    if (view.scale<=1024 || view.pan_center!=v2l{102400,122880}) return false;
    space.type = SDL_EVENT_KEY_UP;
    if (!SDL_PushEvent(&space)) return false;
    SDL_SetModState(SDL_KMOD_NONE);
    if (!pen(SDL_EVENT_PEN_MOTION,80,120)) return false;
    sdl_event_loop(&m,&p);
    if (m.current_mode!=MiltonMode::PEN || p.num_point_results || !pen(SDL_EVENT_PEN_UP,80,120)) return false;
    sdl_event_loop(&m,&p);

    SDL_SetModState(SDL_Keymod(SDL_KMOD_LCTRL | SDL_KMOD_LALT));
    if (!pen(SDL_EVENT_PEN_DOWN,200,300) || !pen(SDL_EVENT_PEN_MOTION,260,380)
        || !pen(SDL_EVENT_PEN_AXIS,260,380)) return false;
    input = sdl_event_loop(&m,&p);
    if (!p.pen_scrub_hold || p.num_point_results || !p.tablet.has_tilt) return false;
    p.pointer = {0,0};
    drag_brush_size_start(&m,p.pointer);
    brush.by_distance = true;
    drag_brush_size_tick(&m,&input);
    if (brush.outline_point!=v2i{200,300} || drag_brush_position(&m)!=v2i{260,380}
        || milton_get_brush_radius(&m)!=50) return false;
    brush.by_distance = false;
    drag_brush_size_tick(&m,&input);
    if (milton_get_brush_radius(&m)!=69 || !pen(SDL_EVENT_PEN_UP,260,380)) return false;
    sdl_event_loop(&m,&p);
    drag_brush_size_stop(&m);
    SDL_SetModState(SDL_KMOD_NONE);
    if (m.current_mode!=MiltonMode::PEN || p.pen_scrub_hold || p.pen_zoom_hold) return false;

    // The OS mouse may be parked near the screen center while the pen is
    // elsewhere. Replay both tagged and untagged motion across a tip lift.
    SDL_Event mouse{};
    mouse.type = SDL_EVENT_MOUSE_MOTION;
    mouse.motion.x = 390;
    mouse.motion.y = 290;
    if (!pen(SDL_EVENT_PEN_DOWN,80,90) || !pen(SDL_EVENT_PEN_MOTION,120,130)
        || !SDL_PushEvent(&mouse) || !pen(SDL_EVENT_PEN_UP,120,130)) return false;
    input = sdl_event_loop(&m,&p);
    if (!(input.flags & MiltonInputFlags_END_STROKE) || p.pointer!=v2i{120,130}) return false;
    if (!SDL_PushEvent(&mouse)) return false;
    mouse.motion.which = SDL_PEN_MOUSEID;
    SDL_Event reset{};
    reset.type = SDL_EVENT_PEN_AXIS;
    reset.paxis.which = 1;
    reset.paxis.axis = SDL_PEN_AXIS_PRESSURE;
    reset.paxis.x = 390;
    reset.paxis.y = 290;
    if (!SDL_PushEvent(&mouse) || !SDL_PushEvent(&reset)) return false;
    sdl_event_loop(&m,&p);
    if (p.pointer!=v2i{120,130} || p.num_point_results) return false;
    hover.pmotion.x = 125;
    hover.pmotion.y = 135;
    if (!SDL_PushEvent(&hover)) return false;
    sdl_event_loop(&m,&p);
    if (p.pointer!=v2i{125,135} || p.num_point_results) return false;
    hover.type = SDL_EVENT_PEN_PROXIMITY_OUT;
    mouse.motion.which = 0;
    if (!SDL_PushEvent(&hover) || !SDL_PushEvent(&mouse)) return false;
    sdl_event_loop(&m,&p);
    return !p.tablet.proximity && p.pointer==v2i{390,290};
}

static bool
test_input_priority()
{
    if ( !SDL_Init(SDL_INIT_EVENTS) ) {
        fprintf(stderr, "Input priority: cannot initialize SDL events: %s\n", SDL_GetError());
        return false;
    }
    ImGui::CreateContext();
    SDL_SetModState(SDL_KMOD_NONE);
    if (!test_pen_shortcuts()) {
        fprintf(stderr,"Pen zoom or brush resize failed\n");
        return false;
    }
    SDL_Event key = {};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.key = SDLK_Z;
    key.key.scancode = SDL_SCANCODE_Z;
    key.key.mod = SDL_KMOD_LCTRL;
    bool passed = SDL_PushEvent(&key) == 1;
    CanvasTileCache cache = {};
    cache.can_build = true;
    cache.deadline = ~0ULL;
    // Queue input after a reconstruction has started. Cancellation
    // must latch across cook/draw calls without draining the key.
    cache.worker.poll_cache=&cache;
    passed = passed && gpu_render_cancelled(&cache.worker) && !cache.can_build;
    cache.can_build=true;
    passed = passed && gpu_render_cancelled(&cache.worker);
    passed = passed && !tile_time_available(&cache) && !cache.can_build;
    cache.can_build = true;
    cache.jobs = 1;
    passed = passed && !tile_time_available(&cache) && !cache.can_build;
    SDL_Event queued = {};
    passed = passed && SDL_PeepEvents(&queued, 1, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN) == 1
             && queued.key.key == SDLK_Z && queued.key.mod == SDL_KMOD_LCTRL;
    cache.can_build = true;
    passed = passed && tile_time_available(&cache);
    SDL_Event mouse = {};
    mouse.type = SDL_EVENT_MOUSE_MOTION;
    passed = passed && SDL_PushEvent(&mouse) == 1 && tile_time_available(&cache);
    passed = passed && SDL_PeepEvents(&queued, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION) == 1;
    mouse.type = SDL_EVENT_MOUSE_WHEEL;
    passed = passed && SDL_PushEvent(&mouse) == 1
             && !tile_time_available(&cache) && !cache.can_build;
    passed = passed && SDL_PeepEvents(&queued, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_MOUSE_WHEEL) == 1;

    Milton milton = {};
    MiltonSettings settings = {};
    PlatformState platform = {};
    MiltonInput input = {};
    milton.settings = &settings;
    set_default_bindings(&settings.bindings);
    shortcut_handle_key(&milton, &platform, &key, &input, false);
    passed = passed && (input.flags & MiltonInputFlags_UNDO);
    SDL_SetModState(SDL_KMOD_LCTRL);
    key.key.mod = SDL_KMOD_NONE;
    input.flags = 0;
    shortcut_handle_key(&milton, &platform, &key, &input, false);
    passed = passed && !(input.flags & MiltonInputFlags_UNDO);

    SDL_SetModState(SDL_KMOD_NONE);
    binding(&settings.bindings, Modifier_SPACE, 'z', Action_UNDO);
    platform.is_space_down = true;
    shortcut_handle_key(&milton, &platform, &key, &input, false);
    passed = passed && (input.flags & MiltonInputFlags_UNDO);
    ImGui::GetIO().WantCaptureKeyboard = true;
    key.key.mod = SDL_KMOD_LALT;
    passed = passed && !shortcut_handle_key(&milton, &platform, &key, &input, false);

    ImGuiIO& io = ImGui::GetIO();
    io.WantCaptureKeyboard = false;
    platform.is_space_down = false;
    milton_set_gui_visibility(&milton, true);
    key.key.key = SDLK_TAB;
    key.key.scancode = SDL_SCANCODE_TAB;
    key.key.mod = SDL_KMOD_NONE;
    const size_t visibility = get_gui_visibility_index(&milton);
    for ( int i = 0; i < 6; ++i ) {
        passed = passed && shortcut_handle_key(&milton, &platform, &key, &input, false);
        const bool expected_visible = (i % 2) != 0;
        passed = passed && !ImGui::IsKeyDown(ImGuiKey_Tab)
                 && milton.mode_gui_visibility[visibility] == expected_visible;

        key.key.repeat = 1;
        passed = passed && shortcut_handle_key(&milton, &platform, &key, &input, false);
        passed = passed && !ImGui::IsKeyDown(ImGuiKey_Tab)
                 && milton.mode_gui_visibility[visibility] == expected_visible;
        key.key.repeat = 0;
    }
    io.WantCaptureKeyboard = true;
    passed = passed && !shortcut_handle_key(&milton, &platform, &key, &input, false) && milton.mode_gui_visibility[visibility];
    MiltonGui gui = {};
    gui.menu_visible = true;
    milton.gui = &gui;
    io.WantCaptureKeyboard = false;
    key.key.key = SDLK_M;
    key.key.scancode = SDL_SCANCODE_M;
    input.mode_to_set = MiltonMode::MODE_COUNT;
    shortcut_handle_key(&milton, &platform, &key, &input, false);
    passed = passed && input.mode_to_set == MiltonMode::MEMBRANE && gui.menu_visible;
    CanvasState canvas{};
    AnimationTimeline timeline;
    canvas.animation = &timeline;
    milton.canvas = &canvas;
    gui.show_animation = true;
    settings_init(&settings);
    set_default_bindings(&settings.bindings);
    auto press = [&](SDL_Keycode code, bool repeat=false) {
        SDL_Event e{};
        e.type = SDL_EVENT_KEY_DOWN;
        e.key.key = code;
        e.key.repeat = repeat;
        return shortcut_handle_key(&milton,&platform,&e,&input,false);
    };
    timeline.layer = 1;
    timeline.keys[1] = {{0,3,true},{3,8,false},{12,16,true},{24,26,true}};
    timeline.keys[2] = {{1,2,true}};
    passed = passed && press(SDLK_Z) && timeline.frame==0 &&
             press(SDLK_X) && timeline.frame==3 && press(SDLK_X,true) && timeline.frame==12 &&
             press(SDLK_X) && timeline.frame==12 && press(SDLK_Z) && timeline.frame==3;
    timeline.seek(6);
    passed = passed && press(SDLK_Z) && timeline.frame==0;
    timeline.seek(6);
    passed = passed && press(SDLK_X) && timeline.frame==12;
    timeline.seek(9);
    passed = passed && press(SDLK_Z) && timeline.frame==3;
    timeline.seek(9);
    passed = passed && press(SDLK_X) && timeline.frame==12;
    timeline.set_range_start(2);
    timeline.seek(3);
    passed = passed && press(SDLK_Z) && timeline.frame==3;
    timeline.set_range_start(0);
    timeline.layer = 3;
    passed = passed && press(SDLK_X) && press(SDLK_Z) && timeline.frame==3;
    timeline.layer = 1;
    passed = passed && press(SDLK_C) && timeline.playing &&
             press(SDLK_C,true) && timeline.playing && press(SDLK_C) && !timeline.playing;
    binding(&settings.bindings,Modifier_NONE,'p',Action_ANIMATION_PLAY);
    passed = passed && !press(SDLK_C) && press(SDLK_P) && timeline.playing;
    timeline.seek(timeline.playback_end-1);
    passed = passed && press(SDLK_P) && timeline.playing && timeline.frame==timeline.playback_start;
    auto tap = [&](u64 elapsed, Uint32 interrupt=0) {
        timeline.playing = false;
        SDL_Event e{};
        e.type = SDL_EVENT_KEY_DOWN;
        e.key.key = SDLK_SPACE;
        e.key.timestamp = 1000000000;
        animation_space_event(&milton,&platform,e);
        platform.is_space_down = true;
        if (interrupt) {
            SDL_Event contact{};
            contact.type = interrupt;
            animation_space_event(&milton,&platform,contact);
        }
        e.key.repeat = true;
        e.key.timestamp += elapsed;
        animation_space_event(&milton,&platform,e);
        e.type = SDL_EVENT_KEY_UP;
        animation_space_event(&milton,&platform,e);
        platform.is_space_down = false;
        return timeline.playing;
    };
    passed = passed && settings.space_tap_ms==250 && tap(250000000) && !tap(250000001) &&
             !tap(10000000,SDL_EVENT_MOUSE_BUTTON_DOWN) && !tap(10000000,SDL_EVENT_PEN_DOWN) &&
             !tap(10000000,SDL_EVENT_FINGER_DOWN) && !tap(10000000,SDL_EVENT_WINDOW_FOCUS_LOST) &&
             !tap(10000000,SDL_EVENT_KEY_DOWN);
    platform.is_pointer_down = true;
    passed = passed && !tap(10000000);
    platform.is_pointer_down = false;
    settings.space_tap_ms = 50;
    passed = passed && !tap(51000000) && tap(49000000);
    settings.space_tap_playback = 0;
    passed = passed && !tap(10000000);
    settings.space_tap_playback = 1;
    gui.show_animation = false;
    passed = passed && !tap(10000000) && !press(SDLK_X);
    gui.show_animation = true;
    settings.space_tap_ms = 250;
    SDL_Event space{};
    space.type = SDL_EVENT_KEY_DOWN;
    space.key.key = SDLK_SPACE;
    space.key.scancode = SDL_SCANCODE_SPACE;
    SDL_Event release = space;
    release.type = SDL_EVENT_KEY_UP;
    passed = passed && SDL_PushEvent(&space) && SDL_PushEvent(&release);
    sdl_event_loop(&milton,&platform);
    passed = passed && timeline.playing && !platform.is_space_down;
    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_RIGHT;
    passed = passed && SDL_PushEvent(&space) && SDL_PushEvent(&down) && SDL_PushEvent(&release);
    sdl_event_loop(&milton,&platform);
    passed = passed && timeline.playing && !platform.is_space_down;
    ImGui::DestroyContext();
    SDL_Quit();
    fprintf(passed ? stdout : stderr,
            "Input priority: queued keys preempt first/subsequent tile jobs without consumption; event-time shortcut modifiers: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_brush_resize_by_distance()
{
    MiltonDragBrush drag = {};
    drag.outline_point = v2i{100, 100};
    i32 radius = 7;
    // A tap that never moves keeps the size; any drag, even a short one, sizes the diameter to the
    // screen distance in any direction, including after coming back near the start.
    bool passed = !drag_brush_distance_radius(&drag, v2i{100, 100}, &radius) && radius == 7;
    passed = passed && drag_brush_distance_radius(&drag, v2i{103, 100}, &radius) && radius == 2;
    passed = passed && drag_brush_distance_radius(&drag, v2i{100, 110}, &radius) && radius == 5;
    passed = passed && drag_brush_distance_radius(&drag, v2i{70, 60}, &radius) && radius == 25;
    passed = passed && drag_brush_distance_radius(&drag, v2i{101, 100}, &radius) && radius == 1;
    passed = passed && drag_brush_distance_radius(&drag, v2i{2000, 100}, &radius) && radius == MILTON_MAX_BRUSH_SIZE;
    if ( !passed ) { fprintf(stderr, "Ctrl+Alt distance brush resize did not size correctly\n"); }
    return passed;
}

static bool
test_brush_resize_priority()
{
    Milton milton = {};
    MiltonGui gui = {};
    CanvasView view = {};
    MiltonDragBrush drag = {};
    view.scale = 1024;
    milton.gui = &gui;
    milton.view = &view;
    milton.drag_brush = &drag;
    milton.current_mode = MiltonMode::PEN;
    milton.brush_sizes[BrushEnum_PEN] = 20;
    bool passed = !brush_resize_active(&milton, 0);
    milton_increase_brush_size(&milton);
    u32 changed_at = milton.render_settings.brush_resize_changed_at;
    passed = passed && milton_get_brush_radius(&milton) == 21
             && brush_resize_active(&milton, changed_at)
             && brush_resize_active(&milton, changed_at + 119)
             && !brush_resize_active(&milton, changed_at + 120);
    milton.current_mode = MiltonMode::DRAG_BRUSH_SIZE;
    drag.brush_idx = BrushEnum_PEN;
    passed = passed && brush_resize_active(&milton, 1000) && brush_resize_active(&milton, 6000);
    milton.brushes[BrushEnum_PEN].shape = BrushShape_RECTANGLE;
    milton.brushes[BrushEnum_PEN].shape_aspect = 0.25f;
    i32 shape = 0;
    f32 aspect = 1, angle = 0;
    get_outline_shape(&milton, &shape, &aspect, &angle);
    passed = passed && shape == BrushShape_RECTANGLE && aspect == 0.25f;
    milton.current_mode = MiltonMode::PEN;
    passed = passed && brush_resize_active(&milton, 6119) && !brush_resize_active(&milton, 6120);
    gui.flags |= MiltonGuiFlags_SHOWING_PREVIEW;
    passed = passed && brush_resize_active(&milton, 7000) && brush_resize_active(&milton, 12000);
    milton.working_stroke.num_points = 1;
    passed = passed && !brush_resize_active(&milton, 12001);
    milton.working_stroke.num_points = 0;
    gui.flags &= ~MiltonGuiFlags_SHOWING_PREVIEW;
    passed = passed && !brush_resize_active(&milton, 12002);
    fprintf(passed ? stdout : stderr, "Brush resizing: keyboard, held scrub, slider, shape, settling and drawing priority: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}


static bool
test_image_writer()
{
    PATH_CHAR dir[MAX_PATH]{},path[MAX_PATH]{};
    if (!platform_create_temp_directory(TO_PATH_STR("export"),dir,MAX_PATH)) return false;
    int length=PATH_SNPRINTF(path,MAX_PATH,TO_PATH_STR("%s/output.png"),dir);
    bool ok=length>0 && length<MAX_PATH;
    for (int w:{4095,4096,4097}) {
        ImageWriter writer;
        ok=ok && writer.open(path,{w,4096})==TXT_Count && writer.stream==(w>4096);
    }
    PATH_CHAR jpg[MAX_PATH]{};
    int n=PATH_SNPRINTF(jpg,MAX_PATH,TO_PATH_STR("%s/output.jpg"),dir);
    ok=ok && n>0 && n<MAX_PATH;
    for (int w:{16383,16384,16385}) {
        ImageWriter writer;
        ok=ok && writer.open(jpg,{w,8192})==(w>16384 ? TXT_export_large_jpeg : TXT_Count);
    }
    // A scanline spanning several deflate blocks, followed by another band.
    v2i size{17000,3};
    std::vector<u8> pixels(size.w*size.h*4);
    for (size_t i=0;i<pixels.size();++i) pixels[i]=u8(i*31);
    for (bool stream:{false,true}) {
        ImageWriter writer;
        ok=ok && writer.open(path,size)==TXT_Count;
        if (!ok) break;
        if (stream) {
            writer.stream=true;
            ok=writer.header() && writer.rows(pixels.data(),1)
                && writer.rows(pixels.data()+size.w*4,2);
        } else ok=writer.rows(pixels.data(),size.h);
        ok=ok && writer.finish();
        if (!ok) break;
        // A failed replacement must leave the previous complete file intact.
        {
            ImageWriter interrupted;
            ok=interrupted.open(path,size)==TXT_Count && !interrupted.finish();
        }
        FILE* file=platform_fopen(path,TO_PATH_STR("rb"));
        if (!file) { ok=false; break; }
        std::vector<u8> encoded(pixels.size()+4096);
        int bytes=(int)fread(encoded.data(),1,encoded.size(),file);
        fclose(file);
        int w=0,h=0,c=0;
        auto* decoded=stbi_load_from_memory(encoded.data(),bytes,&w,&h,&c,4);
        ok=ok && decoded && w==size.w && h==size.h && !memcmp(decoded,pixels.data(),pixels.size());
        stbi_image_free(decoded);
    }
    if (length>0 && length<MAX_PATH) persist_remove_file(path);
    platform_remove_temp_directory(dir);
    return ok;
}

static bool
test_export_resolution()
{
    if (!test_export_progress()) { fprintf(stderr,"Export progress failed\n"); return false; }
    if (!test_image_writer()) { fprintf(stderr,"Image writer failed\n"); return false; }
    v2l landscape = {3, 2};
    v2i limits = {4096, 4096};
    auto matches = [](v2i size, i32 width, i32 height) {
        return size.w == width && size.h == height;
    };
    bool passed = matches(export_linked_resolution({1920,1080},export_limits(FileKind_GIF),0,1920),1024,576)
               && matches(export_linked_resolution({1080,1920},export_limits(FileKind_GIF),1,1920),576,1024)
               && matches(export_linked_resolution(landscape, limits, 0, 3000), 3000, 2000)
               && matches(export_linked_resolution(landscape, limits, 1, 2000), 3000, 2000)
               && matches(export_linked_resolution(landscape, limits, 0, 1), 2, 1)
               && matches(export_linked_resolution({2, 3}, limits, 1, 0), 1, 2)
               && matches(export_linked_resolution({1, 100}, limits, 1, -4), 1, 100)
               && matches(export_linked_resolution(landscape, {4096, 2000}, 0, INT64_MAX), 3000, 2000)
               && matches(export_linked_resolution({100, 1}, {80, 80}, 0, 1), 0, 0);
    if ( !passed ) {
        fprintf(stderr, "Export resolution constraints failed.\n");
        return false;
    }

    init_localization();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = ImVec2(600, 400);
    io.Fonts->AddFontDefault();
    io.Fonts->Build();

    Exporter exporter = {};
    ImVec2 width, height, minus, plus;
    auto frame = [&](ImVec2 mouse, bool down = false, const char* text = NULL, bool enter = false) {
        io.MousePos = mouse;
        io.MouseDown[0] = down;
        io.AddKeyEvent(ImGuiKey_Enter, enter);
        if ( text ) { io.AddInputCharactersUTF8(text); }
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20, 20));
        ImGui::SetNextWindowSize(ImVec2(350, 240));
        ImGui::Begin("Export resolution test");
        ImVec2 start = ImGui::GetCursorScreenPos();
        float row = ImGui::GetFrameHeightWithSpacing();
        width = ImVec2(start.x + 5, start.y + ImGui::GetTextLineHeightWithSpacing() + 5);
        height = ImVec2(width.x, width.y + row);
        minus = ImVec2(width.x, height.y + row);
        plus = ImVec2(minus.x + ImGui::CalcTextSize("-").x + 2 * ImGui::GetStyle().FramePadding.x
                                + ImGui::GetStyle().ItemSpacing.x, minus.y);
        gui_export_resolution(&exporter, {300, 200}, limits);
        ImGui::End();
        ImGui::Render();
    };
    auto click = [&](ImVec2 pos) {
        frame(pos, true);
        frame(pos);
    };

    frame(ImVec2(0, 0));
    passed &= matches(exporter.resolution, 300, 200);
    click(width);
    frame(width, false, "3000");
    frame(width, false, NULL, true);
    passed &= matches(exporter.resolution, 3000, 2000);
    frame(width);
    click(minus);
    passed &= matches(exporter.resolution, 1500, 1000);
    click(plus);
    passed &= matches(exporter.resolution, 3000, 2000);

    click(height);
    frame(height, false, "3");
    passed &= matches(exporter.resolution, 3000, 2000);
    click(ImVec2(325, 210));
    passed &= matches(exporter.resolution, 5, 3);
    click(width);
    frame(width, false, "1");
    passed &= matches(exporter.resolution, 5, 3);
    frame(width, false, NULL, true);
    passed &= matches(exporter.resolution, 2, 1);

    ImGui::DestroyContext();
    if ( !passed ) { fprintf(stderr, "Export resolution widget interaction failed.\n"); }
    return passed;
}
