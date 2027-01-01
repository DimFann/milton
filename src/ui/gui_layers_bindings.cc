// Portions from upstream src/gui.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

gui_layer_window(MiltonInput* input, PlatformState* platform, Milton* milton, PlatformSettings* prefs, b32 reset_gui)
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
    }
    if ( reset_gui ) {
        gui->panel_width = ui_scale*240;
        gui->picker_size = 0;
        gui->bookmarks_height = 0;
        gui->picker_collapsed = gui->layers_collapsed = gui->bookmarks_collapsed = false;
    }

    const f32 title_h = (f32)gui_panel_title_height(ui_scale);
    const f32 panel_top = (f32)gui_menu_bar_height(ui_scale);
    const f32 layers_min = ui_scale*140;
    const f32 bookmarks_min = ui_scale*60;
    const f32 grip = ui_scale*6;
    const GuiDockSide color_side = gui_dock_column(gui, gui->panes[GuiPane_COLOR].side);
    const GuiDockSide layers_side = gui_dock_column(gui, gui->panes[GuiPane_LAYERS].side);
    const GuiDockSide bookmarks_side = gui_dock_column(gui, gui->panes[GuiPane_BOOKMARKS].side);

    ColorPicker& picker = gui->picker;
    const Rect old_bounds = picker.bounds;
    const i32 old_panel_left = picker.panel_left;
    const i32 old_panel_right = picker.panel_right;
    const i32 old_controls_height = picker.controls_height;
    const f32 old_max_size = gui->picker_max_size;
    picker.controls_height = (i32)ceilf(2 * ImGui::GetStyle().WindowPadding.y + ImGui::GetFrameHeight()
                                        + 2 * ImGui::GetFrameHeightWithSpacing());
    // Lay out the wheel first, then reserve room for the panes docked beneath it.
    gui_anchor_picker_top_right(gui, milton->view->screen_size.w);
    Rect pbounds = get_bounds_for_picker_and_colors(&picker);
    const f32 width = (f32)(pbounds.right - pbounds.left);
    const f32 extra = (f32)(pbounds.bottom - picker.bounds.bottom);
    f32 below_min = 0.0f;
    if ( color_side != GuiDock_FLOATING ) {
        if ( layers_side == color_side ) { below_min += gui->layers_collapsed ? title_h : layers_min; }
        if ( bookmarks_side == color_side ) { below_min += gui->bookmarks_collapsed ? title_h : bookmarks_min; }
    }
    const f32 picker_top = color_side == GuiDock_FLOATING ? panel_top : (f32)gui->picker_title_y;
    gui->picker_max_size = max(display.y - picker_top - title_h - extra - below_min, 1.0f);
    if ( gui->picker_max_size != old_max_size ) {
        gui_anchor_picker_top_right(gui, milton->view->screen_size.w);
        pbounds = get_bounds_for_picker_and_colors(&picker);
    }
    if ( color_side == GuiDock_FLOATING ) {
        const f32 height = gui->picker_collapsed ? title_h : (f32)(pbounds.bottom - gui->picker_title_y);
        GuiPanePlacement& placement = gui->panes[GuiPane_COLOR];
        placement.position.y = clamp(placement.position.y, panel_top, max(panel_top, display.y - height));
        if ( (i32)placement.position.y != gui->picker_title_y ) {
            gui_anchor_picker_top_right(gui, milton->view->screen_size.w);
            pbounds = get_bounds_for_picker_and_colors(&picker);
        }
    }
    if ( old_bounds.left != picker.bounds.left || old_bounds.top != picker.bounds.top
         || old_bounds.right != picker.bounds.right || old_bounds.bottom != picker.bounds.bottom
         || old_panel_left != picker.panel_left || old_panel_right != picker.panel_right
         || old_controls_height != picker.controls_height ) {
        gpu_update_picker(milton->renderer, &picker);
    }

    const ImVec2 color_pos((f32)pbounds.left, (f32)gui->picker_title_y);
    const f32 picker_bottom = gui->picker_collapsed ? color_pos.y + title_h : (f32)pbounds.bottom;
    const f32 wheel = (f32)(picker.bounds.bottom - picker.bounds.top);
    const f32 wanted_bookmarks = gui->bookmarks_height > 0 ? gui->bookmarks_height
                                                          : 0.5f * (extra + width);
    ImVec2 pane_pos[GuiPane_COUNT] = {color_pos};
    f32 pane_height[GuiPane_COUNT] = {picker_bottom - color_pos.y};
    const GuiDockSide dock_sides[] = {GuiDock_LEFT, GuiDock_RIGHT, GuiDock_OUTER_LEFT, GuiDock_OUTER_RIGHT};
    for ( GuiDockSide side : dock_sides ) {
        const bool has_layers = layers_side == side;
        const bool has_bookmarks = bookmarks_side == side;
        const f32 x = gui_dock_pane_x(gui, side, display.x, width);
        const f32 y = color_side == side ? picker_bottom : gui_dock_contents_top(gui, side, panel_top);
        const f32 available = max(display.y - y, (has_layers && has_bookmarks ? 2 : 1)*title_h);
        f32 layers_h = has_layers && gui->layers_collapsed ? title_h : 0.0f;
        f32 bookmarks_h = has_bookmarks && gui->bookmarks_collapsed ? title_h : 0.0f;
        if ( has_bookmarks && !gui->bookmarks_collapsed ) {
            if ( has_layers && !gui->layers_collapsed ) {
                const f32 most = max(available - layers_min, title_h);
                bookmarks_h = clamp(wanted_bookmarks, min(bookmarks_min, most), most);
            } else {
                bookmarks_h = has_layers ? available - layers_h : available;
            }
        }
        if ( has_layers && !gui->layers_collapsed ) { layers_h = available - bookmarks_h; }
        if ( has_layers ) {
            pane_pos[GuiPane_LAYERS] = ImVec2(x, y);
            pane_height[GuiPane_LAYERS] = layers_h;
        }
        if ( has_bookmarks ) {
            pane_pos[GuiPane_BOOKMARKS] = ImVec2(x, y + layers_h);
            pane_height[GuiPane_BOOKMARKS] = bookmarks_h;
        }
    }
    for ( int pane = GuiPane_LAYERS; pane < GuiPane_TOOL_OPTIONS; ++pane ) {
        const GuiPanePlacement& placement = gui->panes[pane];
        if ( placement.side != GuiDock_FLOATING ) { continue; }
        const bool layers = pane == GuiPane_LAYERS;
        const bool collapsed = layers ? gui->layers_collapsed : gui->bookmarks_collapsed;
        const f32 height = collapsed ? title_h : (layers ? ui_scale*300 : wanted_bookmarks);
        pane_height[pane] = clamp(height, title_h, max(title_h, display.y - panel_top));
        pane_pos[pane] = ImVec2(clamp(placement.position.x, 0.0f, max(0.0f, display.x - width)),
                               clamp(placement.position.y, panel_top,
                                     max(panel_top, display.y - pane_height[pane])));
    }

    // The inner edge of either column adjusts the shared width.
    static f32 start_width = 0;
    static f32 start_picker = 0;
    static f32 start_bookmarks = 0;
    if ( ImGui::IsMouseClicked(0) ) {
        start_width = gui->panel_width;
        start_picker = wheel;
        start_bookmarks = pane_height[GuiPane_BOOKMARKS];
    }
    ImVec2 delta = {};
    bool resized = false;
    for ( GuiDockSide side : dock_sides ) {
        f32 bottom = gui_dock_contents_top(gui, side, panel_top);
        for ( int i = 0; i < GuiPane_TOOL_OPTIONS; ++i ) {
            if ( gui_dock_column(gui, gui->panes[i].side) == side ) {
                bottom = max(bottom, pane_pos[i].y + pane_height[i]);
            }
        }
        if ( bottom <= panel_top ) { continue; }
        const f32 x = gui_dock_pane_x(gui, side, display.x, width);
        const bool behind_toolbar = side == GuiDock_OUTER_LEFT || side == GuiDock_OUTER_RIGHT;
        if ( behind_toolbar && bottom < display.y ) {
            gui_draw_dock_background(side, ImVec2(x, bottom), ImVec2(width, display.y - bottom));
        }
        const bool left = gui_dock_is_left(side);
        const char* handle = side == GuiDock_OUTER_LEFT ? "##outer_left_panel_width"
                           : side == GuiDock_OUTER_RIGHT ? "##outer_right_panel_width"
                           : left ? "##left_panel_width" : "##panel_width_handle";
        if ( panel_resize_handle(handle,
                                 ImVec2(x + (left ? width : 0.0f) - grip*0.5f, panel_top),
                                 ImVec2(grip, bottom - panel_top), &delta) ) {
            gui->panel_width = start_width + (left ? delta.x : -delta.x);
            resized = true;
        }
    }
    if ( !gui->picker_collapsed
         && panel_resize_handle("##picker_height_handle", ImVec2(color_pos.x, picker_bottom - grip*0.5f),
                                ImVec2(width, grip), &delta) ) {
        const f32 size = start_picker + delta.y;
        gui->picker_size = (size >= width - 1) ? 0.0f : max(size, 1.0f);
        resized = true;
    }
    if ( layers_side == bookmarks_side && layers_side != GuiDock_FLOATING
         && !gui->layers_collapsed && !gui->bookmarks_collapsed
         && panel_resize_handle("##bookmarks_height_handle",
                                ImVec2(pane_pos[GuiPane_BOOKMARKS].x, pane_pos[GuiPane_BOOKMARKS].y - grip*0.5f),
                                ImVec2(width, grip), &delta) ) {
        gui->bookmarks_height = clamp(start_bookmarks - delta.y, bookmarks_min,
            max(pane_height[GuiPane_LAYERS] + pane_height[GuiPane_BOOKMARKS] - layers_min, bookmarks_min));
        resized = true;
    }
    if ( resized && platform ) { platform->force_next_frame = true; }

    char color_title[128];
    snprintf(color_title, sizeof(color_title), "%s###color_picker", loc(TXT_color));
    if ( gui_begin_docked_panel(color_title, color_pos, ImVec2(width, pane_height[GuiPane_COLOR]),
                                &gui->picker_collapsed, false, gui, GuiPane_COLOR, platform) ) {
        gui_draw_picker_contents(input, milton);
    }
    ImGui::End();

    static b32 is_renaming = false;
    static i32 layer_renaming_idx = -1;
    static b32 focus_rename_field = false;
    static b32 deleting = false;
    static int merge_stage = 0;  // 1 below hidden (error), 2 selected hidden (unhide?), 3 confirm
    static b32 merge_open = false;

    if ( gui_begin_docked_panel(loc(TXT_layers), pane_pos[GuiPane_LAYERS],
                                ImVec2(width, pane_height[GuiPane_LAYERS]), &gui->layers_collapsed,
                                false, gui, GuiPane_LAYERS, platform) ) {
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
                if ( ImGui::SliderInt("##level", &e->blur.kernel_size, 2, 100, loc(TXT_ui_blur_0f)) ) {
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
            const f32 row_w = ImGui::GetContentRegionAvail().x;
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
            if ( eye_hovered ) { ImGui::SetTooltip("%s", visible ? loc(TXT_ui_hide_layer) : loc(TXT_ui_show_layer)); }

            const f32 icon_x = eye_pos.x + eye + ui_scale*6;
            const f32 name_x = icon_x + eye + ui_scale*6;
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
                    if (canvas->animation) { animation_focus_layer(canvas,layer); }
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
                if (ImGui::BeginPopupContextItem("layer_type")) {
                    const char* label = loc(layer->animated() ? TXT_convert_static : TXT_convert_animation);
                    if (ImGui::MenuItem(label) && (!layer->animated() ||
                        platform_dialog_yesno(loc(TXT_remove_layer_frames),label))) {
                        milton_set_working_layer(milton,layer);
                        animation_convert_layer(milton,layer);
                        input->flags |= MiltonInputFlags_ANIMATION_CHANGED;
                    }
                    ImGui::EndPopup();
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
                    ImGui::GetWindowDrawList()->AddImage(gui_texture_id(tex), eye_pos,
                                                         ImVec2(eye_pos.x + eye, eye_pos.y + eye),
                                                         ImVec2(0, 0), ImVec2(1, 1), tint);
                }
                else {
                    ImGui::GetWindowDrawList()->AddText(
                        ImVec2(eye_pos.x, p.y + (row_h - ImGui::GetFontSize())*0.5f), tint, visible ? "o" : "-");
                }
            }

            gui_layer_type_icon(ImVec2(icon_x,eye_pos.y),eye,layer->animated());
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + row_h + ui_scale*2));
            ImGui::PopID();
            layer = layer->prev;
        }
        // Commit the final custom row extent to the child scrolling region.
        ImGui::Dummy(ImVec2(0, 0));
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
                auto* upper = milton->canvas->working_layer;
                const bool animated = upper->prev && (upper->animated() || upper->prev->animated());
                const bool can_merge = upper->prev && !animated;
                if ( !can_merge ) { ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f); }
                if ( gui_icon_button("merge_down", GuiIcon_MERGE_DOWN, loc(TXT_ui_merge_down), ImVec2(bw, 0),
                                     floorf(ImGui::GetFrameHeight()*0.8f)) && can_merge ) {
                    Layer* wl = milton->canvas->working_layer;
                    if ( !(wl->prev->flags & LayerFlags_VISIBLE) ) { merge_stage = 1; }
                    else if ( !(wl->flags & LayerFlags_VISIBLE) ) { merge_stage = 2; }
                    else { merge_stage = 3; }
                    merge_open = true;
                }
                if ( !can_merge ) { ImGui::PopStyleVar(); }
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(animated ? TXT_merge_static_only : TXT_ui_combine_this_layer_s_strokes_into_the)); }
                ImGui::SameLine();
            }
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 3*bw - 2*st.ItemSpacing.x - st.WindowPadding.x);
            const f32 icon_side = floorf(ImGui::GetFrameHeight()*0.8f);
            if ( gui_icon_button("new_layer", GuiIcon_ADD, "+", ImVec2(bw, 0), icon_side) ) {
                milton_new_layer(milton);
                if (canvas->animation) { animation_focus_layer(canvas,canvas->working_layer); }
                input->flags |= MiltonInputFlags_ANIMATION_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_new_static_layer)); }
            ImGui::SameLine();
            if (ImGui::Button("##new_animation_layer",ImVec2(bw,0))) {
                milton_new_layer(milton);
                canvas->working_layer->flags |= LayerFlags_ANIMATION;
                animation_focus_layer(canvas,canvas->working_layer);
                input->flags |= MiltonInputFlags_ANIMATION_CHANGED;
            }
            gui_layer_type_icon(ImGui::GetItemRectMin()+(ImGui::GetItemRectSize()-ImVec2(icon_side,icon_side))*0.5f,icon_side,true);
            if (ImGui::IsItemHovered()) { ImGui::SetTooltip("%s",loc(TXT_new_animation_layer)); }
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
            const char* title = merge_stage == 1 ? loc(TXT_ui_cannot_merge) : (merge_stage == 2 ? loc(TXT_ui_layer_hidden) : loc(TXT_ui_merge_down));
            if ( merge_open ) { ImGui::OpenPopup(title); merge_open = false; }
            if ( merge_stage != 0 && ImGui::BeginPopupModal(title, NULL, ImGuiWindowFlags_AlwaysAutoResize) ) {
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ui_scale*360);
                if ( merge_stage == 1 ) {
                    ImGui::TextWrapped(loc(TXT_ui_error_the_layer_below_s_is_hidden), wl->prev->name);
                    if ( ImGui::Button(loc(TXT_ok)) ) { ImGui::CloseCurrentPopup(); merge_stage = 0; }
                }
                else if ( merge_stage == 2 ) {
                    ImGui::TextWrapped(loc(TXT_ui_the_selected_layer_s_is_hidden_unhide), wl->name);
                    if ( ImGui::Button(loc(TXT_yes)) ) {
                        wl->flags |= LayerFlags_VISIBLE;
                        input->flags |= (i32)MiltonInputFlags_FULL_REFRESH;
                        ImGui::CloseCurrentPopup();
                        merge_stage = 3;
                        merge_open = true;
                    }
                    ImGui::SameLine();
                    if ( ImGui::Button(loc(TXT_no)) ) { ImGui::CloseCurrentPopup(); merge_stage = 0; }
                }
                else {
                    ImGui::TextWrapped(loc(TXT_ui_merge_s_down_into_s), wl->name, wl->prev->name);
                    ImGui::Spacing();
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.35f, 0.3f, 1.0f));
                    ImGui::TextWrapped("%s", loc(TXT_ui_this_cannot_be_undone_and_all_undo));
                    ImGui::PopStyleColor();
                    ImGui::TextWrapped("%s", loc(TXT_ui_the_original_strokes_eraser_scope_opacity_and));
                                            ImGui::Spacing();
                                            if ( ImGui::Button(loc(TXT_ui_merge)) ) {
                                                if ( layer_merge_down(milton) ) {
                                                    input->flags |= (i32)MiltonInputFlags_FULL_REFRESH;
                                                }
                                                ImGui::CloseCurrentPopup();
                                                merge_stage = 0;
                                            }
                                            ImGui::SameLine();
                                            if ( ImGui::Button(loc(TXT_cancel)) ) { ImGui::CloseCurrentPopup(); merge_stage = 0; }
                                        }
                                        ImGui::PopTextWrapPos();
                                        ImGui::EndPopup();
                                    }
                                }
                            } ImGui::End();

    gui_bookmark_window(input, milton, pane_pos[GuiPane_BOOKMARKS],
                        ImVec2(width, pane_height[GuiPane_BOOKMARKS]), platform);

    prefs->layer_window_width = (i32)gui->panel_width;
    prefs->picker_size = (i32)gui->picker_size;
    prefs->bookmarks_height = (i32)gui->bookmarks_height;
    prefs->panel_collapsed = (gui->picker_collapsed ? 1 : 0) | (gui->layers_collapsed ? 2 : 0)
                             | (gui->bookmarks_collapsed ? 4 : 0);
    for ( int i = 0; i < GuiPane_TOOL_OPTIONS; ++i ) {
        const GuiPanePlacement& pane = gui->panes[i];
        prefs->pane_side[i] = pane.side;
        prefs->pane_x[i] = (i32)pane.position.x;
        prefs->pane_y[i] = (i32)pane.position.y;
    }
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
        snprintf(out, size, "%s", loc(TXT_ui_unbound));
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
    snprintf(out, size, "%s%s%s%s%s%s",
             (b->modifiers & Modifier_SPACE) ? loc(TXT_space_prefix) : "",
             (b->modifiers & Modifier_WIN) ? "Win+" : "",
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
        if ( nb->modifiers == Modifier_NONE ) {
            if ( st->rotate_key == nb->bound_key ) { st->rotate_key = 0; }
            if ( st->rotate_alt_key == nb->bound_key ) { st->rotate_alt_key = 0; }
        }
    }
    // Press/release pair shares one key.
    Binding* rel = &st->bindings.bindings[ActionRelease_PEEK_OUT];
    Binding* press = &st->bindings.bindings[Action_PEEK_OUT];
    rel->bound_key = press->bound_key;
    rel->modifiers = press->modifiers;
}

static void
hotkey_resolve_rotate_conflicts(MiltonSettings* st, char key, char* other_key)
{
    if ( key == 0 ) { return; }
    if ( *other_key == key ) { *other_key = 0; }
    for ( int i = Action_FIRST; i < Action_COUNT; ++i ) {
        Binding* o = &st->bindings.bindings[i];
        if ( o->bound_key == key && o->modifiers == Modifier_NONE ) {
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
