gui_flight_video_dialog(Milton* milton)
{
    FlightVideoExport* export_ = milton->flight_video;
    const f32 ui_scale = milton->gui->scale;
    bool open = export_->dialog_open != 0;
    const bool shows_command = export_->format >= FlightVideoFormat_MP4;
    static bool previously_showed_command = false;
    ImGui::SetNextWindowSize(ImVec2(ui_scale * 560, ui_scale * 420),
                             shows_command && !previously_showed_command
                             ? ImGuiCond_Always : ImGuiCond_FirstUseEver);
    if ( shows_command ) {
        ImGui::SetNextWindowSizeConstraints(
            ImVec2(ui_scale * 480, ui_scale * 360), ImGui::GetIO().DisplaySize);
    }
    previously_showed_command = shows_command;
    const ImGuiWindowFlags window_flags = shows_command
        ? ImGuiWindowFlags_None : ImGuiWindowFlags_AlwaysAutoResize;
    if ( !ImGui::Begin(loc_window(TXT_ui_render_flight_path_to_video), &open, window_flags) ) {
        if ( !open && export_->active ) { milton_flight_video_cancel(milton); }
        export_->dialog_open = open;
        ImGui::End();
        return;
    }

    if ( export_->active ) {
        if ( export_->ffmpeg_running ) {
            ImGui::Text("%s", loc(TXT_ui_encoding_with_ffmpeg));
            ImGui::ProgressBar(1.0f, ImVec2(-1, 0));
        } else {
            const float progress = export_->total_frames > 0
                                 ? (float)export_->frame / (float)export_->total_frames : 0.0f;
            ImGui::Text(loc(TXT_ui_rendering_frame_d_of_d), export_->frame, export_->total_frames);
            ImGui::ProgressBar(progress, ImVec2(-1, 0));
        }
        if ( ImGui::Button(loc(TXT_cancel)) ) { milton_flight_video_cancel(milton); }
        ImGui::TextDisabled("%s", loc(TXT_ui_frames_are_rendered_incrementally_ffmpeg_runs_after));
    } else {
        static const char* resolution_items[] = {
            "360p (640x360)", "480p (854x480)", "720p (1280x720)",
            "1080p (1920x1080)", "1440p (2560x1440)", "4K (3840x2160)"
        };
        static const char* fps_items[] = {"24 fps", "30 fps", "60 fps"};
        const char* format_items[] = {
            loc(TXT_ui_png_sequence), loc(TXT_ui_jpeg_sequence), "MJPEG AVI", "MP4 (FFmpeg)", "WebM (FFmpeg)"
        };
        const char* quality_items[] = {loc(TXT_ui_high_quality), loc(TXT_ui_balanced), loc(TXT_ui_smaller_file)};
        export_->resolution = clamp(export_->resolution, 0, FlightVideoResolution_COUNT - 1);
        export_->fps_index = clamp(export_->fps_index, 0, 2);
        const i32 format_count = export_->ffmpeg_verified
                               ? FlightVideoFormat_COUNT : FlightVideoFormat_MJPEG_AVI + 1;
        export_->format = clamp(export_->format, 0, format_count - 1);
        bool changed = ImGui::Combo(loc(TXT_ui_resolution), &export_->resolution, resolution_items,
                                    array_count(resolution_items));
        changed |= ImGui::Combo(loc(TXT_ui_framerate), &export_->fps_index, fps_items, array_count(fps_items));
        changed |= ImGui::Combo(loc(TXT_ui_format), &export_->format, format_items, format_count);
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
            ImGui::TextWrapped("%s", loc(TXT_ui_mjpeg_avi_creates_one_video_file_without));
        } else if ( export_->format < FlightVideoFormat_MP4 ) {
            ImGui::TextWrapped("%s", loc(TXT_ui_numbered_image_files_are_written_beside_the));
        } else {
            ImGui::Combo(loc(TXT_ui_quality_preset), &export_->quality_index, quality_items,
                         array_count(quality_items));
            export_->quality_index = clamp(export_->quality_index, 0, 2);
            bool custom = export_->custom_command != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_custom_ffmpeg_command), &custom) ) {
                export_->custom_command = custom;
                if ( !custom ) { export_->command[0] = 0; }
            }
            if ( export_->output_selected && !export_->custom_command ) {
                milton_flight_video_build_ffmpeg_command(milton, export_->output_path);
            }
        }

        if ( !export_->ffmpeg_verified ) {
            ImGui::TextWrapped("%s", loc(TXT_ui_mp4_webm_become_available_after_ffmpeg_is));
        }
        if ( ImGui::Button(loc(TXT_ui_output_path)) ) {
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
        ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x);
        ImGui::InputText("##flight_output_path", output_path, sizeof(output_path),
                         ImGuiInputTextFlags_ReadOnly);
        ImGui::PopItemWidth();
        if ( keyframe_count < 2 ) {
            ImGui::TextDisabled("%s", loc(TXT_ui_add_at_least_two_keyframes));
        }
        if ( export_->format >= FlightVideoFormat_MP4 ) {
            const float action_height = ImGui::GetFrameHeightWithSpacing()
                                      + ImGui::GetStyle().WindowPadding.y;
            const float command_height = max(ui_scale * 60,
                                             ImGui::GetContentRegionAvail().y - action_height);
            const ImGuiInputTextFlags flags = export_->custom_command
                                            ? ImGuiInputTextFlags_None
                                            : ImGuiInputTextFlags_ReadOnly;
            ImGui::InputTextMultiline(loc(TXT_ui_ffmpeg_command), export_->command, sizeof(export_->command),
                                      ImVec2(-1, command_height), flags);
        }
        if ( ImGui::Button(loc(TXT_ui_render)) && keyframe_count >= 2 && export_->output_selected ) {
            milton_flight_video_start(milton, export_->output_path);
        }
        const float cancel_width = ImGui::CalcTextSize(loc(TXT_cancel)).x
                                 + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - cancel_width
                            - ImGui::GetStyle().WindowPadding.x);
        if ( ImGui::Button(loc(TXT_cancel)) ) { open = false; }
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
            f32 clip_left, clip_right;
            gui_canvas_side_bounds(milton->gui, (f32)right, &clip_left, &clip_right);
            left = (i32)ceilf(clip_left);
            right = (i32)clip_right;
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
gui_perspective_window(Milton* milton, MiltonInput* input, PlatformState* platform, f32 attached_top, PlatformSettings* prefs)
{
    static i64 renaming_index = -1;
    static bool focus_rename = false;
    static char rename_buffer[PERSPECTIVE_GUIDE_NAME_LEN] = {};
    MiltonGui* gui = milton->gui;
    PerspectiveState* perspective = &milton->canvas->perspective;
    GuiPanePlacement& placement = gui->panes[GuiPane_PERSPECTIVE];
    const ImRect rect = gui_tool_pane_rect(gui, GuiPane_PERSPECTIVE, (f32)gui_menu_bar_height(gui->scale), attached_top);
    const bool open = gui_begin_docked_panel(loc_window(TXT_ui_perspective), rect.Min, rect.GetSize(), &gui->perspective_collapsed,
                                             true, gui, GuiPane_PERSPECTIVE, platform);
    const f32 height = ImGui::GetWindowHeight();
    if ( placement.height != height && platform ) { platform->force_next_frame = true; }
    placement.height = height;
    if ( open ) {
        bool enabled = perspective->enabled != 0;
        if ( ImGui::Checkbox(loc(TXT_enabled), &enabled) ) {
            perspective->enabled = enabled;
            gui_perspective_ensure_initialized(milton);
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("%s", loc(TXT_ui_show_and_use_the_current_perspective_guides));
        }

        const char* perspective_modes[] = { loc(TXT_ui_1_point), loc(TXT_ui_2_point), loc(TXT_ui_3_point), loc(TXT_ui_5_point) };
        ImGui::PushItemWidth(gui->scale * 180);
        perspective->mode = clamp(perspective->mode, 0, array_count(perspective_modes) - 1);
        i32 selected_mode = perspective->mode;
        if ( ImGui::Combo(loc(TXT_ui_type), &selected_mode,
                          perspective_modes, array_count(perspective_modes)) ) {
            gui_perspective_select_mode(milton, selected_mode);
            gui_perspective_ensure_initialized(milton);
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("%s", loc(TXT_ui_choose_the_perspective_construction));
        }
        ImGui::PopItemWidth();

        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT
             || perspective->mode == PerspectiveMode_5_POINT ) {
            bool horizon_lock = perspective->axis_horizon_lock != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_axis_horizon_lock), &horizon_lock) ) {
                perspective->axis_horizon_lock = horizon_lock;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_make_shift_lock_horizontal_and_vertical_relative));
            }
        }

        bool snap = perspective->snap != 0;
        if ( ImGui::Checkbox(loc(TXT_ui_snap), &snap) ) {
            perspective->snap = snap;
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("%s", loc(TXT_ui_constrain_eligible_strokes_to_a_perspective_guide));
        }
        bool snap_all_tools = perspective->snap_all_tools != 0;
        if ( ImGui::Checkbox(loc(TXT_ui_snap_all_tools), &snap_all_tools) ) {
            perspective->snap_all_tools = snap_all_tools;
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("%s", loc(TXT_ui_apply_snapping_to_erasers_blur_fill_and));
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT ) {
            bool snap_vertical = perspective->snap_vertical != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_snap_vertical), &snap_vertical) ) {
                perspective->snap_vertical = snap_vertical;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_allow_snapping_to_the_line_perpendicular_to));
            }
        }
        if ( perspective->mode == PerspectiveMode_5_POINT ) {
            ImGui::Spacing();
            ImGui::Text("%s", loc(TXT_ui_horizontal_scalar));
            float horizontal = clamp(perspective->horizontal_scalar, -1.0f, 1.0f) * 100.0f;
            const f32 horizontal_width = max(
                1.0f, ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight()
                      - ImGui::GetStyle().ItemSpacing.x);
            ImGui::PushItemWidth(horizontal_width);
            if ( ImGui::SliderFloat("##five_point_horizontal", &horizontal, -100.0f, 100.0f, "%.0f%%") ) {
                perspective->horizontal_scalar = horizontal / 100.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            ImGui::PopItemWidth();
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_100_centers_the_horizontal_scalar_0_places));
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("reset_five_point_horizontal",
                                       GuiIcon_RESET_ROTATION, "0%") ) {
                perspective->horizontal_scalar = 0.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_reset_horizontal_scalar_to_0)); }
            ImGui::Text("%s", loc(TXT_ui_vertical_scalar));
            float vertical = clamp(perspective->vertical_scalar, -1.0f, 1.0f) * 100.0f;
            const f32 vertical_width = max(
                1.0f, ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight()
                      - ImGui::GetStyle().ItemSpacing.x);
            ImGui::PushItemWidth(vertical_width);
            if ( ImGui::SliderFloat("##five_point_vertical", &vertical, -100.0f, 100.0f, "%.0f%%") ) {
                perspective->vertical_scalar = vertical / 100.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            ImGui::PopItemWidth();
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_100_centers_the_vertical_scalar_0_places));
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("reset_five_point_vertical",
                                       GuiIcon_RESET_ROTATION, "0%") ) {
                perspective->vertical_scalar = 0.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_reset_vertical_scalar_to_0)); }
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT
             || perspective->mode == PerspectiveMode_5_POINT ) {
            ImGui::Spacing();
            ImGui::Text("%s", loc(TXT_ui_guide_sample));
            const i32 sample_distances[] = {32, 64, 128, 256};
            MiltonSettings* settings = milton->settings;
            settings->perspective_snap_sample_index =
                clamp(settings->perspective_snap_sample_index, 0, 3);
            int sample_index = settings->perspective_snap_sample_index;
            ImGui::PushItemWidth(-1);
            const char* sample_labels[] = {"32 px", "64 px", "128 px", "256 px"};
            if ( ImGui::SliderInt("##guide_sample", &sample_index, 0, 3,
                                  sample_labels[sample_index]) ) {
                settings->perspective_snap_sample_index = sample_index;
            }
            ImGui::PopItemWidth();
            if ( ImGui::IsItemDeactivatedAfterEdit() ) { milton_settings_save(settings); }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_distance_sampled_before_selecting_a_guide_larger));
            }
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT ) {
            ImGui::Spacing();
            ImGui::Text("%s", loc(TXT_ui_upward_bias));
            MiltonSettings* settings = milton->settings;
            if ( settings->perspective_upward_bias < 0.0f
                 || settings->perspective_upward_bias > 1.0f ) {
                settings->perspective_upward_bias = 0.5f;
            }
            float upward_bias = settings->perspective_upward_bias * 100.0f;
            const f32 upward_width = max(
                1.0f, ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight()
                      - ImGui::GetStyle().ItemSpacing.x);
            ImGui::PushItemWidth(upward_width);
            if ( ImGui::SliderFloat("##upward_bias", &upward_bias, 0.0f, 100.0f, "%.0f%%") ) {
                settings->perspective_upward_bias = upward_bias / 100.0f;
            }
            ImGui::PopItemWidth();
            if ( ImGui::IsItemDeactivatedAfterEdit() ) { milton_settings_save(settings); }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_50_preserves_the_default_tie_break_higher));
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("reset_upward_bias",
                                       GuiIcon_RESET_ROTATION, "50%") ) {
                settings->perspective_upward_bias = 0.5f;
                milton_settings_save(settings);
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_reset_upward_bias_to_50)); }
        }

        ImGui::Spacing();
        if ( ImGui::Button(loc(TXT_ui_reset_to_view)) ) {
            gui_perspective_reset_to_view(milton);
            gui_perspective_remember_mode(milton, perspective->mode);
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("%s", loc(TXT_ui_align_the_horizon_with_the_current_view));
        }

        ImGui::Separator();
        ImGui::Text("%s", loc(TXT_ui_saved_guides));
        DArray<PerspectiveGuide>* guides = &milton->canvas->perspective_guides;
        const ImGuiStyle& style = ImGui::GetStyle();
        const f32 icon_w = ImGui::GetFrameHeight();
        i64 delete_index = -1;
        if ( renaming_index >= guides->count ) { renaming_index = -1; }
        const i32 visible_rows = clamp((i32)guides->count, 1, 4);
        const f32 guide_height =
            visible_rows * (ImGui::GetFrameHeight() + style.ItemSpacing.y)
            + style.WindowPadding.y * 2;
        ImGui::BeginChild("perspective_guides", ImVec2(0, guide_height), true);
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
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip(loc(TXT_ui_activate_s), guide->name); }
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("rename", GuiIcon_RENAME, "r") ) {
                renaming_index = i;
                focus_rename = true;
                strncpy(rename_buffer, guide->name, PERSPECTIVE_GUIDE_NAME_LEN - 1);
                rename_buffer[PERSPECTIVE_GUIDE_NAME_LEN - 1] = 0;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_rename)); }
            ImGui::SameLine();
            if ( gui_small_icon_button("save", GuiIcon_SAVE, "s") ) {
                guide->state = *perspective;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_update_with_the_current_guide_configuration)); }
            ImGui::SameLine();
            if ( gui_small_icon_button("delete", GuiIcon_TRASH, "-") ) { delete_index = i; }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_delete)); }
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
                snprintf(guide.name, sizeof(guide.name), loc(TXT_ui_guide_lld), (long long)n);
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
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_save_the_current_guide_configuration)); }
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
        gui_canvas_side_bounds(milton->gui, display.x, &clip_left, &clip_right);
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
