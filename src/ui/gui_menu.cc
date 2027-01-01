// Portions from upstream src/gui.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

void
gui_menu(MiltonInput* input, PlatformState* platform, Milton* milton, b32& show_settings, b32* reset_gui)
{
    localization_bindings(&milton->settings->bindings);
    // Menu ----
    int menu_style_stack = 0;

    MiltonGui* gui = milton->gui;
    CanvasState* canvas = milton->canvas;

    if ( gui->menu_visible ) {
        if ( ImGui::BeginMainMenuBar() ) {
            if ( ImGui::BeginMenu(loc(TXT_file)) ) {
                if ( ImGui::MenuItem(loc(TXT_new_milton_canvas)) ) {
                    b32 save_file = false;
                    if ( layer::count_strokes(milton->canvas->root_layer) > 0 || canvas_has_animation(milton->canvas) ) {
                        if ( milton->flags & MiltonStateFlags_DEFAULT_CANVAS ) {
                            save_file = platform_dialog_yesno(loc(TXT_default_will_be_cleared), loc(TXT_dialog_save));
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
                                platform_dialog(loc(TXT_dialog_could_not_delete_contents_the_work_will_be),
                                                loc(TXT_ui_info));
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
                        if ( layer::count_strokes(milton->canvas->root_layer) > 0 || canvas_has_animation(milton->canvas) ) {
                            save_file = platform_dialog_yesno(loc(TXT_default_will_be_cleared), loc(TXT_dialog_save));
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
                                    platform_dialog(loc(TXT_could_not_delete_default_canvas),
                                                    loc(TXT_ui_info));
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
                if ( ImGui::MenuItem(loc(TXT_ui_save_milton_canvas)) ) {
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
                                            loc(TXT_ui_info));
                        }
                    }
                }
                if ( ImGui::MenuItem(loc(TXT_export_to_image_DOTS)) ) {
                    milton_enter_mode(milton, MiltonMode::EXPORTING);
                    gui->exporter.use_selection = false;
                }
                if ( ImGui::MenuItem(loc(TXT_ui_export_selected_area), NULL, false,
                                     selection_export_region(milton) != NULL) ) {
                    milton_enter_mode(milton, MiltonMode::EXPORTING);
                    gui->exporter.use_selection = true;
                }
                if ( ImGui::MenuItem(loc(TXT_settings)) && !show_settings ) {
                    milton_set_gui_visibility(milton, true);
                    show_settings = true;
                    *gui->original_settings = *milton->settings;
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
                if ( ImGui::MenuItem(loc(TXT_ui_optimize)) ) {
                    optimize_request(milton);
                }
                ImGui::EndMenu();
            }

            if ( ImGui::BeginMenu(loc(TXT_canvas), /*enabled=*/true) ) {
                if ( ImGui::BeginMenu(loc(TXT_set_background_color)) ) {
                    gui_background_picker(milton, BackgroundPickerSource_MENU);
                    ImGui::TextDisabled("%s", loc(TXT_ui_preview_is_approximate_until_released));
                    ImGui::EndMenu();
                }
                if (milton_coordinate_resolution(milton)==MLT_RESOLUTION_DEEP) {
                    auto* c = milton->canvas;
                    bool enabled = canvas_infinite_enabled(milton);
                    if (ImGui::MenuItem(loc(TXT_infinite_zoom),nullptr,enabled,!c->infinite)) {
                        c->infinite_requested = !enabled;
                        c->infinite_disabled = enabled;
                    }
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("%s",loc(c->infinite ? TXT_frames_active : TXT_frames_hint));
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
                if ( ImGui::MenuItem(loc(TXT_ui_hotkeys_detail)) ) {
                    gui->show_hotkeys = true;
                    milton_set_gui_visibility(milton, true);
                }
                if ( ImGui::MenuItem(loc(TXT_ui_tablet_input_settings)) ) {
                    if ( !show_settings ) { *gui->original_settings = *milton->settings; }
                    show_settings = true;
                    gui->focus_tablet_settings = true;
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
                        char key[64];
                        hotkey_label(&milton->settings->bindings.bindings[Action_SET_BRUSH_ALPHA_10 + i], key, sizeof(key));
                        snprintf(entry, array_count(entry), "%s %d%% - [%s]",
                                 loc(TXT_set_opacity_to), (int)(100 * opacities[i]), key);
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

                if ( ImGui::MenuItem(loc(TXT_ui_animation), NULL, &milton->gui->show_animation) ) {
                    milton_set_gui_visibility(milton, true);
                }

                if ( ImGui::MenuItem(loc(TXT_ui_flight_path), NULL, milton->gui->show_flight_path) ) {
                    milton->gui->show_flight_path = !milton->gui->show_flight_path;
                    milton_set_gui_visibility(milton, true);
                }

                if ( ImGui::MenuItem(loc(TXT_ui_perspective), NULL, milton->gui->show_perspective) ) {
                    milton->gui->show_perspective = !milton->gui->show_perspective;
                    milton_set_gui_visibility(milton, true);
                }

#if MILTON_ENABLE_PROFILING
                if ( ImGui::MenuItem(loc(TXT_ui_toggle_debug_data_backquote)) ) {
                    milton->viz_window_visible = !milton->viz_window_visible;
                }
#endif
                ImGui::EndMenu();
            }
            if ( ImGui::BeginMenu(loc(TXT_ui_language)) ) {
                if (ImGui::MenuItem("English", NULL, current_language() == Language::English))
                    set_language(Language::English);
                if (ImGui::MenuItem("Español", NULL, current_language() == Language::Spanish))
                    set_language(Language::Spanish);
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
                             loc(TXT_ui_milton_version_d_d_d),
                             MILTON_MAJOR_VERSION, MILTON_MINOR_VERSION, MILTON_MICRO_VERSION);
                    platform_dialog(buffer, loc(TXT_milton_version));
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

            snprintf(msg, 1024, loc(TXT_ui_t_s_last_saved_2d_2d_2d),
                     (milton->flags & MiltonStateFlags_DEFAULT_CANVAS) ? loc(TXT_OPENBRACKET_default_canvas_CLOSE_BRACKET):
                     file_name,
                     lst.hours, lst.minutes, lst.seconds,
                     // We divide by the default scale to give a frame of
                     // reference to the user, where 1.0 is the default. For
                     // our calculations in other places, we don't do the
                     // divide.
                     milton_zoom_level(milton, milton->view->scale),
                     milton_coordinate_resolution(milton) == MLT_RESOLUTION_DEEP ? "" : loc(TXT_ui_legacy_zoom));

            if (milton->canvas->infinite) {
                size_t used = strlen(msg);
                snprintf(msg+used,1024-used,"  [4096^%lld]",-(long long)milton_frame_level(milton->canvas));
            }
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
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_reset_rotation)); }
                if ( gui_small_icon_button("reset_zoom", GuiIcon_RESET_ZOOM, "Z") ) {
                    milton_reset_zoom(milton);
                }
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_reset_zoom)); }
                if ( gui_small_icon_button("home", GuiIcon_HOME, "H") ) {
                    milton_go_home(milton);
                }
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("%s", loc(TXT_ui_canvas_origin_default_zoom_level_and_no));
                }
                if ( gui_small_icon_button("nearest", GuiIcon_NEAREST, "N") ) {
                    milton_center_on_nearest_stroke(milton);
                }
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("%s", loc(TXT_ui_centre_on_the_nearest_stroke_in_a));
                }
                if ( gui_small_icon_button("flip", GuiIcon_FLIP, "F") ) {
                    milton_flip_canvas_horizontal(milton);
                }
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_flip_horizontally)); }
            }
            ImGui::EndMainMenuBar();
        }
        ImGui::PopStyleColor(menu_style_stack);
    }
}
