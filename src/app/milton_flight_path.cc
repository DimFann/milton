flight_path_angle_delta(f32 from, f32 to)
{
    const f32 two_pi = 6.28318530717958647692f;
    f32 delta = fmodf(to - from, two_pi);
    if ( delta > two_pi * 0.5f ) { delta -= two_pi; }
    if ( delta < -two_pi * 0.5f ) { delta += two_pi; }
    return delta;
}

static double
flight_path_position_tangent(const DArray<FlightPathKeyframe>& keyframes, i64 index, bool y_axis)
{
    if ( !keyframes.data[index].flythrough || keyframes.count < 2 ) { return 0.0; }
    const i64 previous = max((i64)0, index - 1);
    const i64 next = min(keyframes.count - 1, index + 1);
    const double dt = keyframes.data[next].time - keyframes.data[previous].time;
    if ( !(dt > 0.0) ) { return 0.0; }
    const i64 a = y_axis ? keyframes.data[previous].center.y : keyframes.data[previous].center.x;
    const i64 b = y_axis ? keyframes.data[next].center.y : keyframes.data[next].center.x;
    return canvas_coordinate_difference(b, a) / dt;
}

static double
flight_path_log_scale_tangent(const DArray<FlightPathKeyframe>& keyframes, i64 index)
{
    if ( !keyframes.data[index].flythrough || keyframes.count < 2 ) { return 0.0; }
    const i64 previous = max((i64)0, index - 1);
    const i64 next = min(keyframes.count - 1, index + 1);
    const double dt = keyframes.data[next].time - keyframes.data[previous].time;
    if ( !(dt > 0.0) ) { return 0.0; }
    return (log(max((i64)1, keyframes.data[next].scale))
            - log(max((i64)1, keyframes.data[previous].scale))) / dt;
}

static double
flight_path_angle_tangent(const DArray<FlightPathKeyframe>& keyframes, i64 index)
{
    if ( !keyframes.data[index].flythrough || keyframes.count < 2 ) { return 0.0; }
    const i64 previous = max((i64)0, index - 1);
    const i64 next = min(keyframes.count - 1, index + 1);
    const double dt = keyframes.data[next].time - keyframes.data[previous].time;
    if ( !(dt > 0.0) ) { return 0.0; }
    const f32 current = keyframes.data[index].angle;
    const double before = current + flight_path_angle_delta(current, keyframes.data[previous].angle);
    const double after = current + flight_path_angle_delta(current, keyframes.data[next].angle);
    return (after - before) / dt;
}

b32
milton_flight_path_sample(Milton const* milton, double time, FlightPathKeyframe* result)
{
    if ( !milton || !milton->canvas ) { return false; }
    const DArray<FlightPathKeyframe>& keyframes = milton->canvas->flight_path;
    if ( !result || keyframes.count == 0 ) { return false; }
    i64 right = 0;
    while ( right < keyframes.count && keyframes.data[right].time < time ) { ++right; }
    if ( right == 0 ) {
        *result = keyframes.data[0];
        return true;
    }
    if ( right == keyframes.count ) {
        *result = keyframes.data[keyframes.count - 1];
        return true;
    }

    const FlightPathKeyframe& a = keyframes.data[right - 1];
    const FlightPathKeyframe& b = keyframes.data[right];
    const double interval = b.time - a.time;
    const double t = interval > 0.0 ? clamp((time - a.time) / interval, 0.0, 1.0) : 0.0;
    if ( b.scene && t < 1.0 ) {
        *result = a;
        result->time = time;
        return true;
    }
    const double t2 = t * t;
    const double t3 = t2 * t;
    const double h00 = 2.0 * t3 - 3.0 * t2 + 1.0;
    const double h10 = t3 - 2.0 * t2 + t;
    const double h01 = -2.0 * t3 + 3.0 * t2;
    const double h11 = t3 - t2;
    const double dt = b.time - a.time;
    result->time = time;
    result->center.x = a.center.x + (i64)llround(
        canvas_coordinate_difference(b.center.x, a.center.x) * h01
        + dt * (flight_path_position_tangent(keyframes, right - 1, false) * h10
                + flight_path_position_tangent(keyframes, right, false) * h11));
    result->center.y = a.center.y + (i64)llround(
        canvas_coordinate_difference(b.center.y, a.center.y) * h01
        + dt * (flight_path_position_tangent(keyframes, right - 1, true) * h10
                + flight_path_position_tangent(keyframes, right, true) * h11));
    const double a_log_scale = log(max((i64)1, a.scale));
    const double b_log_scale = log(max((i64)1, b.scale));
    const double log_scale = h00 * a_log_scale + h01 * b_log_scale
                           + dt * (flight_path_log_scale_tangent(keyframes, right - 1) * h10
                                   + flight_path_log_scale_tangent(keyframes, right) * h11);
    result->scale = (i64)llround(exp(log_scale));
    result->scale = clamp(result->scale, milton_min_scale(milton), milton_max_scale(milton));
    const double b_angle = a.angle + flight_path_angle_delta(a.angle, b.angle);
    result->angle = (f32)(h00 * a.angle + h01 * b_angle
                          + dt * (flight_path_angle_tangent(keyframes, right - 1) * h10
                                  + flight_path_angle_tangent(keyframes, right) * h11));
    result->flipped = t < 0.5 ? a.flipped : b.flipped;
    result->flythrough = t < 0.5 ? a.flythrough : b.flythrough;
    result->scene = t < 0.5 ? a.scene : b.scene;
    return true;
}

static void
milton_flight_path_apply(Milton* milton, const FlightPathKeyframe& keyframe)
{
    CanvasView* view = milton->view;
    view->pan_center = keyframe.center;
    view->zoom_center = view->screen_size / 2;
    view->scale = clamp(keyframe.scale, milton_min_scale(milton), milton_max_scale(milton));
    view->angle = isfinite(keyframe.angle) ? keyframe.angle : 0.0f;
    view->flipped = keyframe.flipped ? 1 : 0;
    milton_update_brushes(milton);
    gpu_update_canvas(milton->renderer, milton->canvas, view);
    milton->render_settings.do_full_redraw = true;
}

void
milton_flight_path_clear_selection(Milton* milton)
{
    FlightPath* path = milton->flight_path;
    memset(path->selected_frames, 0, sizeof(path->selected_frames));
    path->selected_count = 0;
    path->selected_keyframe = -1;
}

void
milton_flight_path_select(Milton* milton, i64 index, b32 additive, b32 toggle)
{
    FlightPath* path = milton->flight_path;
    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    if ( index < 0 || index >= keyframes->count ) {
        if ( !additive ) { milton_flight_path_clear_selection(milton); }
        return;
    }
    if ( !additive ) { milton_flight_path_clear_selection(milton); }
    if ( toggle && path->selected_frames[index] ) {
        path->selected_frames[index] = 0;
        --path->selected_count;
        if ( path->selected_keyframe == index ) {
            path->selected_keyframe = -1;
            for ( i64 i = 0; i < keyframes->count; ++i ) {
                if ( path->selected_frames[i] ) { path->selected_keyframe = (i32)i; break; }
            }
        }
        return;
    }
    if ( !path->selected_frames[index] ) {
        path->selected_frames[index] = 1;
        ++path->selected_count;
    }
    path->selected_keyframe = (i32)index;
}

b32
milton_flight_path_is_selected(Milton const* milton, i64 index)
{
    const FlightPath* path = milton->flight_path;
    return index >= 0 && index < milton->canvas->flight_path.count
           && path->selected_frames[index] != 0;
}

double
milton_flight_path_move_selection(Milton* milton, i64 anchor, double delta, b32 ripple)
{
    FlightPath* path = milton->flight_path;
    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    if ( anchor < 0 || anchor >= keyframes->count ) { return 0.0; }
    double min_delta = -(*keyframes)[anchor].time;
    double max_delta = INFINITY;
    if ( ripple ) {
        if ( anchor > 0 ) {
            min_delta = max(min_delta, (*keyframes)[anchor - 1].time + 0.01 - (*keyframes)[anchor].time);
        }
    } else {
        min_delta = -INFINITY;
        max_delta = INFINITY;
        for ( i64 i = 0; i < keyframes->count; ++i ) {
            if ( !path->selected_frames[i] ) { continue; }
            min_delta = max(min_delta, -(*keyframes)[i].time);
            if ( i > 0 && !path->selected_frames[i - 1] ) {
                min_delta = max(min_delta, (*keyframes)[i - 1].time + 0.01 - (*keyframes)[i].time);
            }
            if ( i + 1 < keyframes->count && !path->selected_frames[i + 1] ) {
                max_delta = min(max_delta, (*keyframes)[i + 1].time - 0.01 - (*keyframes)[i].time);
            }
        }
    }
    const double applied = clamp(delta, min_delta, max_delta);
    if ( ripple ) {
        for ( i64 i = anchor; i < keyframes->count; ++i ) { (*keyframes)[i].time += applied; }
    } else {
        for ( i64 i = 0; i < keyframes->count; ++i ) {
            if ( path->selected_frames[i] ) { (*keyframes)[i].time += applied; }
        }
    }
    path->duration = max(path->duration, (*keyframes)[keyframes->count - 1].time);
    path->playhead = (*keyframes)[anchor].time;
    return applied;
}

b32
milton_flight_path_add_keyframe(Milton* milton)
{
    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    if ( keyframes->count >= MAX_FLIGHT_PATH_KEYFRAMES ) { return false; }

    v2l center;
    CanvasView* view = milton->view;
    if ( !try_raster_to_canvas_with_scale(view, v2i_to_v2l(view->screen_size / 2), view->scale, &center) ) {
        milton_warn_navigation_limit(milton);
        return false;
    }

    FlightPath* path = milton->flight_path;
    double insert_time = path->playhead;
    const i64 selected = path->selected_keyframe;
    if ( selected >= 0 && selected < keyframes->count ) {
        insert_time = selected + 1 < keyframes->count
                    ? ((*keyframes)[selected].time + (*keyframes)[selected + 1].time) * 0.5
                    : (*keyframes)[selected].time + 1.0;
    }
    FlightPathKeyframe keyframe = {insert_time, center, view->scale, view->angle,
                                   view->flipped != 0, false, false};
    i64 insert = 0;
    while ( insert < keyframes->count && (*keyframes)[insert].time < keyframe.time - 0.001 ) { ++insert; }
    if ( insert < keyframes->count && fabs((*keyframes)[insert].time - keyframe.time) <= 0.001 ) {
        milton_flight_path_select(milton, insert, false, false);
        path->playhead = (*keyframes)[insert].time;
        path->playing = false;
        return true;
    } else {
        push(keyframes, keyframe);
        for ( i64 i = keyframes->count - 1; i > insert; --i ) { (*keyframes)[i] = (*keyframes)[i - 1]; }
        (*keyframes)[insert] = keyframe;
        milton_flight_path_select(milton, insert, false, false);
    }

    path->playing = false;
    path->playhead = keyframe.time;
    path->duration = max(path->duration, keyframe.time);
    return true;
}

b32
milton_flight_path_update_keyframe(Milton* milton, i64 index)
{
    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    if ( index < 0 || index >= keyframes->count ) { return false; }

    v2l center;
    CanvasView* view = milton->view;
    if ( !try_raster_to_canvas_with_scale(view, v2i_to_v2l(view->screen_size / 2), view->scale, &center) ) {
        milton_warn_navigation_limit(milton);
        return false;
    }

    FlightPathKeyframe& keyframe = (*keyframes)[index];
    keyframe.center = center;
    keyframe.scale = view->scale;
    keyframe.angle = view->angle;
    keyframe.flipped = view->flipped != 0;
    milton->flight_path->playing = false;
    milton_flight_path_select(milton, index, false, false);
    milton->flight_path->playhead = keyframe.time;
    return true;
}

void
milton_flight_path_delete_keyframe(Milton* milton, i64 index)
{
    DArray<FlightPathKeyframe>* keyframes = &milton->canvas->flight_path;
    if ( index < 0 || index >= keyframes->count ) { return; }
    for ( i64 i = index; i + 1 < keyframes->count; ++i ) { (*keyframes)[i] = (*keyframes)[i + 1]; }
    --keyframes->count;
    milton->flight_path->playing = false;
    milton_flight_path_clear_selection(milton);
}

void
milton_flight_path_delete_all(Milton* milton)
{
    reset(&milton->canvas->flight_path);
    FlightPath* path = milton->flight_path;
    path->playing = false;
    path->playhead = 0.0;
    milton_flight_path_clear_selection(milton);
    path->last_preview_ms = 0;
    path->preview_frame_pending = false;
}

void
milton_flight_path_seek(Milton* milton, double time)
{
    FlightPath* path = milton->flight_path;
    path->playhead = clamp(time, 0.0, path->duration);
    FlightPathKeyframe keyframe = {};
    if ( milton_flight_path_sample(milton, path->playhead, &keyframe) ) {
        milton_flight_path_apply(milton, keyframe);
    }
}

static double
flight_path_playback_end(Milton const* milton)
{
    const DArray<FlightPathKeyframe>& keyframes = milton->canvas->flight_path;
    return keyframes.count > 0 ? keyframes.data[keyframes.count - 1].time : 0.0;
}

void
milton_flight_path_play(Milton* milton, b32 loop)
{
    FlightPath* path = milton->flight_path;
    if ( milton->canvas->flight_path.count == 0 ) { return; }
    const double playback_end = flight_path_playback_end(milton);
    if ( !(playback_end > 0.0) ) {
        milton_flight_path_seek(milton, playback_end);
        path->playing = false;
        return;
    }
    if ( path->playhead >= playback_end ) { path->playhead = 0.0; }
    path->loop = loop != 0;
    milton_flight_path_clear_selection(milton);
    path->playing = true;
    path->last_tick_ms = SDL_GetTicks();
    path->last_preview_ms = 0;
}

void
milton_flight_path_stop(Milton* milton)
{
    milton->flight_path->playing = false;
}

void
milton_flight_path_tick(Milton* milton, u32 now)
{
    FlightPath* path = milton->flight_path;
    if ( !path->playing ) {
        path->last_tick_ms = now;
        return;
    }
    const double elapsed = (double)(now - path->last_tick_ms) * 0.001;
    const double playback_end = flight_path_playback_end(milton);
    path->last_tick_ms = now;
    path->playhead += elapsed;
    const bool reached_end = path->playhead >= playback_end;
    if ( reached_end ) {
        if ( path->loop && playback_end > 0.0 ) {
            path->playhead = fmod(path->playhead, playback_end);
        } else {
            path->playhead = playback_end;
            path->playing = false;
        }
    }
    const u32 preview_elapsed = (u32)(now - path->last_preview_ms);
    const bool preview_interval_elapsed = preview_elapsed >= 83;
    const bool renderer_available = !gpu_canvas_rendering(milton->renderer) || preview_elapsed >= 500;
    if ( !path->render_during_playback
         || (preview_interval_elapsed && renderer_available) || reached_end ) {
        milton_flight_path_seek(milton, path->playhead);
        path->last_preview_ms = now;
        path->preview_frame_pending = path->render_during_playback;
    }
    if ( path->playing && milton->platform ) { milton->platform->force_next_frame = true; }
}

void
