static void gui_backend_settings(BackendSettings& backend)
{
    using Backend = mlt::GraphicsBackend;
    ImGui::TextUnformatted(loc(TXT_backend_label));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##graphics_backend",mlt::backend_name(backend.pending))) {
        for (auto choice : {Backend::OpenGL,Backend::Vulkan}) {
            bool selected = backend.pending == choice;
            if (ImGui::Selectable(mlt::backend_name(choice),selected)) backend.pending = choice;
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::TextDisabled(loc(TXT_backend_active),mlt::backend_name(backend.active));
    if (backend.active == Backend::Vulkan)
        ImGui::TextDisabled("%s",loc(vulkan_presenter.show_computed ? TXT_active_compute : TXT_active_cpu));
    if (backend.overridden)
        ImGui::TextWrapped(loc(TXT_backend_override),mlt::backend_name(backend.requested));
    if (backend.fallback()) ImGui::TextWrapped("%s",loc(TXT_backend_fallback));
    if (backend.needs_switch()) ImGui::TextWrapped("%s",loc(TXT_backend_switch));
    if (backend.pending == Backend::Vulkan) ImGui::TextWrapped("%s",loc(TXT_vulkan_info));
    ImGui::Spacing();
}

static void
gui_smoothing_slider(const char* label, f32* alpha)
{
    constexpr f32 alpha_range = 0.95f;
    f32 percent = clamp((1.0f - *alpha) / alpha_range * 100.0f, 0.0f, 100.0f);
    if ( ImGui::SliderFloat(label, &percent, 0.0f, 100.0f, "%.0f%%") ) {
        *alpha = 1.0f - alpha_range * (clamp(percent, 0.0f, 100.0f) / 100.0f);
    }
}

static void
gui_brush_preview_slider(MiltonSettings* settings, bool compact)
{
    constexpr int sizes[] = {0, BRUSH_PREVIEW_FIT, 48, 64};
    const char* labels[] = {loc(TXT_ui_off), loc(TXT_ui_fit), "48px", "64px"};
    int index = 0;
    for (int i = 0; i < array_count(sizes); ++i) {
        if ( settings->brush_preview_size == sizes[i] ) { index = i; }
    }
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const f32 width = ImGui::CalcItemWidth();
    if ( ImGui::SliderInt(compact ? "##preview_size" : loc(TXT_ui_brush_preview_size), &index, 0, 3, "") ) {
        settings->brush_preview_size = sizes[ImClamp(index, 0, 3)];
    }
    if ( compact ) {
        if ( ImGui::IsItemDeactivatedAfterEdit() ) { milton_settings_save(settings); }
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_brush_preview_size)); }
        ImGui::RenderTextClipped(pos, pos + ImVec2(width, ImGui::GetFrameHeight()),
                                 labels[ImClamp(index, 0, 3)], nullptr, nullptr, ImVec2(0.5f, 0.5f));
        return;
    }
    // ImGui's integer slider reserves two pixels at each end of the track.
    const f32 step = (width - 4) / 4;
    const f32 y = pos.y + ImGui::GetFrameHeight();
    const f32 tick = floorf(ImGui::GetFontSize() * 0.3f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (int i = 0; i < array_count(labels); ++i) {
        const f32 x = floorf(pos.x + 2 + (i + 0.5f) * step);
        const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text, i == index ? 1.0f : 0.75f);
        draw->AddLine(ImVec2(x, y), ImVec2(x, y + tick), color);
        draw->AddText(ImVec2(x - ImGui::CalcTextSize(labels[i]).x * 0.5f, y + tick), color, labels[i]);
    }
    ImGui::Dummy(ImVec2(width, ImGui::GetFontSize() + tick));
}

static void
gui_settings_window(MiltonInput* input, Milton* milton, b32* opened)
{
    MiltonGui* gui = milton->gui;
    MiltonSettings* settings = milton->settings;
    const f32 ui_scale = gui->scale;
    ImGui::SetNextWindowSize(ImVec2(ui_scale*480, ui_scale*540), ImGuiCond_FirstUseEver);
    if ( ImGui::Begin(loc_window(TXT_settings)) ) {
        if ( ImGui::Button(loc(TXT_ok)) ) {
            auto& backend=gui->backend;
            backend.switch_queued=backend.needs_switch();
            if (!backend.switch_queued && !backend.apply(save_backend_preference)) {
                platform_dialog(loc(TXT_backend_save_error),loc(TXT_settings));
                ImGui::End();
                return;
            }
            if (!backend.overridden && backend.pending==backend.active) backend.requested=backend.active;
            if ( settings->light_theme != gui->original_settings->light_theme
                 && !settings->custom_background_color && !milton->canvas->background_color_set ) {
                milton_set_background_color(milton, milton_default_background_color(settings));
                input->flags |= MiltonInputFlags_FULL_REFRESH;
            }
            if (gui->prefer_legacy_tablet != gui->pending_legacy_tablet &&
                tablet_preference(true, gui->pending_legacy_tablet))
                gui->prefer_legacy_tablet = gui->pending_legacy_tablet;
            if (settings->infinite_zoom_policy!=gui->original_settings->infinite_zoom_policy) {
                milton->canvas->infinite_disabled=false;
                milton->canvas->infinite_requested=false;
            }
            milton_settings_save(settings);
            *opened = false;
        }
        ImGui::SameLine();
        if ( ImGui::Button(loc(TXT_cancel)) ) {
            *settings = *gui->original_settings;
            gui->backend.cancel();
            gui->pending_legacy_tablet = gui->prefer_legacy_tablet;
            milton->flight_video->ffmpeg_verified = false;
            milton->flight_video->ffmpeg_version[0] = 0;
            *opened = false;
        }

        ImGui::Separator();
        ImGui::BeginChild("ScrollRegion");
        if ( gui->focus_tablet_settings ) {
            ImGui::SetScrollY(0);
            ImGui::SetNextItemOpen(true);
            gui->focus_tablet_settings = false;
        }
        if ( ImGui::CollapsingHeader(loc(TXT_ui_tablet_input), ImGuiTreeNodeFlags_DefaultOpen) ) {
            ImGui::Checkbox(loc(TXT_ui_legacy_tablet_input_restart_required), &gui->pending_legacy_tablet);
            gui_smoothing_slider(loc(TXT_ui_pressure_smoothing), &settings->pressure_smoothing);
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_0_skips_smoothing_100_gives_maximum_smoothing));
            }
            ImGui::SliderFloat(loc(TXT_ui_minimum_pressure), &settings->pressure_min, 0.0f, 0.5f, "%.3f");
            gui_smoothing_slider(loc(TXT_ui_position_smoothing), &settings->position_smoothing);
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_applies_when_stroke_smoothing_is_enabled_0));
            }
            int tilt = settings->tilt_smoothing_percent;
            if ( ImGui::SliderInt(loc(TXT_ui_tilt_smoothing), &tilt, 0, 100, "%d%%") ) {
                settings->tilt_smoothing_percent = (u8)tilt;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_0_is_off_higher_values_steady_the));
            }
            ImGui::TextUnformatted(loc(TXT_ui_pressure_response_curve));
            gui_pressure_curve_editor(settings, ui_scale);
            const char* scrub_items[] = { loc(TXT_ui_alt_rmb_hover_scrub), loc(TXT_ui_ctrl_alt_lmb_pen_tip_drag), loc(TXT_ui_both) };
            int scrub = settings->brush_scrub_trigger;
            if ( scrub < 0 || scrub > 2 ) { scrub = 2; }
            if ( ImGui::Combo(loc(TXT_ui_brush_size_scrub), &scrub, scrub_items, 3) ) {
                settings->brush_scrub_trigger = (u8)scrub;
            }
            bool by_distance = settings->brush_resize_by_distance != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_ctrl_alt_resize_by_drag_distance), &by_distance) ) {
                settings->brush_resize_by_distance = by_distance ? 1 : 0;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_like_paint_tool_sai_the_brush_becomes));
            }
            if ( ImGui::Button(loc(TXT_ui_reset_tablet_smoothing_and_pressure)) ) {
                MiltonSettings defaults = {};
                settings_init(&defaults);
                settings->pressure_smoothing = defaults.pressure_smoothing;
                settings->pressure_min = defaults.pressure_min;
                settings->position_smoothing = defaults.position_smoothing;
                settings->tilt_smoothing_percent = defaults.tilt_smoothing_percent;
                pressure_curve_reset(settings);
            }
        }
        if ( ImGui::CollapsingHeader(loc(TXT_ui_appearance)) ) {
            bool dark = !settings->light_theme;
            if ( ImGui::Checkbox(loc(TXT_ui_dark_mode), &dark) ) {
                settings->light_theme = dark ? 0 : 1;
            }
            bool rotates = settings->picker_triangle_rotates != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_rotate_color_triangle_with_hue), &rotates) ) {
                settings->picker_triangle_rotates = rotates ? 1 : 0;
            }
        }
        if ( ImGui::CollapsingHeader(loc(TXT_brushes)) ) {
            gui_brush_preview_slider(settings);
            ImGui::SliderFloat(loc(TXT_ui_minimum_hardness), &settings->hardness_min_percent, 0.0f, 95.0f, "%.0f");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_the_brush_panel_hardness_slider_spans_this));
            }
            if ( ImGui::Button(loc(TXT_ui_reset_minimum_hardness)) ) {
                MiltonSettings defaults = {};
                settings_init(&defaults);
                settings->hardness_min_percent = defaults.hardness_min_percent;
            }
            bool auto_clean = settings->auto_cleanup_erased != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_auto_remove_fully_erased_strokes), &auto_clean) ) {
                settings->auto_cleanup_erased = auto_clean ? 1 : 0;
            }
            if ( ImGui::Button(loc(TXT_ui_clean_up_erased_strokes_current_layer)) ) {
                selection_command(milton, SelCmd_CLEANUP);
            }
        }
        if ( ImGui::CollapsingHeader(loc(TXT_ui_navigation)) ) {
            ImGui::InputFloat(loc(TXT_ui_brush_resize_speed_alt_rmb), &settings->brush_scrub_speed, 0.05f, 0.25f, "%.2f");
            ImGui::InputFloat(loc(TXT_ui_zoom_drag_speed_ctrl_space_lmb), &settings->zoom_drag_speed, 0.001f, 0.005f, "%.4f");
            settings->brush_scrub_speed = clamp(settings->brush_scrub_speed, 0.05f, 5.0f);
            settings->zoom_drag_speed = clamp(settings->zoom_drag_speed, 0.0005f, 0.05f);
            if ( ImGui::Button(loc(TXT_ui_reset_gesture_speeds)) ) {
                MiltonSettings defaults = {};
                settings_init(&defaults);
                settings->brush_scrub_speed = defaults.brush_scrub_speed;
                settings->zoom_drag_speed = defaults.zoom_drag_speed;
            }
            bool tap = settings->space_tap_playback != 0;
            if (ImGui::Checkbox(loc(TXT_space_tap_playback),&tap)) settings->space_tap_playback = tap;
            ImGui::BeginDisabled(!tap);
            int duration = settings->space_tap_ms;
            if (ImGui::SliderInt(loc(TXT_space_tap_ms),&duration,1,1000,"%d ms",ImGuiSliderFlags_AlwaysClamp)) {
                settings->space_tap_ms = duration;
            }
            ImGui::EndDisabled();
            const char* policies[]={loc(TXT_frames_ask),loc(TXT_frames_always),loc(TXT_frames_new_only),loc(TXT_frames_off)};
            int policy=settings->infinite_zoom_policy;
            if (ImGui::Combo(loc(TXT_infinite_zoom),&policy,policies,IM_ARRAYSIZE(policies)))
                settings->infinite_zoom_policy=u8(policy);
            ImGui::TextWrapped("%s",loc(TXT_frames_active));
            const float peek_range = 20;
            int peek_out_percent = 100 * (settings->peek_out_increment / peek_range);
            if (ImGui::SliderInt(loc(TXT_peek_out_increment_percent), &peek_out_percent, 0, 100)) {
                settings->peek_out_increment = (peek_out_percent / 100.0f) * peek_range;
            }

            {
                float* level = &settings->default_zoom_level;
                ImGui::InputFloat(loc(TXT_ui_default_zoom_level), level, 0.1f, 1.0f, "%.2f");
                *level = clamp(*level, 0.01f, 60.0f);
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("%s", loc(TXT_ui_zoom_level_used_by_new_documents_and));
                }
                if ( ImGui::Button(loc(TXT_ui_set_current_zoom_as_default)) ) {
                    *level = clamp((float)milton_zoom_level(milton, milton->view->scale), 0.01f, 60.0f);
                }
            }
        }
        if ( ImGui::CollapsingHeader(loc(TXT_ui_canvas_defaults)) ) {
            ImGui::Text("%s", loc(TXT_default_background_color));

            v3f background_color = milton_default_background_color(settings);
            if ( ImGui::ColorEdit3(loc(TXT_color), background_color.d) ) {
                settings->background_color = background_color;
                settings->custom_background_color = 1;
            }

            if ( ImGui::Button(loc(TXT_set_current_background_color_as_default)) ) {
                settings->background_color = milton->view->background_color;
                settings->custom_background_color = 1;
            }
        }
        if ( ImGui::CollapsingHeader(loc(TXT_ui_perspective_guides)) ) {
            float gradient_opacity =
                (1.0f - clamp(settings->perspective_gradient_transparency,
                              0.0f, 1.0f)) * 100.0f;
            if ( ImGui::SliderFloat(loc(TXT_ui_perspective_gradient_opacity),
                                    &gradient_opacity, 0.0f, 100.0f, "%.0f%%") ) {
                settings->perspective_gradient_transparency =
                    1.0f - gradient_opacity / 100.0f;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_0_is_fully_transparent_100_is_fully));
            }
            int perspective_sample =
                clamp(settings->perspective_snap_sample_index, 0, 3);
            const char* perspective_sample_labels[] =
                {"32 px", "64 px", "128 px", "256 px"};
            if ( ImGui::SliderInt(loc(TXT_ui_perspective_guide_sample), &perspective_sample,
                                  0, 3,
                                  perspective_sample_labels[perspective_sample]) ) {
                settings->perspective_snap_sample_index =
                    perspective_sample;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_distance_sampled_before_selecting_a_perspective_guide));
            }
            float perspective_upward_bias =
                clamp(settings->perspective_upward_bias, 0.0f, 1.0f)
                * 100.0f;
            if ( ImGui::SliderFloat(loc(TXT_ui_perspective_upward_bias),
                                    &perspective_upward_bias,
                                    0.0f, 100.0f, "%.0f%%") ) {
                settings->perspective_upward_bias =
                    perspective_upward_bias / 100.0f;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_50_preserves_the_default_tie_break_nhigher));
            }
        }
        if ( ImGui::CollapsingHeader(loc(TXT_ui_rendering)) ) {
            {
                gui_backend_settings(gui->backend);
                bool vs = settings->vsync_off == 0;
                if ( ImGui::Checkbox(loc(TXT_ui_vsync), &vs) ) { settings->vsync_off = vs ? 0 : 1; }
                if ( !vs && settings->max_fps == 0 ) { ImGui::TextDisabled("%s", loc(TXT_ui_vsync_off_the_refresh_rate_cap_still)); }
            }
            {
                int fps = settings->max_fps;
                if ( ImGui::SliderInt(loc(TXT_ui_max_fps_0_refresh_rate), &fps, 0, 240) ) {
                    if ( fps > 0 && fps < 20 ) { fps = 20; }
                    settings->max_fps = (u8)fps;
                }
            }
            ImGui::Separator();
            {
                int mb = clamp(settings->navigation_cache_mb, 64, 2048);
                if ( ImGui::SliderInt(loc(TXT_ui_navigation_cache), &mb, 64, 2048, "%d MiB") ) {
                    settings->navigation_cache_mb = mb;
                }
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("%s", loc(TXT_ui_vram_target_for_previously_rendered_navigation_previews));
                }
            }
            int buffer_mb = clamp(settings->stroke_buffer_mb, 16, 512);
            if ( ImGui::SliderInt(loc(TXT_ui_stroke_buffer), &buffer_mb, 16, 512, "%d MiB") ) {
                settings->stroke_buffer_mb = buffer_mb;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_uses_vram_on_demand_to_speed_up));
            }
            bool minimum_animation = settings->minimum_open_animation != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_play_opening_animation_for_at_least_600), &minimum_animation) ) {
                settings->minimum_open_animation = minimum_animation;
            }
            bool high_precision = settings->high_precision_canvas != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_reduce_blur_banding_restart_required), &high_precision) ) {
                settings->high_precision_canvas = high_precision ? 1 : 0;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_keeps_more_color_and_opacity_precision_when));
            }
        }
        if ( ImGui::CollapsingHeader(loc(TXT_ui_diagnostics)) ) {
            bool show_stats = settings->show_perf_stats != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_show_performance_stats), &show_stats) ) {
                settings->show_perf_stats = show_stats ? 1 : 0;
            }
            bool show_tiles = settings->show_tile_boundaries != 0;
            if ( ImGui::Checkbox(loc(TXT_ui_show_tile_boundaries_debug), &show_tiles) ) {
                settings->show_tile_boundaries = show_tiles;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("%s", loc(TXT_ui_overlay_the_canvas_tile_grid_at_the));
            }
        }
        if ( ImGui::CollapsingHeader(loc(TXT_ui_video_export)) ) {
            ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x);
            if ( ImGui::InputText(loc(TXT_ui_ffmpeg_executable), settings->ffmpeg_path,
                                  sizeof(settings->ffmpeg_path)) ) {
                milton->flight_video->ffmpeg_verified = false;
                milton->flight_video->ffmpeg_version[0] = 0;
            }
            ImGui::PopItemWidth();
            if ( ImGui::Button(loc(TXT_ui_verify_ffmpeg)) ) {
                milton->flight_video->ffmpeg_verified = platform_ffmpeg_verify(
                    settings->ffmpeg_path,
                    milton->flight_video->ffmpeg_version,
                    sizeof(milton->flight_video->ffmpeg_version));
                if ( milton->flight_video->ffmpeg_verified ) {
                    milton->flight_video->resolution = FlightVideoResolution_1080P;
                    milton->flight_video->fps_index = 1;
                    milton->flight_video->quality_index = 1;
                }
            }
            ImGui::SameLine();
            if ( milton->flight_video->ffmpeg_verified ) {
                ImGui::TextDisabled("%s", milton->flight_video->ffmpeg_version);
            } else if ( settings->ffmpeg_path[0] ) {
                ImGui::TextDisabled("%s", loc(TXT_ui_not_verified));
            } else {
                ImGui::TextDisabled("%s", loc(TXT_ui_optional_enables_mp4_and_webm_export));
            }
        }
        ImGui::EndChild();
    }
    ImGui::End();
}
