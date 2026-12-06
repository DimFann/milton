gui_flight_video_dialog(Milton* milton)
{
    FlightVideoExport* export_ = milton->flight_video;
    const f32 ui_scale = milton->gui->scale;
    bool open = export_->dialog_open != 0;
    const bool shows_command = export_->format >= FlightVideoFormat_MP4;
    static bool previously_showed_command = false;
    ImGui::SetNextWindowSize(ImVec2(ui_scale * 560, ui_scale * 420),
                             shows_command && !previously_showed_command
                             ? ImGuiSetCond_Always : ImGuiSetCond_FirstUseEver);
    if ( shows_command ) {
        ImGui::SetNextWindowSizeConstraints(
            ImVec2(ui_scale * 480, ui_scale * 360), ImGui::GetIO().DisplaySize);
    }
    previously_showed_command = shows_command;
    const ImGuiWindowFlags window_flags = shows_command
        ? ImGuiWindowFlags_None : ImGuiWindowFlags_AlwaysAutoResize;
    if ( !ImGui::Begin("Render Flight Path to Video", &open, window_flags) ) {
        if ( !open && export_->active ) { milton_flight_video_cancel(milton); }
        export_->dialog_open = open;
        ImGui::End();
        return;
    }

    if ( export_->active ) {
        if ( export_->ffmpeg_running ) {
            ImGui::Text("Encoding with FFmpeg...");
            ImGui::ProgressBar(1.0f, ImVec2(-1, 0));
        } else {
            const float progress = export_->total_frames > 0
                                 ? (float)export_->frame / (float)export_->total_frames : 0.0f;
            ImGui::Text("Rendering frame %d of %d", export_->frame, export_->total_frames);
            ImGui::ProgressBar(progress, ImVec2(-1, 0));
        }
        if ( ImGui::Button("Cancel") ) { milton_flight_video_cancel(milton); }
        ImGui::TextDisabled("Frames are rendered incrementally; FFmpeg runs after rendering completes.");
    } else {
        static const char* resolution_items[] = {
            "360p (640x360)", "480p (854x480)", "720p (1280x720)",
            "1080p (1920x1080)", "1440p (2560x1440)", "4K (3840x2160)"
        };
        static const char* fps_items[] = {"24 fps", "30 fps", "60 fps"};
        static const char* format_items[] = {
            "PNG sequence", "JPEG sequence", "MJPEG AVI", "MP4 (FFmpeg)", "WebM (FFmpeg)"
        };
        static const char* quality_items[] = {"High quality", "Balanced", "Smaller file"};
        export_->resolution = clamp(export_->resolution, 0, FlightVideoResolution_COUNT - 1);
        export_->fps_index = clamp(export_->fps_index, 0, 2);
        const i32 format_count = export_->ffmpeg_verified
                               ? FlightVideoFormat_COUNT : FlightVideoFormat_MJPEG_AVI + 1;
        export_->format = clamp(export_->format, 0, format_count - 1);
        bool changed = ImGui::Combo("Resolution", &export_->resolution, resolution_items,
                                    array_count(resolution_items));
        changed |= ImGui::Combo("Framerate", &export_->fps_index, fps_items, array_count(fps_items));
        changed |= ImGui::Combo("Format", &export_->format, format_items, format_count);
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
            ImGui::TextWrapped("MJPEG AVI creates one video file without an external encoder; files are larger than MP4.");
        } else if ( export_->format < FlightVideoFormat_MP4 ) {
            ImGui::TextWrapped("Numbered image files are written beside the selected output path.");
        } else {
            ImGui::Combo("Quality preset", &export_->quality_index, quality_items,
                         array_count(quality_items));
            export_->quality_index = clamp(export_->quality_index, 0, 2);
            bool custom = export_->custom_command != 0;
            if ( ImGui::Checkbox("Custom FFmpeg command", &custom) ) {
                export_->custom_command = custom;
                if ( !custom ) { export_->command[0] = 0; }
            }
            if ( export_->output_selected && !export_->custom_command ) {
                milton_flight_video_build_ffmpeg_command(milton, export_->output_path);
            }
        }

        if ( !export_->ffmpeg_verified ) {
            ImGui::TextWrapped("MP4/WebM become available after FFmpeg is verified in Settings.");
        }
        if ( ImGui::Button("Output Path") ) {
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
        ImGui::PushItemWidth(ImGui::GetContentRegionAvailWidth());
        ImGui::InputText("##flight_output_path", output_path, sizeof(output_path),
                         ImGuiInputTextFlags_ReadOnly);
        ImGui::PopItemWidth();
        if ( keyframe_count < 2 ) {
            ImGui::TextDisabled("Add at least two keyframes.");
        }
        if ( export_->format >= FlightVideoFormat_MP4 ) {
            const float action_height = ImGui::GetFrameHeightWithSpacing()
                                      + ImGui::GetStyle().WindowPadding.y;
            const float command_height = max(ui_scale * 60,
                                             ImGui::GetContentRegionAvail().y - action_height);
            const ImGuiInputTextFlags flags = export_->custom_command
                                            ? ImGuiInputTextFlags_None
                                            : ImGuiInputTextFlags_ReadOnly;
            ImGui::InputTextMultiline("FFmpeg command", export_->command, sizeof(export_->command),
                                      ImVec2(-1, command_height), flags);
        }
        if ( ImGui::Button("Render") && keyframe_count >= 2 && export_->output_selected ) {
            milton_flight_video_start(milton, export_->output_path);
        }
        const float cancel_width = ImGui::CalcTextSize("Cancel").x
                                 + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - cancel_width
                            - ImGui::GetStyle().WindowPadding.x);
        if ( ImGui::Button("Cancel") ) { open = false; }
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
            left = (i32)ceilf(milton->gui->scale
                              * (kToolsPanelWidth + 6 + GUI_TOOL_OPTIONS_WIDTH));
            const Rect panel = get_bounds_for_picker_and_colors(&milton->gui->picker);
            right = min(right, panel.left);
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
gui_perspective_window(Milton* milton, MiltonInput* input, f32 top, PlatformSettings* prefs)
{
    static i64 renaming_index = -1;
    static bool focus_rename = false;
    static char rename_buffer[PERSPECTIVE_GUIDE_NAME_LEN] = {};
    MiltonGui* gui = milton->gui;
    PerspectiveState* perspective = &milton->canvas->perspective;
    const f32 x = gui->scale * (kToolsPanelWidth + 6);
    if ( gui_begin_docked_panel("Perspective", ImVec2(x, top),
                                ImVec2(gui->scale * GUI_TOOL_OPTIONS_WIDTH, 0),
                                &gui->perspective_collapsed, true) ) {
        bool enabled = perspective->enabled != 0;
        if ( ImGui::Checkbox("Enabled", &enabled) ) {
            perspective->enabled = enabled;
            gui_perspective_ensure_initialized(milton);
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("Show and use the current perspective guides.");
        }

        const char* perspective_modes[] = { "1-Point", "2-Point", "3-Point", "5-Point" };
        ImGui::PushItemWidth(gui->scale * 180);
        perspective->mode = clamp(perspective->mode, 0, array_count(perspective_modes) - 1);
        i32 selected_mode = perspective->mode;
        if ( ImGui::Combo("Type", &selected_mode,
                          perspective_modes, array_count(perspective_modes)) ) {
            gui_perspective_select_mode(milton, selected_mode);
            gui_perspective_ensure_initialized(milton);
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("Choose the perspective construction.");
        }
        ImGui::PopItemWidth();

        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT
             || perspective->mode == PerspectiveMode_5_POINT ) {
            bool horizon_lock = perspective->axis_horizon_lock != 0;
            if ( ImGui::Checkbox("Axis Horizon Lock", &horizon_lock) ) {
                perspective->axis_horizon_lock = horizon_lock;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Make Shift lock horizontal and vertical relative to the horizon or 5-point radius axis.");
            }
        }

        bool snap = perspective->snap != 0;
        if ( ImGui::Checkbox("Snap", &snap) ) {
            perspective->snap = snap;
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("Constrain eligible strokes to a perspective guide. Hold Ctrl to bypass.");
        }
        bool snap_all_tools = perspective->snap_all_tools != 0;
        if ( ImGui::Checkbox("Snap All Tools", &snap_all_tools) ) {
            perspective->snap_all_tools = snap_all_tools;
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("Apply snapping to erasers, blur, fill, and shape tools as well as the brush.");
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT ) {
            bool snap_vertical = perspective->snap_vertical != 0;
            if ( ImGui::Checkbox("Snap Vertical", &snap_vertical) ) {
                perspective->snap_vertical = snap_vertical;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Allow snapping to the line perpendicular to the horizon through the stroke start.");
            }
        }
        if ( perspective->mode == PerspectiveMode_5_POINT ) {
            ImGui::Spacing();
            ImGui::Text("Horizontal Scalar");
            float horizontal = clamp(perspective->horizontal_scalar, -1.0f, 1.0f) * 100.0f;
            const f32 horizontal_width = max(
                1.0f, ImGui::GetContentRegionAvailWidth() - ImGui::GetFrameHeight()
                      - ImGui::GetStyle().ItemSpacing.x);
            ImGui::PushItemWidth(horizontal_width);
            if ( ImGui::SliderFloat("##five_point_horizontal", &horizontal, -100.0f, 100.0f, "%.0f%%") ) {
                perspective->horizontal_scalar = horizontal / 100.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            ImGui::PopItemWidth();
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("-100%% centers the horizontal scalar, 0%% places it on the radius, and 100%% places it one diameter beyond.");
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("reset_five_point_horizontal",
                                       GuiIcon_RESET_ROTATION, "0%") ) {
                perspective->horizontal_scalar = 0.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Reset horizontal scalar to 0%."); }
            ImGui::Text("Vertical Scalar");
            float vertical = clamp(perspective->vertical_scalar, -1.0f, 1.0f) * 100.0f;
            const f32 vertical_width = max(
                1.0f, ImGui::GetContentRegionAvailWidth() - ImGui::GetFrameHeight()
                      - ImGui::GetStyle().ItemSpacing.x);
            ImGui::PushItemWidth(vertical_width);
            if ( ImGui::SliderFloat("##five_point_vertical", &vertical, -100.0f, 100.0f, "%.0f%%") ) {
                perspective->vertical_scalar = vertical / 100.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            ImGui::PopItemWidth();
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("-100%% centers the vertical scalar, 0%% places it on the radius, and 100%% places it one diameter beyond.");
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("reset_five_point_vertical",
                                       GuiIcon_RESET_ROTATION, "0%") ) {
                perspective->vertical_scalar = 0.0f;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Reset vertical scalar to 0%."); }
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT
             || perspective->mode == PerspectiveMode_5_POINT ) {
            ImGui::Spacing();
            ImGui::Text("Guide Sample");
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
                ImGui::SetTooltip("Distance sampled before selecting a guide. Larger values ignore longer starting contact motion.");
            }
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT ) {
            ImGui::Spacing();
            ImGui::Text("Upward Bias");
            MiltonSettings* settings = milton->settings;
            if ( settings->perspective_upward_bias < 0.0f
                 || settings->perspective_upward_bias > 1.0f ) {
                settings->perspective_upward_bias = 0.5f;
            }
            float upward_bias = settings->perspective_upward_bias * 100.0f;
            const f32 upward_width = max(
                1.0f, ImGui::GetContentRegionAvailWidth() - ImGui::GetFrameHeight()
                      - ImGui::GetStyle().ItemSpacing.x);
            ImGui::PushItemWidth(upward_width);
            if ( ImGui::SliderFloat("##upward_bias", &upward_bias, 0.0f, 100.0f, "%.0f%%") ) {
                settings->perspective_upward_bias = upward_bias / 100.0f;
            }
            ImGui::PopItemWidth();
            if ( ImGui::IsItemDeactivatedAfterEdit() ) { milton_settings_save(settings); }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("50%% preserves the default tie-break. Higher values favor upward guide rays.");
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("reset_upward_bias",
                                       GuiIcon_RESET_ROTATION, "50%") ) {
                settings->perspective_upward_bias = 0.5f;
                milton_settings_save(settings);
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Reset upward bias to 50%."); }
        }

        ImGui::Spacing();
        if ( ImGui::Button("Reset to View") ) {
            gui_perspective_reset_to_view(milton);
            gui_perspective_remember_mode(milton, perspective->mode);
            input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
        }
        if ( ImGui::IsItemHovered() ) {
            ImGui::SetTooltip("Align the horizon with the current view and restore default control positions.");
        }

        ImGui::Separator();
        ImGui::Text("Saved Guides");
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
                if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Activate %s", guide->name); }
            }
            ImGui::SameLine();
            if ( gui_small_icon_button("rename", GuiIcon_RENAME, "r") ) {
                renaming_index = i;
                focus_rename = true;
                strncpy(rename_buffer, guide->name, PERSPECTIVE_GUIDE_NAME_LEN - 1);
                rename_buffer[PERSPECTIVE_GUIDE_NAME_LEN - 1] = 0;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Rename"); }
            ImGui::SameLine();
            if ( gui_small_icon_button("save", GuiIcon_SAVE, "s") ) {
                guide->state = *perspective;
                input->flags |= MiltonInputFlags_PERSPECTIVE_CHANGED;
            }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Update with the current guide configuration"); }
            ImGui::SameLine();
            if ( gui_small_icon_button("delete", GuiIcon_TRASH, "-") ) { delete_index = i; }
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Delete"); }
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
                snprintf(guide.name, sizeof(guide.name), "Guide %lld", (long long)n);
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
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Save the current guide configuration"); }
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
        clip_left = milton->gui->scale
                    * (kToolsPanelWidth + 6 + GUI_TOOL_OPTIONS_WIDTH);
        const Rect panel = get_bounds_for_picker_and_colors(&milton->gui->picker);
        clip_right = min(clip_right, (f32)panel.left);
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

static void
gui_flight_path_window(Milton* milton)
{
    FlightPath* path = milton->flight_path;
    const f32 ui_scale = milton->gui->scale;
    ImGui::SetNextWindowSize(ImVec2(ui_scale * 720, ui_scale * 300), ImGuiSetCond_FirstUseEver);
    bool open = milton->gui->show_flight_path != 0;
    if ( !ImGui::Begin("Flight Path", &open) ) {
        milton->gui->show_flight_path = open;
        ImGui::End();
        return;
    }
    milton->gui->show_flight_path = open;

    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    const bool had_keyframes = keyframes->count > 0;
    bool has_selected_keyframe = path->selected_count > 0;
    ImGui::TextDisabled("Keyframes");
    if ( ImGui::Button("Add") ) { milton_flight_path_add_keyframe(milton); }
    ImGui::SameLine();
    if ( ImGui::Button("Update") ) {
        if ( has_selected_keyframe ) {
            milton_flight_path_update_keyframe(milton, path->selected_keyframe);
        }
    }
    ImGui::SameLine();
    if ( ImGui::Button("Delete") && has_selected_keyframe ) {
        u8 selected[MAX_FLIGHT_PATH_KEYFRAMES] = {};
        memcpy(selected, path->selected_frames, (size_t)min(keyframes->count,
                                                            (i64)MAX_FLIGHT_PATH_KEYFRAMES));
        for ( i64 i = keyframes->count - 1; i >= 0; --i ) {
            if ( selected[i] ) {
                milton_flight_path_delete_keyframe(milton, i);
            }
        }
        has_selected_keyframe = false;
    }
    ImGui::SameLine();
    const char* frame_type_items[] = {"Ease", "Flythrough", "Scene"};
    int frame_type = has_selected_keyframe
                   ? ((*keyframes)[path->selected_keyframe].scene ? 2
                      : (*keyframes)[path->selected_keyframe].flythrough ? 1 : 0)
                   : 0;
    if ( !has_selected_keyframe ) {
        ImGui::PushItemFlag(ImGuiItemFlags_Disabled, true);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f);
    }
    ImGui::PushItemWidth(ui_scale * 95);
    const bool frame_type_changed = ImGui::Combo("Frame type", &frame_type,
                                                 frame_type_items, array_count(frame_type_items));
    ImGui::PopItemWidth();
    if ( frame_type_changed && has_selected_keyframe ) {
        FlightPathKeyframe& keyframe = (*keyframes)[path->selected_keyframe];
        keyframe.flythrough = frame_type == 1;
        keyframe.scene = frame_type == 2;
    }
    if ( !has_selected_keyframe ) {
        ImGui::PopStyleVar();
        ImGui::PopItemFlag();
    }
    if ( ImGui::IsItemHovered() ) {
        ImGui::SetTooltip("Ease stops at the keyframe. Flythrough carries through it. Scene snaps at its timestamp.");
    }
    ImGui::SameLine();
    bool snap_to_keyframes = path->snap_to_keyframes != 0;
    if ( ImGui::Checkbox("Snap to Selection", &snap_to_keyframes) ) {
        path->snap_to_keyframes = snap_to_keyframes;
        if ( snap_to_keyframes && has_selected_keyframe ) {
            milton_flight_path_seek(milton, (*keyframes)[path->selected_keyframe].time);
        }
    }
    ImGui::Separator();

    const f32 timeline_height = max(ui_scale * 100,
                                    ImGui::GetContentRegionAvail().y - ui_scale * 100);
    ImGui::BeginChild("flight_timeline", ImVec2(0, timeline_height), true,
                      ImGuiWindowFlags_HorizontalScrollbar);
    path->pixels_per_second = 40.0f;
    const double last_keyframe_time = keyframes->count > 0
                                    ? (*keyframes)[keyframes->count - 1].time : 0.0;
    const f32 visible_width = ImGui::GetContentRegionAvailWidth();
    path->duration = max(last_keyframe_time,
                         (double)visible_width / path->pixels_per_second);
    const f32 timeline_width = max(visible_width,
                                   (f32)path->duration * path->pixels_per_second);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const f32 ruler_h = ui_scale * 20;
    const f32 lane_h = timeline_height - ruler_h - ui_scale * 26;
    const f32 key_y = origin.y + ruler_h + lane_h * 0.5f;
    ImGui::InvisibleButton("##flight_ruler_scrub", ImVec2(timeline_width, ruler_h));
    if ( ImGui::IsItemActive() && ImGui::IsMouseDown(0) ) {
        milton_flight_path_stop(milton);
        milton_flight_path_clear_selection(milton);
        const double scrub_time = max(0.0, (ImGui::GetIO().MousePos.x - origin.x) / path->pixels_per_second);
        milton_flight_path_seek(milton, min(scrub_time, path->duration));
    }
    if ( ImGui::IsItemHovered() ) {
        ImGui::SetTooltip("Drag here to scrub the playhead");
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + ruler_h));
    ImGui::InvisibleButton("##flight_key_lane", ImVec2(timeline_width, lane_h));
    const bool lane_hovered = ImGui::IsItemHovered();
    static i64 dragging_keyframe = -1;
    static bool box_selecting = false;
    static ImVec2 box_start = {};
    i64 hovered_keyframe = -1;
    const f32 key_radius = ui_scale * 9;
    const f32 selection_radius = max(key_radius + ui_scale * 4, ui_scale * 14);
    for ( i64 i = 0; lane_hovered && i < keyframes->count; ++i ) {
        const f32 x = origin.x + (f32)(*keyframes)[i].time * path->pixels_per_second;
        if ( fabsf(ImGui::GetIO().MousePos.x - x) <= selection_radius
             && fabsf(ImGui::GetIO().MousePos.y - key_y) <= selection_radius ) {
            hovered_keyframe = i;
            break;
        }
    }
    if ( ImGui::IsItemClicked(0) ) {
        milton_flight_path_stop(milton);
        if ( hovered_keyframe >= 0 ) {
            dragging_keyframe = hovered_keyframe;
            box_selecting = false;
            const bool ctrl = ImGui::GetIO().KeyCtrl;
            if ( ctrl ) {
                milton_flight_path_select(milton, hovered_keyframe, true, true);
            } else if ( !milton_flight_path_is_selected(milton, hovered_keyframe) ) {
                milton_flight_path_select(milton, hovered_keyframe, false, false);
            }
            path->playhead = (*keyframes)[hovered_keyframe].time;
            if ( path->snap_to_keyframes ) { milton_flight_path_seek(milton, path->playhead); }
        } else {
            dragging_keyframe = -1;
            box_selecting = true;
            box_start = ImGui::GetIO().MousePos;
            milton_flight_path_clear_selection(milton);
        }
    }
    if ( ImGui::IsItemClicked(1) && hovered_keyframe >= 0 ) {
        milton_flight_path_stop(milton);
        milton_flight_path_select(milton, hovered_keyframe, false, false);
        path->playhead = (*keyframes)[hovered_keyframe].time;
        FlightPathKeyframe& keyframe = (*keyframes)[hovered_keyframe];
        const int frame_type = keyframe.scene ? 2 : keyframe.flythrough ? 1 : 0;
        const int next_type = (frame_type + 1) % 3;
        keyframe.flythrough = next_type == 1;
        keyframe.scene = next_type == 2;
        if ( path->snap_to_keyframes ) { milton_flight_path_seek(milton, path->playhead); }
    }
    if ( dragging_keyframe >= 0 && dragging_keyframe < keyframes->count
         && ImGui::IsItemActive() && ImGui::IsMouseDragging(0) ) {
        const double drag_delta = (double)ImGui::GetIO().MouseDelta.x / path->pixels_per_second;
        milton_flight_path_move_selection(milton, dragging_keyframe, drag_delta,
                                          ImGui::GetIO().KeyShift);
        if ( path->snap_to_keyframes ) { milton_flight_path_seek(milton, path->playhead); }
    }
    if ( box_selecting && ImGui::IsItemActive() && ImGui::IsMouseDown(0) ) {
        const ImVec2 box_end = ImGui::GetIO().MousePos;
        const f32 left = min(box_start.x, box_end.x);
        const f32 right = max(box_start.x, box_end.x);
        milton_flight_path_clear_selection(milton);
        for ( i64 i = 0; i < keyframes->count; ++i ) {
            const f32 x = origin.x + (f32)(*keyframes)[i].time * path->pixels_per_second;
            if ( x >= left && x <= right ) {
                milton_flight_path_select(milton, i, true, false);
            }
        }
    }
    if ( !ImGui::IsMouseDown(0) ) {
        dragging_keyframe = -1;
        box_selecting = false;
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const bool light = milton->settings->light_theme != 0;
    const ImU32 lane = light ? IM_COL32(220, 222, 226, 255) : IM_COL32(48, 49, 51, 255);
    const ImU32 line = light ? IM_COL32(100, 105, 112, 255) : IM_COL32(120, 123, 128, 255);
    const ImU32 accent = IM_COL32(82, 145, 235, 255);
    draw->AddRectFilled(origin, ImVec2(origin.x + timeline_width, origin.y + ruler_h + lane_h), lane);
    draw->AddLine(ImVec2(origin.x, key_y), ImVec2(origin.x + timeline_width, key_y), line);

    const double ruler_steps[] = {0.05, 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0,
                                  15.0, 30.0, 60.0, 120.0, 300.0, 600.0};
    double ruler_step = ruler_steps[array_count(ruler_steps) - 1];
    for ( i64 i = 0; i < array_count(ruler_steps); ++i ) {
        if ( ruler_steps[i] * path->pixels_per_second >= ui_scale * 36.0 ) {
            ruler_step = ruler_steps[i];
            break;
        }
    }
    for ( double second = 0.0; second <= path->duration; second += ruler_step ) {
        const f32 x = origin.x + (f32)(second * path->pixels_per_second);
        const ImU32 tick = second == 0.0 || fmod(second, 5.0) == 0.0 ? accent : line;
        draw->AddLine(ImVec2(x, origin.y + ui_scale * 7), ImVec2(x, origin.y + ruler_h + lane_h), tick);
        char label[32];
        snprintf(label, sizeof(label), ruler_step < 0.1 ? "%.2fs"
                                      : ruler_step < 1.0 ? "%.1fs" : "%.0fs", second);
        draw->AddText(ImVec2(x + ui_scale * 3, origin.y), line, label);
    }

    for ( i64 i = 0; i < keyframes->count; ++i ) {
        FlightPathKeyframe* keyframe = &(*keyframes)[i];
        const f32 x = origin.x + (f32)keyframe->time * path->pixels_per_second;
        const char* frame_type = keyframe->scene ? "Scene"
                               : keyframe->flythrough ? "Flythrough" : "Ease";
        if ( hovered_keyframe == i ) {
            ImGui::SetTooltip("Keyframe %lld - %s\n%.2f seconds",
                              (long long)(i + 1), frame_type, keyframe->time);
        }
        const ImU32 type_color = keyframe->scene ? IM_COL32(225, 75, 75, 255)
                               : keyframe->flythrough ? IM_COL32(75, 190, 100, 255)
                               : accent;
        if ( keyframe->scene ) {
            draw->AddRectFilled(ImVec2(x - key_radius, key_y - key_radius),
                                ImVec2(x + key_radius, key_y + key_radius), type_color);
            draw->AddRect(ImVec2(x - key_radius, key_y - key_radius),
                          ImVec2(x + key_radius, key_y + key_radius), line);
        } else if ( keyframe->flythrough ) {
            draw->AddQuadFilled(ImVec2(x, key_y - key_radius), ImVec2(x + key_radius, key_y),
                                ImVec2(x, key_y + key_radius), ImVec2(x - key_radius, key_y), type_color);
            draw->AddQuad(ImVec2(x, key_y - key_radius), ImVec2(x + key_radius, key_y),
                          ImVec2(x, key_y + key_radius), ImVec2(x - key_radius, key_y), line);
        } else {
            draw->AddCircleFilled(ImVec2(x, key_y), key_radius, type_color, 12);
            draw->AddCircle(ImVec2(x, key_y), key_radius, line, 12);
        }
        if ( milton_flight_path_is_selected(milton, i) ) {
            draw->AddCircle(ImVec2(x, key_y), key_radius + ui_scale * 3,
                            IM_COL32(255, 215, 80, 255), 16, ui_scale * 2);
        }
    }
    if ( box_selecting ) {
        const ImVec2 box_end = ImGui::GetIO().MousePos;
        const ImVec2 box_min = ImVec2(min(box_start.x, box_end.x), origin.y + ruler_h);
        const ImVec2 box_max = ImVec2(max(box_start.x, box_end.x), origin.y + ruler_h + lane_h);
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        draw_list->AddRectFilled(box_min, box_max, IM_COL32(80, 145, 235, 35));
        draw_list->AddRect(box_min, box_max, IM_COL32(100, 175, 255, 220));
    }

    const f32 play_x = origin.x + (f32)path->playhead * path->pixels_per_second;
    draw->AddLine(ImVec2(play_x, origin.y), ImVec2(play_x, origin.y + ruler_h + lane_h), IM_COL32(245, 90, 85, 255),
                  ui_scale * 2);
    draw->AddTriangleFilled(ImVec2(play_x - ui_scale*5, origin.y),
                            ImVec2(play_x + ui_scale*5, origin.y),
                            ImVec2(play_x, origin.y + ui_scale*7), IM_COL32(245, 90, 85, 255));
    ImGui::EndChild();

    ImGui::TextDisabled("Playback");
    if ( ImGui::Button(path->playing ? "Pause" : "Play") && had_keyframes ) {
        if ( path->playing ) { milton_flight_path_stop(milton); }
        else { milton_flight_path_play(milton, path->loop); }
    }
    ImGui::SameLine();
    if ( ImGui::Button("Rewind") ) {
        milton_flight_path_stop(milton);
        milton_flight_path_clear_selection(milton);
        milton_flight_path_seek(milton, 0.0);
    }
    ImGui::SameLine();
    bool loop = path->loop != 0;
    bool render_during_playback = path->render_during_playback != 0;
    if ( ImGui::Checkbox("Render Preview", &render_during_playback) ) {
        path->render_during_playback = render_during_playback;
        path->last_preview_ms = 0;
        path->preview_frame_pending = render_during_playback && path->playing;
    }
    if ( ImGui::IsItemHovered() ) {
        ImGui::SetTooltip("Requests a full canvas render about 12 times per second during playback.");
    }
    ImGui::SameLine();
    if ( ImGui::Checkbox("Loop", &loop) ) { path->loop = loop; }

    ImGui::Separator();
    ImGui::TextDisabled("Manage");
    if ( ImGui::Button("Delete All") && had_keyframes ) {
        milton_flight_path_delete_all(milton);
    }
    ImGui::SameLine();
    if ( ImGui::Button("Render to Video") ) {
        milton->flight_video->dialog_open = true;
    }
    ImGui::End();
    if ( milton->flight_video->dialog_open ) { gui_flight_video_dialog(milton); }
}

// The right panel: the color picker, then the layers and bookmarks panels, all the same width. The
// left edge resizes them horizontally, the edges between them split the height, and clicking a
// title collapses that panel.
void
