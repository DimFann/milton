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
