static f32 flight_path_angle_delta(f32 from, f32 to);
static void milton_warn_navigation_limit(Milton* milton);
static void cursor_set_and_show(SDL_Cursor* cursor);

struct FlightPathOverlayFrame
{
    ImVec2 center;
    ImVec2 corners[4];
    ImVec2 scale_controls[4];
    ImVec2 rotation;
};

enum FlightPathOverlayHandle
{
    FlightPathOverlayHandle_MOVE,
    FlightPathOverlayHandle_SCALE,
    FlightPathOverlayHandle_ROTATE,
};

static ImRect
gui_flight_path_canvas_bounds(Milton* milton)
{
    ImVec2 lo(0, 0);
    ImVec2 hi((f32)milton->view->screen_size.w, (f32)milton->view->screen_size.h);
    if ( milton->gui->menu_visible ) {
        lo.y += gui_menu_bar_height(milton->gui->scale);
    }
    if ( milton->gui->visible ) {
        gui_canvas_side_bounds(milton->gui, hi.x, &lo.x, &hi.x);
    }
    return ImRect(lo, hi);
}

static ImVec2
gui_flight_path_visible_control(Milton* milton, ImVec2 center, ImVec2 point)
{
    ImRect bounds = gui_flight_path_canvas_bounds(milton);
    bounds.Expand(-milton->gui->scale * 12);
    const ImVec2 lo = bounds.Min;
    const ImVec2 hi = bounds.Max;
    if ( center.x < lo.x || center.x > hi.x || center.y < lo.y || center.y > hi.y ) {
        return point;
    }
    const ImVec2 delta = point - center;
    f32 t = 1.0f;
    if ( delta.x > 0 ) { t = min(t, (hi.x - center.x) / delta.x); }
    if ( delta.x < 0 ) { t = min(t, (lo.x - center.x) / delta.x); }
    if ( delta.y > 0 ) { t = min(t, (hi.y - center.y) / delta.y); }
    if ( delta.y < 0 ) { t = min(t, (lo.y - center.y) / delta.y); }
    return center + delta * t;
}

static b32
gui_flight_path_frame(Milton* milton, const FlightPathKeyframe& keyframe,
                      FlightPathOverlayFrame* frame)
{
    CanvasView* view = milton->view;
    v2l center;
    v2l local;
    double scale;
    if ( view->screen_size.h <= 0 || !flight_local_view(milton->canvas,keyframe,&local,&scale)
         || !try_canvas_to_raster_with_scale(view, local, view->scale, &center) ) {
        return false;
    }
    frame->center = ImVec2((f32)center.x, (f32)center.y);
    const double half_h = (double)view->screen_size.h * 0.5 * scale / view->scale;
    const double half_w = half_h * 16.0 / 9.0;
    const double angle = (double)keyframe.angle - view->angle;
    const double c = cos(angle);
    const double s = sin(angle);
    const double flip = view->flipped ? -1.0 : 1.0;
    for ( i32 i = 0; i < 4; ++i ) {
        const double x = (i == 0 || i == 3) ? -half_w : half_w;
        const double y = i < 2 ? -half_h : half_h;
        const double dx = flip * (x*c - y*s);
        const double dy = y*c + x*s;
        frame->corners[i] = frame->center + ImVec2((f32)dx, (f32)dy);
        const double radius = hypot(dx, dy);
        const double control_scale = radius > 0 ? max(1.0, milton->gui->scale * 24.0 / radius) : 1.0;
        frame->scale_controls[i] = gui_flight_path_visible_control(
            milton, frame->center, frame->center + ImVec2((f32)(dx * control_scale),
                                                         (f32)(dy * control_scale)));
    }
    const ImVec2 up = ImVec2((f32)(flip * s), (f32)-c);
    frame->rotation = gui_flight_path_visible_control(
        milton, frame->center, frame->center + up * ((f32)half_h + milton->gui->scale * 24));
    return true;
}

static b32
gui_flight_path_edit(Milton* milton, const FlightPathKeyframe& original,
                     FlightPathOverlayHandle handle, ImVec2 start, ImVec2 pointer,
                     FlightPathKeyframe* result)
{
    CanvasView* view = milton->view;
    FlightPathKeyframe edited = original;
    if ( handle == FlightPathOverlayHandle_MOVE ) {
        v2l ignored;
        double local_scale;
        if (!flight_local_view(milton->canvas,original,&ignored,&local_scale) || local_scale<=0) return false;
        double units = view->scale * double(original.scale) / local_scale;
        double x = (double)pointer.x - start.x;
        const double y = (double)pointer.y - start.y;
        if ( view->flipped ) { x = -x; }
        const double c = cos((double)view->angle);
        const double s = sin((double)view->angle);
        if ( !canvas_add_integral_offset(original.center.x, round((x*c - y*s) * units),
                                         &edited.center.x)
             || !canvas_add_integral_offset(original.center.y, round((y*c + x*s) * units),
                                             &edited.center.y) ) {
            return false;
        }
    } else {
        FlightPathOverlayFrame frame;
        if ( !gui_flight_path_frame(milton, original, &frame) ) { return false; }
        const ImVec2 a = start - frame.center;
        const ImVec2 b = pointer - frame.center;
        const double start_radius = hypot((double)a.x, (double)a.y);
        const double radius = hypot((double)b.x, (double)b.y);
        if ( !(start_radius > 0.0) || !isfinite(radius) ) { return false; }
        if ( handle == FlightPathOverlayHandle_SCALE ) {
            const double scale = (double)original.scale * radius / start_radius;
            edited.scale = (i64)llround(clamp(scale, (double)milton_min_scale(milton),
                                             (double)milton_max_scale(milton)));
        } else if ( radius > 0.0 ) {
            const f32 delta = flight_path_angle_delta((f32)atan2(a.y, a.x),
                                                       (f32)atan2(b.y, b.x));
            edited.angle = original.angle + (view->flipped ? -delta : delta);
        }
    }

    // The entire target viewport, not just its center, must remain representable.
    CanvasView target = *view;
    target.pan_center = edited.center;
    target.zoom_center = {};
    target.angle = edited.angle;
    target.flipped = edited.flipped;
    const i64 half_h = (view->screen_size.h + 1LL) / 2;
    const i64 half_w = (i64)ceil((double)half_h * 16.0 / 9.0);
    const v2l corners[] = {{-half_w, -half_h}, {half_w, -half_h},
                           {half_w, half_h}, {-half_w, half_h}};
    v2l checked;
    for ( const v2l corner : corners ) {
        if ( !try_raster_to_canvas_with_scale(&target, corner, edited.scale, &checked) ) {
            return false;
        }
    }
    *result = edited;
    return true;
}

static bool
gui_flight_path_hit(ImVec2 pointer, ImVec2 point, f32 radius)
{
    return hypotf(pointer.x - point.x, pointer.y - point.y) <= radius;
}

static i32
gui_flight_path_editable_keyframe(Milton* milton)
{
    const FlightPath* path = milton->flight_path;
    const DArray<FlightPathKeyframe>& keyframes = milton->canvas->flight_path;
    if ( path->playing || keyframes.count == 0 ) { return -1; }
    if ( path->selected_keyframe >= 0 && path->selected_keyframe < keyframes.count ) {
        return path->selected_keyframe;
    }
    if ( path->playhead <= keyframes.data[0].time ) { return 0; }
    if ( path->playhead >= keyframes.data[keyframes.count - 1].time ) {
        return (i32)keyframes.count - 1;
    }
    for ( i64 i = 0; i < keyframes.count; ++i ) {
        if ( fabs(path->playhead - keyframes.data[i].time) <= 0.001 ) { return (i32)i; }
    }
    return -1;
}

static bool
gui_flight_path_frame_hit(ImVec2 pointer, const FlightPathOverlayFrame& frame, f32 radius)
{
    for ( i32 i = 0; i < 4; ++i ) {
        const ImVec2 a = frame.corners[i];
        const ImVec2 delta = frame.corners[(i + 1) % 4] - a;
        const f32 length_squared = delta.x * delta.x + delta.y * delta.y;
        if ( length_squared <= 0 ) { continue; }
        const ImVec2 relative = pointer - a;
        const f32 t = clamp((relative.x * delta.x + relative.y * delta.y) / length_squared,
                             0.0f, 1.0f);
        if ( gui_flight_path_hit(pointer, a + delta * t, radius) ) { return true; }
    }
    return false;
}

static void
gui_flight_path_overlay(Milton* milton, PlatformState* platform, MiltonInput* input)
{
    FlightPath* path = milton->flight_path;
    struct Drag
    {
        b32 active;
        i32 index;
        FlightPathOverlayHandle handle;
        FlightPathKeyframe original;
        ImVec2 start;
    };
    static Drag drag = {};
    if ( !path->show_path || !platform || milton->flight_video->active
         || milton->current_mode == MiltonMode::EXPORTING
         || milton->current_mode == MiltonMode::HISTORY || milton->gui->hud_visible ) {
        drag.active = false;
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    DArray<FlightPathKeyframe>& keyframes = milton->canvas->flight_path;
    if ( !io.MouseDown[0] || path->playing || drag.index >= keyframes.count
         || (drag.active && path->selected_keyframe != drag.index) ) {
        drag.active = false;
    }
    const bool can_edit = !path->playing && milton->working_stroke.num_points == 0
                          && !platform->is_panning && !platform->is_space_down
                          && milton->current_mode != MiltonMode::TRANSFORM
                          && milton->current_mode != MiltonMode::DRAG_ZOOM
                          && !gui_point_hovers(milton->gui, platform->pointer)
                          && gui_flight_path_canvas_bounds(milton).Contains(io.MousePos)
                          && GImGui->HoveredWindow == NULL
                          && GImGui->OpenPopupStack.Size == 0;
    const f32 ui = milton->gui->scale;
    const f32 hit_radius = ui * 10;
    i32 hovered = -1;
    FlightPathOverlayHandle handle = FlightPathOverlayHandle_MOVE;
    FlightPathOverlayFrame selected_frame;
    const i32 selected = gui_flight_path_editable_keyframe(milton);
    if ( can_edit && selected >= 0 && selected < keyframes.count
         && gui_flight_path_frame(milton, keyframes[selected], &selected_frame) ) {
        if ( gui_flight_path_hit(io.MousePos, selected_frame.rotation, hit_radius) ) {
            hovered = selected;
            handle = FlightPathOverlayHandle_ROTATE;
        }
        for ( i32 i = 0; i < 4 && hovered < 0; ++i ) {
            if ( gui_flight_path_hit(io.MousePos, selected_frame.scale_controls[i], hit_radius) ) {
                hovered = selected;
                handle = FlightPathOverlayHandle_SCALE;
            }
        }
        if ( hovered < 0 && gui_flight_path_frame_hit(io.MousePos, selected_frame, ui * 6) ) {
            hovered = selected;
        }
    }
    for ( i64 i = keyframes.count - 1; can_edit && hovered < 0 && i >= 0; --i ) {
        FlightPathOverlayFrame frame;
        if ( gui_flight_path_frame(milton, keyframes[i], &frame)
             && gui_flight_path_hit(io.MousePos, frame.center, hit_radius) ) {
            hovered = (i32)i;
        }
    }
    if ( hovered >= 0 && ImGui::IsMouseClicked(0) ) {
        milton_flight_path_select(milton, hovered, false, false);
        path->playhead = keyframes[hovered].time;
        drag = {true, hovered, handle, keyframes[hovered], io.MousePos};
    }
    if ( drag.active ) {
        FlightPathKeyframe edited;
        if ( gui_flight_path_edit(milton, drag.original, drag.handle,
                                  drag.start, io.MousePos, &edited) ) {
            keyframes[drag.index] = edited;
        } else {
            milton_warn_navigation_limit(milton);
        }
        platform->force_next_frame = true;
    }
    if ( hovered >= 0 || drag.active ) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if ( !platform->tablet.proximity && platform->cursor_sizeall ) { cursor_set_and_show(platform->cursor_sizeall); }
        if ( drag.active ) {
            platform->num_point_results = 0;
            platform->is_pointer_down = false;
            platform->imgui_pointer_captured = true;
            input->flags |= MiltonInputFlags_IMGUI_GRABBED_INPUT;
        }
        if ( !drag.active ) {
            ImGui::SetTooltip("%s", handle == FlightPathOverlayHandle_MOVE
                              ? loc(TXT_ui_drag_frame_outline_or_center_to_move_keyframe)
                              : handle == FlightPathOverlayHandle_SCALE
                              ? loc(TXT_ui_drag_to_zoom_keyframe) : loc(TXT_ui_drag_to_rotate_keyframe));
        }
    }

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
        | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs
        | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground;
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##flight_path_overlay", NULL, flags);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImRect bounds = gui_flight_path_canvas_bounds(milton);
    draw->PushClipRect(bounds.Min, bounds.Max, true);
    const ImU32 red = IM_COL32(245, 65, 65, 230);
    for ( i64 i = 1; i < keyframes.count; ++i ) {
        if ( keyframes[i - 1].stop ) { continue; }
        ImVec2 previous;
        bool have_previous = false;
        for ( i32 step = 0; step <= 32; ++step ) {
            const double time = keyframes[i - 1].time
                              + (keyframes[i].time - keyframes[i - 1].time) * step / 32.0;
            FlightPathKeyframe sample;
            v2l raster, local;
            double scale;
            if ( milton_flight_path_sample(milton, time, &sample)
                 && flight_local_view(milton->canvas,sample,&local,&scale)
                 && try_canvas_to_raster_with_scale(milton->view, local,
                                                     milton->view->scale, &raster) ) {
                const ImVec2 center((f32)raster.x, (f32)raster.y);
                if ( have_previous ) { draw->AddLine(previous, center, red, ui * 2); }
                previous = center;
                have_previous = true;
            } else {
                have_previous = false;
            }
        }
    }
    FlightPathKeyframe sample;
    FlightPathOverlayFrame frame;
    if ( milton_flight_path_sample(milton, path->playhead, &sample)
         && gui_flight_path_frame(milton, sample, &frame) ) {
        draw->AddPolyline(frame.corners, 4, red, ui * 2, ImDrawFlags_Closed);
    }
    const i32 editable_index = gui_flight_path_editable_keyframe(milton);
    for ( i64 i = 0; i < keyframes.count; ++i ) {
        if ( !gui_flight_path_frame(milton, keyframes[i], &frame) ) { continue; }
        const bool editable = i == editable_index;
        if ( editable ) {
            draw->AddPolyline(frame.corners, 4, red, ui * 2, ImDrawFlags_Closed);
            for ( i32 corner = 0; corner < 4; ++corner ) {
                const ImVec2 control = frame.scale_controls[corner];
                draw->AddLine(frame.corners[corner], control, IM_COL32(245, 65, 65, 100), ui);
                draw->AddRectFilled(control - ImVec2(ui * 7, ui * 7),
                                     control + ImVec2(ui * 7, ui * 7), IM_COL32(0, 0, 0, 220));
                draw->AddRectFilled(control - ImVec2(ui * 5, ui * 5),
                                     control + ImVec2(ui * 5, ui * 5), IM_COL32(255, 255, 255, 255));
                draw->AddRect(control - ImVec2(ui * 5, ui * 5),
                               control + ImVec2(ui * 5, ui * 5), red, 0.f, ui * 2);
            }
            draw->AddLine((frame.corners[0] + frame.corners[1]) * 0.5f, frame.rotation, red, ui);
            draw->AddCircleFilled(frame.rotation, ui * 8, IM_COL32(0, 0, 0, 220), 20);
            draw->AddCircleFilled(frame.rotation, ui * 6, IM_COL32(255, 255, 255, 255), 20);
            draw->AddCircle(frame.rotation, ui * 6, red, 20, ui * 2);
        }
        draw->AddCircleFilled(frame.center, ui * 6, IM_COL32(0, 0, 0, 200), 16);
        draw->AddCircleFilled(frame.center, ui * 4, red, 16);
        char label[24];
        snprintf(label, sizeof(label), "%lld", (long long)i + 1);
        draw->AddText(frame.center + ImVec2(ui * 9, ui * 5), red, label);
    }
    draw->PopClipRect();
    ImGui::End();
    ImGui::PopStyleVar();
}

static void
gui_flight_path_window(Milton* milton)
{
    FlightPath* path = milton->flight_path;
    const f32 ui_scale = milton->gui->scale;
    ImGui::SetNextWindowSize(ImVec2(ui_scale * 720, ui_scale * 300), ImGuiCond_FirstUseEver);
    bool open = milton->gui->show_flight_path != 0;
    if ( !ImGui::Begin(loc_window(TXT_ui_flight_path), &open) ) {
        milton->gui->show_flight_path = open;
        ImGui::End();
        return;
    }
    milton->gui->show_flight_path = open;

    bool show_path = path->show_path != 0;
    if ( ImGui::Checkbox(loc(TXT_ui_show_flight_path), &show_path) ) { path->show_path = show_path; }
    if ( ImGui::IsItemHovered() ) {
        ImGui::SetTooltip("%s", loc(TXT_ui_show_the_path_and_red_16_9));
    }

    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    const bool had_keyframes = keyframes->count > 0;
    bool has_selected_keyframe = path->selected_count > 0;
    ImGui::TextDisabled("%s", loc(TXT_ui_keyframes));
    if ( ImGui::Button(loc(TXT_ui_add)) ) { milton_flight_path_add_keyframe(milton); }
    ImGui::SameLine();
    if ( ImGui::Button(loc(TXT_ui_update)) ) {
        if ( has_selected_keyframe ) {
            milton_flight_path_update_keyframe(milton, path->selected_keyframe);
        }
    }
    ImGui::SameLine();
    if ( ImGui::Button(loc(TXT_delete)) && has_selected_keyframe ) {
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
    const char* frame_type_items[] = {loc(TXT_ui_scene), loc(TXT_ui_flythrough), loc(TXT_ui_flight_stop)};
    int frame_type = has_selected_keyframe
                   ? ((*keyframes)[path->selected_keyframe].stop ? 2
                      : (*keyframes)[path->selected_keyframe].flythrough ? 1 : 0)
                   : 0;
    if ( !has_selected_keyframe ) {
        ImGui::PushItemFlag(ImGuiItemFlags_Disabled, true);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f);
    }
    ImGui::PushItemWidth(ui_scale * 95);
    const bool frame_type_changed = ImGui::Combo(loc(TXT_ui_frame_type), &frame_type,
                                                 frame_type_items, array_count(frame_type_items));
    ImGui::PopItemWidth();
    if ( frame_type_changed && has_selected_keyframe ) {
        FlightPathKeyframe& keyframe = (*keyframes)[path->selected_keyframe];
        keyframe.flythrough = frame_type == 1;
        keyframe.stop = frame_type == 2;
    }
    if ( !has_selected_keyframe ) {
        ImGui::PopStyleVar();
        ImGui::PopItemFlag();
    }
    if ( ImGui::IsItemHovered() ) {
        ImGui::SetTooltip("%s", loc(TXT_ui_flight_modes));
    }
    ImGui::SameLine();
    bool snap_to_keyframes = path->snap_to_keyframes != 0;
    if ( ImGui::Checkbox(loc(TXT_ui_snap_to_selection), &snap_to_keyframes) ) {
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
    const f32 visible_width = ImGui::GetContentRegionAvail().x;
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
        ImGui::SetTooltip("%s", loc(TXT_ui_drag_here_to_scrub_the_playhead));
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
        const int frame_type = keyframe.stop ? 2 : keyframe.flythrough ? 1 : 0;
        const int next_type = (frame_type + 1) % 3;
        keyframe.flythrough = next_type == 1;
        keyframe.stop = next_type == 2;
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
        const char* frame_type = keyframe->stop ? loc(TXT_ui_flight_stop)
                               : keyframe->flythrough ? loc(TXT_ui_flythrough) : loc(TXT_ui_scene);
        if ( hovered_keyframe == i ) {
            ImGui::SetTooltip(loc(TXT_ui_keyframe_lld_s_n_2f_seconds),
                              (long long)(i + 1), frame_type, keyframe->time);
        }
        const ImU32 type_color = keyframe->stop ? IM_COL32(225, 75, 75, 255)
                               : keyframe->flythrough ? IM_COL32(75, 190, 100, 255)
                               : accent;
        if ( keyframe->stop ) {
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

    ImGui::TextDisabled("%s", loc(TXT_ui_playback));
    if ( ImGui::Button(path->playing ? loc(TXT_ui_pause) : loc(TXT_ui_play)) && had_keyframes ) {
        if ( path->playing ) { milton_flight_path_stop(milton); }
        else { milton_flight_path_play(milton, path->loop); }
    }
    ImGui::SameLine();
    if ( ImGui::Button(loc(TXT_ui_rewind)) ) {
        milton_flight_path_stop(milton);
        milton_flight_path_clear_selection(milton);
        milton_flight_path_seek(milton, 0.0);
    }
    ImGui::SameLine();
    bool loop = path->loop != 0;
    bool render_during_playback = path->render_during_playback != 0;
    if ( ImGui::Checkbox(loc(TXT_ui_render_preview), &render_during_playback) ) {
        path->render_during_playback = render_during_playback;
        path->last_preview_ms = 0;
        path->preview_frame_pending = render_during_playback && path->playing;
    }
    if ( ImGui::IsItemHovered() ) {
        ImGui::SetTooltip("%s", loc(TXT_ui_requests_a_full_canvas_render_about_12));
    }
    ImGui::SameLine();
    if ( ImGui::Checkbox(loc(TXT_ui_loop), &loop) ) { path->loop = loop; }

    ImGui::Separator();
    ImGui::TextDisabled("%s", loc(TXT_ui_manage));
    if ( ImGui::Button(loc(TXT_ui_delete_all)) && had_keyframes ) {
        milton_flight_path_delete_all(milton);
    }
    ImGui::SameLine();
    if ( ImGui::Button(loc(TXT_ui_render_to_video)) ) {
        milton->flight_video->dialog_open = true;
    }
    ImGui::End();
    if ( milton->flight_video->dialog_open ) { gui_flight_video_dialog(milton); }
}

// The right panel: the color picker, then the layers and bookmarks panels, all the same width. The
// left edge resizes them horizontally, the edges between them split the height, and clicking a
// title collapses that panel.
void
