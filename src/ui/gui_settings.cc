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
    const char* labels[] = {"Off", "Fit", "48px", "64px"};
    int index = 0;
    for (int i = 0; i < array_count(sizes); ++i) {
        if ( settings->brush_preview_size == sizes[i] ) { index = i; }
    }
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const f32 width = ImGui::CalcItemWidth();
    if ( ImGui::SliderInt(compact ? "##preview_size" : "Brush preview size", &index, 0, 3, "") ) {
        settings->brush_preview_size = sizes[ImClamp(index, 0, 3)];
    }
    if ( compact ) {
        if ( ImGui::IsItemDeactivatedAfterEdit() ) { milton_settings_save(settings); }
        if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("Brush preview size"); }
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
    ImGui::SetNextWindowSize(ImVec2(ui_scale*480, ui_scale*540), ImGuiSetCond_FirstUseEver);
    if ( ImGui::Begin(loc(TXT_settings)) ) {
        if ( ImGui::Button(loc(TXT_ok)) ) {
            if ( settings->light_theme != gui->original_settings->light_theme
                 && !settings->custom_background_color && !milton->canvas->background_color_set ) {
                milton_set_background_color(milton, milton_default_background_color(settings));
                input->flags |= MiltonInputFlags_FULL_REFRESH;
            }
            milton_settings_save(settings);
            *opened = false;
        }
        ImGui::SameLine();
        if ( ImGui::Button(loc(TXT_cancel)) ) {
            *settings = *gui->original_settings;
            milton->flight_video->ffmpeg_verified = false;
            milton->flight_video->ffmpeg_version[0] = 0;
            *opened = false;
        }

        ImGui::Separator();
        ImGui::BeginChild("ScrollRegion");
        if ( gui->focus_tablet_settings ) {
            ImGui::SetScrollY(0);
            ImGui::SetNextTreeNodeOpen(true);
            gui->focus_tablet_settings = false;
        }
        if ( ImGui::CollapsingHeader("Tablet Input", ImGuiTreeNodeFlags_DefaultOpen) ) {
            gui_smoothing_slider("Pressure smoothing", &settings->pressure_smoothing);
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("0%% skips smoothing. 100%% gives maximum smoothing. The pressure curve and minimum still apply.");
            }
            ImGui::SliderFloat("Minimum pressure", &settings->pressure_min, 0.0f, 0.5f, "%.3f");
            gui_smoothing_slider("Position smoothing", &settings->position_smoothing);
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Applies when stroke smoothing is enabled. 0%% uses raw positions. 100%% gives maximum smoothing.");
            }
            int tilt = settings->tilt_smoothing_percent;
            if ( ImGui::SliderInt("Tilt smoothing", &tilt, 0, 100, "%d%%") ) {
                settings->tilt_smoothing_percent = (u8)tilt;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("0%% is off. Higher values steady the angle and make turns respond more slowly.");
            }
            ImGui::TextUnformatted("Pressure response curve");
            gui_pressure_curve_editor(settings, ui_scale);
            const char* scrub_items[] = { "Alt + RMB hover scrub", "Ctrl + Alt + LMB / pen tip drag", "Both" };
            int scrub = settings->brush_scrub_trigger;
            if ( scrub < 0 || scrub > 2 ) { scrub = 2; }
            if ( ImGui::Combo("Brush size scrub", &scrub, scrub_items, 3) ) {
                settings->brush_scrub_trigger = (u8)scrub;
            }
            bool by_distance = settings->brush_resize_by_distance != 0;
            if ( ImGui::Checkbox("Ctrl + Alt resize by drag distance", &by_distance) ) {
                settings->brush_resize_by_distance = by_distance ? 1 : 0;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Like Paint Tool SAI: the brush becomes as wide on screen as the distance\n"
                                  "dragged from where the resize started. Off: drag sideways to grow or shrink.");
            }
            if ( ImGui::Button("Reset tablet smoothing and pressure") ) {
                MiltonSettings defaults = {};
                settings_init(&defaults);
                settings->pressure_smoothing = defaults.pressure_smoothing;
                settings->pressure_min = defaults.pressure_min;
                settings->position_smoothing = defaults.position_smoothing;
                settings->tilt_smoothing_percent = defaults.tilt_smoothing_percent;
                pressure_curve_reset(settings);
            }
        }
        if ( ImGui::CollapsingHeader("Appearance") ) {
            bool dark = !settings->light_theme;
            if ( ImGui::Checkbox("Dark mode", &dark) ) {
                settings->light_theme = dark ? 0 : 1;
            }
            bool rotates = settings->picker_triangle_rotates != 0;
            if ( ImGui::Checkbox("Rotate color triangle with hue", &rotates) ) {
                settings->picker_triangle_rotates = rotates ? 1 : 0;
            }
        }
        if ( ImGui::CollapsingHeader("Brushes") ) {
            gui_brush_preview_slider(settings);
            ImGui::SliderFloat("Minimum hardness (%)", &settings->hardness_min_percent, 0.0f, 95.0f, "%.0f");
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("The brush panel hardness slider spans this value (shown as 0%%) to 100%%.");
            }
            if ( ImGui::Button("Reset minimum hardness") ) {
                MiltonSettings defaults = {};
                settings_init(&defaults);
                settings->hardness_min_percent = defaults.hardness_min_percent;
            }
            bool bitmap_brushes = settings->enable_bitmap_brushes != 0;
            if ( ImGui::Checkbox("Enable bitmap brushes", &bitmap_brushes) ) {
                settings->enable_bitmap_brushes = bitmap_brushes;
            }
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.68f, 0.26f, 1.0f));
            ImGui::TextWrapped("WARNING: Bitmap brushes are experimental, and extremely costly to render, especially at low (1%%) spacing. "
                               "Enable and use at your own discretion. Support for these may be removed.");
            ImGui::PopStyleColor();
            bool auto_clean = settings->auto_cleanup_erased != 0;
            if ( ImGui::Checkbox("Auto-remove fully erased strokes", &auto_clean) ) {
                settings->auto_cleanup_erased = auto_clean ? 1 : 0;
            }
            if ( ImGui::Button("Clean up erased strokes (current layer)") ) {
                selection_command(milton, SelCmd_CLEANUP);
            }
        }
        if ( ImGui::CollapsingHeader("Navigation") ) {
            ImGui::InputFloat("Brush resize speed (Alt+RMB)", &settings->brush_scrub_speed, 0.05f, 0.25f, 2);
            ImGui::InputFloat("Zoom drag speed (Ctrl+Space+LMB)", &settings->zoom_drag_speed, 0.001f, 0.005f, 4);
            settings->brush_scrub_speed = clamp(settings->brush_scrub_speed, 0.05f, 5.0f);
            settings->zoom_drag_speed = clamp(settings->zoom_drag_speed, 0.0005f, 0.05f);
            if ( ImGui::Button("Reset gesture speeds") ) {
                MiltonSettings defaults = {};
                settings_init(&defaults);
                settings->brush_scrub_speed = defaults.brush_scrub_speed;
                settings->zoom_drag_speed = defaults.zoom_drag_speed;
            }
            const float peek_range = 20;
            int peek_out_percent = 100 * (settings->peek_out_increment / peek_range);
            if (ImGui::SliderInt(loc(TXT_peek_out_increment_percent), &peek_out_percent, 0, 100)) {
                settings->peek_out_increment = (peek_out_percent / 100.0f) * peek_range;
            }

            {
                float* level = &settings->default_zoom_level;
                ImGui::InputFloat("Default zoom level", level, 0.1f, 1.0f, 2);
                *level = clamp(*level, 0.01f, 60.0f);
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("Zoom level used by new documents and Reset Zoom.");
                }
                if ( ImGui::Button("Set current zoom as default") ) {
                    *level = clamp((float)milton_zoom_level(milton, milton->view->scale), 0.01f, 60.0f);
                }
            }
        }
        if ( ImGui::CollapsingHeader("Canvas Defaults") ) {
            ImGui::Text(loc(TXT_default_background_color));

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
        if ( ImGui::CollapsingHeader("Perspective Guides") ) {
            float gradient_opacity =
                (1.0f - clamp(settings->perspective_gradient_transparency,
                              0.0f, 1.0f)) * 100.0f;
            if ( ImGui::SliderFloat("Perspective gradient opacity",
                                    &gradient_opacity, 0.0f, 100.0f, "%.0f%%") ) {
                settings->perspective_gradient_transparency =
                    1.0f - gradient_opacity / 100.0f;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("0%% is fully transparent; 100%% is fully opaque.");
            }
            int perspective_sample =
                clamp(settings->perspective_snap_sample_index, 0, 3);
            const char* perspective_sample_labels[] =
                {"32 px", "64 px", "128 px", "256 px"};
            if ( ImGui::SliderInt("Perspective guide sample", &perspective_sample,
                                  0, 3,
                                  perspective_sample_labels[perspective_sample]) ) {
                settings->perspective_snap_sample_index =
                    perspective_sample;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Distance sampled before selecting a perspective guide.\n"
                                  "Larger values ignore more starting contact motion.");
            }
            float perspective_upward_bias =
                clamp(settings->perspective_upward_bias, 0.0f, 1.0f)
                * 100.0f;
            if ( ImGui::SliderFloat("Perspective upward bias",
                                    &perspective_upward_bias,
                                    0.0f, 100.0f, "%.0f%%") ) {
                settings->perspective_upward_bias =
                    perspective_upward_bias / 100.0f;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("50%% preserves the default tie-break.\n"
                                  "Higher values favor upward guide rays.");
            }
        }
        if ( ImGui::CollapsingHeader("Rendering") ) {
            {
                bool vs = settings->vsync_off == 0;
                if ( ImGui::Checkbox("VSync", &vs) ) { settings->vsync_off = vs ? 0 : 1; }
                if ( !vs && settings->max_fps == 0 ) { ImGui::TextDisabled("VSync off: the refresh-rate cap still applies."); }
            }
            {
                int fps = settings->max_fps;
                if ( ImGui::SliderInt("Max FPS (0 = refresh rate)", &fps, 0, 240) ) {
                    if ( fps > 0 && fps < 20 ) { fps = 20; }
                    settings->max_fps = (u8)fps;
                }
            }
            {
                int mb = clamp(settings->navigation_cache_mb, 64, 2048);
                if ( ImGui::SliderInt("Navigation cache", &mb, 64, 2048, "%d MiB") ) {
                    settings->navigation_cache_mb = mb;
                }
                if ( ImGui::IsItemHovered() ) {
                    ImGui::SetTooltip("VRAM target for previously rendered navigation previews.\n"
                                      "Allocated on demand; rendering buffers and tile caches are additional.\n"
                                      "Higher values retain more visited canvas regions.");
                }
            }
            int buffer_mb = clamp(settings->stroke_buffer_mb, 16, 512);
            if ( ImGui::SliderInt("Stroke buffer", &buffer_mb, 16, 512, "%d MiB") ) {
                settings->stroke_buffer_mb = buffer_mb;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Uses VRAM on demand to speed up undo for up to 64 recent strokes in this view.\n"
                                  "Larger strokes use more space. This does not limit undo history.");
            }
            bool minimum_animation = settings->minimum_open_animation != 0;
            if ( ImGui::Checkbox("Play opening animation for at least 600 ms", &minimum_animation) ) {
                settings->minimum_open_animation = minimum_animation;
            }
            bool high_precision = settings->high_precision_canvas != 0;
            if ( ImGui::Checkbox("Reduce blur banding (restart required)", &high_precision) ) {
                settings->high_precision_canvas = high_precision ? 1 : 0;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Keeps more color and opacity precision when rendering the canvas.\n"
                                  "Defaults to on if at least 4 GiB of dedicated VRAM is detected.\n"
                                  "Uses more GPU memory and may slow rendering. Save and restart to apply.");
            }
        }
        if ( ImGui::CollapsingHeader("Diagnostics") ) {
            bool show_stats = settings->show_perf_stats != 0;
            if ( ImGui::Checkbox("Show performance stats", &show_stats) ) {
                settings->show_perf_stats = show_stats ? 1 : 0;
            }
            bool show_tiles = settings->show_tile_boundaries != 0;
            if ( ImGui::Checkbox("Show tile boundaries (debug)", &show_tiles) ) {
                settings->show_tile_boundaries = show_tiles;
            }
            if ( ImGui::IsItemHovered() ) {
                ImGui::SetTooltip("Overlay the canvas tile grid at the current zoom.");
            }
        }
        if ( ImGui::CollapsingHeader("Video Export") ) {
            ImGui::PushItemWidth(ImGui::GetContentRegionAvailWidth());
            if ( ImGui::InputText("FFmpeg executable", settings->ffmpeg_path,
                                  sizeof(settings->ffmpeg_path)) ) {
                milton->flight_video->ffmpeg_verified = false;
                milton->flight_video->ffmpeg_version[0] = 0;
            }
            ImGui::PopItemWidth();
            if ( ImGui::Button("Verify FFmpeg") ) {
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
                ImGui::TextDisabled("Not verified");
            } else {
                ImGui::TextDisabled("Optional: enables MP4 and WebM export");
            }
        }
        ImGui::EndChild();
    }
    ImGui::End();
}
