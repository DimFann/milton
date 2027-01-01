// Portions from upstream src/milton.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

canvas_view_changed(const RenderSettings* settings, const CanvasView& view, i64 scale)
{
    const CanvasView& previous = settings->previous_view;
    return settings->have_previous_view
           && (previous.scale != scale || previous.pan_center != view.pan_center
               || previous.zoom_center != view.zoom_center || previous.angle != view.angle
               || previous.flipped != view.flipped || previous.screen_size != view.screen_size);
}

static bool
canvas_transform_active(Milton const* milton, MiltonInput const* input, i64 scale)
{
    return milton->flight_video->active || milton->flight_path->playing
           || milton->platform->is_panning || milton->platform->is_space_down
           || milton->platform->is_middle_button_down
           || (input->flags & (MiltonInputFlags_PANNING | MiltonInputFlags_TRANSFORM_INPUT)) || input->scale != 0
           || milton->current_mode == MiltonMode::DRAG_ZOOM
           || milton->current_mode == MiltonMode::TRANSFORM
           || milton->current_mode == MiltonMode::PEEK_OUT
           || canvas_view_changed(&milton->render_settings, *milton->view, scale);
}

static GuiIcon
pan_cursor_icon(const Milton* milton)
{
    const PlatformState* platform = milton->platform;
    if ( platform->is_panning ) { return GuiIcon_HAND_CLOSED; }
    if ( platform->waiting_for_pan_input ||
         (platform->is_space_down && !(SDL_GetModState() & SDL_KMOD_CTRL)
          && milton->current_mode != MiltonMode::TRANSFORM && milton->current_mode != MiltonMode::DRAG_ZOOM) ) {
        return GuiIcon_HAND_OPEN;
    }
    return GuiIcon_COUNT;
}

static bool
block_drawing_for_interaction(Milton* milton, MiltonInput const* input)
{
    bool active = canvas_transform_active(milton, input, milton_render_scale(milton))
                  || milton->current_mode == MiltonMode::EYEDROPPER
                  || input->mode_to_set == MiltonMode::EYEDROPPER;
    bool blocked = active || milton->drawing_interaction_active || milton->drawing_interaction_contact;
    if ( active && (milton->platform->is_pointer_down || input->input_count > 0) ) {
        milton->drawing_interaction_contact = true;
    }
    if ( !active && !milton->platform->is_pointer_down ) {
        milton->drawing_interaction_contact = false;
    }
    milton->drawing_interaction_active = active;
    return blocked;
}

static i64
wheel_zoom_scale(RenderSettings::WheelZoom& path, i64 scale, int direction, i64 minimum, i64 maximum)
{
    if (path.last != scale) path.count = 0;
    if ((direction > 0 && scale <= minimum) || (direction < 0 && scale >= maximum)) return scale;
    if (path.count && path.direction != direction) {
        i64 back = path.scales[--path.count];
        if (back >= minimum && back <= maximum) return path.last = back;
        path.count = 0;
    }
    // 128 entries cover the full 32-bit scale range at the wheel ratio.
    if (path.count == array_count(path.scales)) path.count = 0;
    path.direction = direction;
    path.scales[path.count++] = scale;
    if (direction > 0) {
        i64 next = (i64)ceil(double(scale) / SCALE_FACTOR);
        return path.last = max(minimum, min(next, scale - 1));
    }
    return path.last = min(maximum, (i64)(double(scale) * SCALE_FACTOR) + 1);
}

static bool
update_navigation_preview(RenderSettings* settings, const CanvasView& view, i64 scale,
                          bool navigating, bool drawing, u32 now)
{
    bool moved = canvas_view_changed(settings, view, scale);
    bool was_preview = settings->navigation_preview;
    if ( navigating || moved ) { settings->navigation_changed_at = now; }
    settings->navigation_preview = navigating || (!drawing
        && (moved || (was_preview && (u32)(now - settings->navigation_changed_at) < 120)));
    settings->previous_view = view;
    settings->previous_view.scale = scale;
    settings->have_previous_view = true;
    if ( settings->navigation_preview || was_preview ) { settings->do_full_redraw = true; }
    return settings->navigation_preview;
}

static bool
milton_perspective_control_input(Milton* milton, MiltonInput const* input, bool* changed)
{
    *changed = false;
    PerspectiveState* perspective = &milton->canvas->perspective;
    MiltonGui* gui = milton->gui;
    if ( !perspective->enabled || !perspective->initialized
         || (perspective->mode != PerspectiveMode_1_POINT
             && perspective->mode != PerspectiveMode_2_POINT
             && perspective->mode != PerspectiveMode_3_POINT
             && perspective->mode != PerspectiveMode_5_POINT)
         || gui_point_hovers(gui, milton->platform->pointer) ) {
        gui->perspective_dragging = -1;
         gui->perspective_dragging_fixture = false;
        return false;
    }

    const i32 point_count = perspective->mode == PerspectiveMode_3_POINT ? 3
                            : perspective->mode == PerspectiveMode_2_POINT ? 2 : 1;
    const bool radius_handle = perspective->mode == PerspectiveMode_5_POINT;
    if ( gui->perspective_dragging < 0 && !gui->perspective_dragging_fixture ) {
        if ( !input->ctrl_down || !milton->platform->is_pointer_down
             || input->input_count == 0 ) {
            return false;
        }
        gui->perspective_dragging_radius = false;
        gui->perspective_dragging_opposite_radius = false;
        gui->perspective_dragging_fixture = false;
        const v2l pointer = input->points[input->input_count - 1];
        const double radius_hit = max(12.0f, gui->scale * 12.0f);
        double nearest_distance = radius_hit*radius_hit + 1.0;
        for ( i32 i = 0; i < point_count; ++i ) {
            v2l raster = {};
            if ( !try_canvas_to_raster_with_scale(milton->view, perspective->points[i],
                                                 milton->view->scale, &raster) ) {
                continue;
            }
            const double dx = canvas_coordinate_difference(pointer.x, raster.x);
            const double dy = canvas_coordinate_difference(pointer.y, raster.y);
            const double distance = dx*dx + dy*dy;
            if ( distance <= radius_hit*radius_hit && distance < nearest_distance ) {
                nearest_distance = distance;
                gui->perspective_dragging = i;
            }
        }
        if ( perspective->mode == PerspectiveMode_2_POINT
             || perspective->mode == PerspectiveMode_3_POINT ) {
            v2l center = {}, raster = {};
            if ( perspective_fixture_center(perspective->points[0], perspective->points[1], &center)
                 && try_canvas_to_raster_with_scale(milton->view, center, milton->view->scale,
                                                    &raster) ) {
                const double dx = canvas_coordinate_difference(pointer.x, raster.x);
                const double dy = canvas_coordinate_difference(pointer.y, raster.y);
                const double distance = dx*dx + dy*dy;
                if ( distance <= radius_hit*radius_hit && distance < nearest_distance ) {
                    nearest_distance = distance;
                    gui->perspective_dragging = -1;
                    gui->perspective_dragging_fixture = true;
                }
            }
        }
        if ( radius_handle ) {
            v2l raster = {};
            if ( try_canvas_to_raster_with_scale(milton->view, perspective->five_point_radius,
                                                 milton->view->scale, &raster) ) {
                const double dx = canvas_coordinate_difference(pointer.x, raster.x);
                const double dy = canvas_coordinate_difference(pointer.y, raster.y);
                const double distance = dx*dx + dy*dy;
                if ( distance <= radius_hit*radius_hit && distance < nearest_distance ) {
                    nearest_distance = distance;
                    gui->perspective_dragging = 0;
                    gui->perspective_dragging_radius = true;
                    gui->perspective_dragging_opposite_radius = false;
                }
            }
            v2l center = {}, radius_end = {};
            if ( radius_handle
                 && try_canvas_to_raster_with_scale(milton->view, perspective->points[0],
                                                    milton->view->scale, &center)
                 && try_canvas_to_raster_with_scale(milton->view, perspective->five_point_radius,
                                                    milton->view->scale, &radius_end) ) {
                const v2l opposite = center - (radius_end - center);
                const double dx = canvas_coordinate_difference(pointer.x, opposite.x);
                const double dy = canvas_coordinate_difference(pointer.y, opposite.y);
                const double distance = dx*dx + dy*dy;
                if ( distance <= radius_hit*radius_hit && distance < nearest_distance ) {
                    gui->perspective_dragging = 0;
                    gui->perspective_dragging_radius = true;
                    gui->perspective_dragging_opposite_radius = true;
                }
            }
        }
        if ( gui->perspective_dragging < 0 && !gui->perspective_dragging_fixture ) {
            return false;
        }
        if ( gui->perspective_dragging_fixture
             && !try_raster_to_canvas_with_scale(
                     milton->view, pointer, milton->view->scale,
                     &gui->perspective_drag_fixture_pointer) ) {
            gui->perspective_dragging_fixture = false;
            return false;
        }
    }

    if ( input->input_count > 0 ) {
        v2l point = {};
        if ( try_raster_to_canvas_with_scale(milton->view, input->points[input->input_count - 1],
                                             milton->view->scale, &point) ) {
            if ( gui->perspective_dragging_fixture ) {
                const double dx = canvas_coordinate_difference(
                    point.x, gui->perspective_drag_fixture_pointer.x);
                const double dy = canvas_coordinate_difference(
                    point.y, gui->perspective_drag_fixture_pointer.y);
                v2l translated[3] = {};
                bool translated_ok = true;
                for ( i32 i = 0; i < point_count; ++i ) {
                    translated_ok &= canvas_add_integral_offset(
                                         perspective->points[i].x, dx, &translated[i].x)
                                  && canvas_add_integral_offset(
                                         perspective->points[i].y, dy, &translated[i].y);
                }
                if ( translated_ok ) {
                    for ( i32 i = 0; i < point_count; ++i ) {
                        *changed |= perspective->points[i] != translated[i];
                        perspective->points[i] = translated[i];
                    }
                }
                gui->perspective_drag_fixture_pointer = point;
            } else {
                v2l* dragged = &perspective->points[gui->perspective_dragging];
                if ( gui->perspective_dragging_radius ) {
                    dragged = &perspective->five_point_radius;
                }
                *changed = point != *dragged;
                if ( gui->perspective_dragging_opposite_radius ) {
                    const v2l center = perspective->points[0];
                    const v2l reflected = center - (point - center);
                    *changed = reflected != *dragged;
                    *dragged = reflected;
                } else {
                    if ( perspective->mode == PerspectiveMode_5_POINT
                         && gui->perspective_dragging == 0
                         && !gui->perspective_dragging_radius ) {
                        const v2l delta = point - *dragged;
                        perspective->five_point_radius += delta;
                    }
                    *dragged = point;
                }
            }
        }
    }
    if ( input->flags & (MiltonInputFlags_END_STROKE | MiltonInputFlags_CLICKUP) ) {
        gui->perspective_dragging = -1;
        gui->perspective_dragging_radius = false;
        gui->perspective_dragging_opposite_radius = false;
        gui->perspective_dragging_fixture = false;
    }
    return true;
}

b32
milton_perspective_control_hovered(Milton* milton, v2i point)
{
    PerspectiveState* perspective = &milton->canvas->perspective;
    if ( !perspective->enabled || !perspective->initialized
         || (perspective->mode != PerspectiveMode_1_POINT
             && perspective->mode != PerspectiveMode_2_POINT
             && perspective->mode != PerspectiveMode_3_POINT
             && perspective->mode != PerspectiveMode_5_POINT) ) {
        return false;
    }
    const i32 point_count = perspective->mode == PerspectiveMode_3_POINT ? 3
                            : perspective->mode == PerspectiveMode_2_POINT ? 2 : 1;
    const double radius = max(12.0f, milton->gui->scale * 12.0f);
    for ( i32 i = 0; i < point_count; ++i ) {
        v2l raster = {};
        if ( !try_canvas_to_raster_with_scale(milton->view, perspective->points[i],
                                             milton->view->scale, &raster) ) {
            continue;
        }
        const double dx = canvas_coordinate_difference((i64)point.x, raster.x);
        const double dy = canvas_coordinate_difference((i64)point.y, raster.y);
        if ( dx*dx + dy*dy <= radius*radius ) { return true; }
    }
    if ( perspective->mode == PerspectiveMode_2_POINT
         || perspective->mode == PerspectiveMode_3_POINT ) {
        v2l center = {}, raster = {};
        if ( perspective_fixture_center(perspective->points[0], perspective->points[1], &center)
             && try_canvas_to_raster_with_scale(milton->view, center, milton->view->scale,
                                                &raster) ) {
            const double dx = canvas_coordinate_difference((i64)point.x, raster.x);
            const double dy = canvas_coordinate_difference((i64)point.y, raster.y);
            if ( dx*dx + dy*dy <= radius*radius ) { return true; }
        }
    }
    if ( perspective->mode == PerspectiveMode_5_POINT ) {
        v2l center = {}, radius_end = {};
        if ( try_canvas_to_raster_with_scale(milton->view, perspective->points[0],
                                             milton->view->scale, &center)
             && try_canvas_to_raster_with_scale(milton->view, perspective->five_point_radius,
                                                milton->view->scale, &radius_end) ) {
            const double dx = canvas_coordinate_difference((i64)point.x, radius_end.x);
            const double dy = canvas_coordinate_difference((i64)point.y, radius_end.y);
            if ( dx*dx + dy*dy <= radius*radius ) { return true; }
            const v2l opposite = center - (radius_end - center);
            const double ox = canvas_coordinate_difference((i64)point.x, opposite.x);
            const double oy = canvas_coordinate_difference((i64)point.y, opposite.y);
            if ( ox*ox + oy*oy <= radius*radius ) { return true; }
        }
    }
    return false;
}

void
milton_update_and_render(Milton* milton, MiltonInput const* input)
{
    imm_begin_frame(milton->renderer);

    PROFILE_GRAPH_BEGIN(update);

    b32 end_stroke = (input->flags & MiltonInputFlags_END_STROKE) || (milton->flags & MiltonStateFlags_FINISH_CURRENT_STROKE);

    milton->flags &= ~MiltonStateFlags_FINISH_CURRENT_STROKE;

    milton->render_settings.do_full_redraw = false;

    b32 brush_outline_should_draw = false;
    int render_flags = RenderBackendFlags_NONE;
    bool stroke_history_only = true;
    bool geometry_history = false;

    b32 draw_custom_rectangle = false;  // Custom rectangle used for new strokes, undo/redo.

    b32 should_save =
            ((input->flags & MiltonInputFlags_OPEN_FILE)) ||
            ((input->flags & MiltonInputFlags_SAVE_FILE)) ||
            ((input->flags & MiltonInputFlags_END_STROKE)) ||
            ((input->flags & MiltonInputFlags_UNDO)) ||
            ((input->flags & MiltonInputFlags_REDO)) ||
            ((input->flags & MiltonInputFlags_BACKGROUND_CHANGED)) ||
            ((input->flags & MiltonInputFlags_BOOKMARKS_CHANGED)) ||
            ((input->flags & MiltonInputFlags_ANIMATION_CHANGED)) ||
            ((input->flags & MiltonInputFlags_PERSPECTIVE_CHANGED));

    if ( liquefy_active(milton)
         && (milton->current_mode != MiltonMode::LIQUEFY
             || (input->mode_to_set < MiltonMode::MODE_COUNT && input->mode_to_set != MiltonMode::LIQUEFY)
             || (input->flags & (MiltonInputFlags_OPEN_FILE | MiltonInputFlags_UNDO | MiltonInputFlags_REDO))
             || !liquefy_target_valid(milton)) ) {
        should_save = liquefy_finish(milton) || should_save;
    }

    if ( input->flags & MiltonInputFlags_OPEN_FILE ) {
        milton_load(milton);
        upload_gui(milton);
        milton->render_settings.do_full_redraw = true;
    }

    i32 now = (i32)SDL_GetTicks();
    milton_flight_video_tick(milton);
    milton_flight_path_tick(milton, (u32)now);

    // Set GUI visibility
    {
        size_t idx = get_gui_visibility_index(milton);

        milton->gui->visible = milton->mode_gui_visibility[idx];
    }

    if ( input->flags & MiltonInputFlags_FULL_REFRESH ) {
        milton->render_settings.do_full_redraw = true;
    }

    milton_update_brushes(milton);  // Latch canvas-relative reference sizes before any zoom this frame.

    if ( input->scale ) {
        milton->render_settings.do_full_redraw = true;

        double previous = milton->canvas->continuous_units;
        if (llround(previous)!=milton->view->scale) previous = double(milton->view->scale);
        double requested = input->scale>0 ? previous/SCALE_FACTOR : previous*SCALE_FACTOR;
        if (!canvas_normalize_zoom(milton, requested)) {
            milton->view->scale = wheel_zoom_scale(milton->render_settings.wheel,
                milton->view->scale, input->scale > 0 ? 1 : -1, milton_min_scale(milton), milton_max_scale(milton));
        }

        milton_update_brushes(milton);
        gpu_update_scale(milton->renderer, milton->view->scale);
    }
    else if ( (input->flags & MiltonInputFlags_PANNING) ) {
        // If we are *not* zooming and we are panning, we can copy most of the
        // framebuffer
        if ( !(input->pan_delta == v2l{}) ) {
            milton->render_settings.do_full_redraw = true;
        }
    }

    bool perspective_changed = false;
    bool perspective_consumed = milton_perspective_control_input(milton, input, &perspective_changed);
    should_save = should_save || perspective_changed;
    bool drawing_blocked = perspective_consumed || block_drawing_for_interaction(milton, input);
    if ( drawing_blocked && is_user_drawing(milton) ) {
        end_stroke = true;
        should_save = true;
        milton->primitive_fsm = Primitive_WAITING;
    }

    if ( input->mode_to_set != milton->current_mode
         && mode_is_for_drawing(input->mode_to_set)) {
        end_stroke = true;
    }

    { // Undo / Redo
        if ( (input->flags & (MiltonInputFlags_UNDO | MiltonInputFlags_REDO)) ) {
            auto& stack = (input->flags & MiltonInputFlags_UNDO)
                          ? milton->canvas->history : milton->canvas->redo_stack;
            if (!stack.count || (peek(&stack)->type != HistoryElement_ANIMATION_RANGE &&
                                 !animation_row_history(peek(&stack)->type))) {
                selection_prepare_history(milton);
            }
        }
        if ( (input->flags & MiltonInputFlags_UNDO) ) {
            // Grab undo elements. They might be from deleted layers, so discard dead results.
            while ( milton->canvas->history.count > 0 ) {
                HistoryElement h = pop(&milton->canvas->history);
                if ( animation_row_history(h.type) ) {
                    if (milton_apply_animation_row(milton->canvas,h,false)) { break; }
                    continue;
                }
                if ( h.type == HistoryElement_ANIMATION_RANGE ) {
                    milton_apply_animation_range(milton->canvas,h,false);
                    break;
                }
                if ( h.type == HistoryElement_SELECTION_OP ) {
                    if ( selection_undo_op(milton, &geometry_history) ) {
                        stroke_history_only = false;
                        push(&milton->canvas->redo_stack, h);
                        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                        break;
                    }
                    // Selection details are not saved, so entries loaded from a file are dead.
                    continue;
                }
                if ( h.type == HistoryElement_BACKGROUND_COLOR ) {
                    if ( h.layer_id >= 0 && h.layer_id < milton->canvas->background_changes.count ) {
                        stroke_history_only = false;
                        milton_set_background_color(milton, milton->canvas->background_changes[h.layer_id].before);
                        push(&milton->canvas->redo_stack, h);
                        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                        milton->render_settings.do_full_redraw = true;
                    } else {
                        milton_log("Invalid background color undo history entry %d\n", h.layer_id);
                    }
                    break;
                }
                Layer* l = layer::get_by_id(milton->canvas->root_layer, h.layer_id);
                // found a thing to undo.
                if ( l ) {
                    if ( l->strokes.count > 0 ) {
                        selection_auto_undo(milton, milton->canvas->history.count + 1);
                        Stroke stroke = pop(&l->strokes);
                        animation_refresh_marker(milton->canvas,l,stroke.cel);
                        stroke_history_only &= !(stroke.flags & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH));
                        push(&milton->canvas->stroke_graveyard, stroke);
                        push(&milton->canvas->redo_stack, h);

                        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                        milton->render_settings.do_full_redraw = true;
                    }
                    // Joined entries go together with the one before them.
                    if ( h.type == HistoryElement_STROKE_ADD_JOINED ) { continue; }
                    break;
                }
            }
        }
        else if ( (input->flags & MiltonInputFlags_REDO) ) {
            b32 redo_next = milton->canvas->redo_stack.count > 0;
            while ( redo_next ) {
                HistoryElement h = pop(&milton->canvas->redo_stack);
                switch ( h.type ) {
                case HistoryElement_ANIMATION_TYPE:
                case HistoryElement_ANIMATION_ROW: {
                    if (!milton_apply_animation_row(milton->canvas,h,true)) {
                        redo_next = milton->canvas->redo_stack.count > 0;
                        continue;
                    }
                } break;
                case HistoryElement_ANIMATION_RANGE: {
                    milton_apply_animation_range(milton->canvas,h,true);
                } break;
                case HistoryElement_SELECTION_OP: {
                    if ( selection_redo_op(milton, &geometry_history) ) {
                        stroke_history_only = false;
                        push(&milton->canvas->history, h);
                        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                    }
                } break;
                case HistoryElement_BACKGROUND_COLOR: {
                    if ( h.layer_id >= 0 && h.layer_id < milton->canvas->background_changes.count ) {
                        stroke_history_only = false;
                        milton_set_background_color(milton, milton->canvas->background_changes[h.layer_id].after);
                        push(&milton->canvas->history, h);
                        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                        milton->render_settings.do_full_redraw = true;
                    } else {
                        milton_log("Invalid background color redo history entry %d\n", h.layer_id);
                    }
                } break;
                case HistoryElement_STROKE_ADD:
                case HistoryElement_STROKE_ADD_JOINED: {
                    Layer* l = layer::get_by_id(milton->canvas->root_layer, h.layer_id);
                    if ( l && count(&milton->canvas->stroke_graveyard) > 0 ) {
                        Stroke stroke = pop(&milton->canvas->stroke_graveyard);
                        if ( stroke.layer_id == h.layer_id ) {
                            stroke_history_only &= !(stroke.flags & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH));
                            push(&l->strokes, stroke);
                            animation_refresh_marker(milton->canvas,l,stroke.cel);
                            push(&milton->canvas->history, h);
                            selection_auto_redo(milton, milton->canvas->history.count);

                            render_flags |= RenderBackendFlags_HISTORY_CHANGED;
                            milton->render_settings.do_full_redraw = true;

                            break;
                        }

                        stroke = pop(&milton->canvas->stroke_graveyard);  // Keep popping in case the graveyard has info from deleted layers
                    }

                } break;
                /* case HistoryElement_LAYER_DELETE: { */
                /* } break; */
                }
                // Joined entries go together with the one before them.
                redo_next = milton->canvas->redo_stack.count > 0
                            && peek(&milton->canvas->redo_stack)->type == HistoryElement_STROKE_ADD_JOINED;
            }
        }
    }

    const bool cel_changed = animation_sync_artwork(milton->canvas);
    if (cel_changed) {
        if (milton->selection) selection_prepare_history(milton);
        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
        milton->render_settings.do_full_redraw = true;
        stroke_history_only = false;
    }

    // If the current mode is Pen or Eraser, we show the hover. It can be unset under various conditions later.
    if ( current_mode_is_for_drawing(milton) ) {
        brush_outline_should_draw = true;
    }


    if ( gui_point_hovers(milton->gui, milton->platform->pointer) ) {
        brush_outline_should_draw = false;
    }

    if ( (input->flags & MiltonInputFlags_IMGUI_GRABBED_INPUT) ) {
        // Start drawing the preview if we just grabbed a slider.
        brush_outline_should_draw = false;

        if ( (milton->gui->flags & MiltonGuiFlags_SHOWING_PREVIEW) ) {
            auto preview_pos = milton->gui->preview_pos;
            mlt_assert(preview_pos.x >= 0);
            mlt_assert(preview_pos.y >= 0);
            i32 outline_shape = 0; f32 outline_aspect = 1.0f; f32 outline_angle = 0.0f;
            const SpeckleMap* bristles = get_outline_shape(milton, &outline_shape, &outline_aspect, &outline_angle);
            v4f color = {};
            color.rgb = milton->view->background_color;
            color.a = 1;
            if ( milton->current_mode == MiltonMode::PEN ) {
                color = to_premultiplied(hsv_to_rgb(milton->gui->picker.data.hsv),
                                         milton_get_brush_alpha(milton));
            }
            gpu_update_brush_outline(milton->renderer,
                                     preview_pos.x, preview_pos.y,
                                     milton_get_brush_radius(milton), BrushOutline_FILL, color,
                                     outline_shape, outline_aspect, outline_angle,
                                     get_outline_corner_radius(milton), bristles);
        }
    } else {
        gui_imgui_set_ungrabbed(milton->gui);
    }

    b32 sel_consumed = perspective_consumed ? false : selection_tick(milton, input);
    if ( selection_take_dirty(milton) ) {
        should_save = true;
    }

    // Mode tick
    if ( milton->working_stroke.num_points == 0 ) {
        milton->blur_repeat_due_ms = 0;
        milton->blur_repeat_count = 0;
        milton->working_stroke.flags &= ~(StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH | StrokeFlag_SPECTRAL_BLUR);
        if ( milton->current_mode == MiltonMode::BLUR ) {
            if ( milton->settings->blur_opacity_smoothing ) {
                milton->working_stroke.flags |= StrokeFlag_OPACITY_SMOOTH;
            } else {
                milton->working_stroke.flags |= StrokeFlag_BLUR;
                if ( milton->settings->blur_spectral_mixing ) {
                    milton->working_stroke.flags |= StrokeFlag_SPECTRAL_BLUR;
                }
            }
        }
        if ( milton->current_mode == MiltonMode::PEN && milton->settings->preserve_opacity ) {
            milton->working_stroke.flags |= StrokeFlag_PRESERVE_OPACITY;
        } else {
            milton->working_stroke.flags &= ~StrokeFlag_PRESERVE_OPACITY;
        }
    }
    if ( milton->current_mode == MiltonMode::ERASER && milton->settings->eraser_cut ) {
        milton->working_stroke.flags |= StrokeFlag_CUT;
    } else {
        milton->working_stroke.flags &= ~StrokeFlag_CUT;
    }
    if ( milton->working_stroke.num_points == 0 ) {
        // New strokes are clipped to the marching-ants area; cutting erasers act on geometry instead.
        milton->working_stroke.mask = (milton->working_stroke.flags & StrokeFlag_CUT) ? NULL : selection_region(milton);
    }
    if (milton->current_mode == MiltonMode::ERASER || milton->current_mode == MiltonMode::BLUR) {
        bool eraser = milton->current_mode == MiltonMode::ERASER;
        if ( eraser ) { milton->working_stroke.flags |= StrokeFlag_ERASER; }
        else { milton->working_stroke.flags &= ~StrokeFlag_ERASER; }
        if ( !milton->flags_in_eraser_mode && !milton->flags_in_blur_mode ) {
            milton->pen_pressure_opacity_stash = (milton->working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY) != 0;
        }
        milton->flags_in_eraser_mode = eraser;
        milton->flags_in_blur_mode = !eraser;
        if ( eraser ? milton->eraser_pressure_opacity : milton->blur_pressure_opacity ) {
            milton->working_stroke.flags |= StrokeFlag_PRESSURE_TO_OPACITY;
        } else {
            milton->working_stroke.flags &= ~StrokeFlag_PRESSURE_TO_OPACITY;
        }
    }
    else {
        milton->working_stroke.flags &= ~StrokeFlag_ERASER;
        if ( milton->flags_in_eraser_mode || milton->flags_in_blur_mode ) {
            if ( milton->pen_pressure_opacity_stash ) {
                milton->working_stroke.flags |= StrokeFlag_PRESSURE_TO_OPACITY;
            } else {
                milton->working_stroke.flags &= ~StrokeFlag_PRESSURE_TO_OPACITY;
            }
            milton->flags_in_eraser_mode = false;
            milton->flags_in_blur_mode = false;
        }
    }
    if ( current_mode_is_for_drawing(milton) ) {
        // Feathered edges are needed for any tool whose brush is softer than max hardness.
        if ( milton->brushes[milton_get_brush_enum(milton)].hardness < k_max_hardness ) {
            milton->working_stroke.flags |= StrokeFlag_DISTANCE_TO_OPACITY;
        } else {
            milton->working_stroke.flags &= ~StrokeFlag_DISTANCE_TO_OPACITY;
        }
    }
    // The Fill tool takes no canvas input, but its colour comes from the picker.
    const b32 fill_mode = milton->current_mode == MiltonMode::FILL;
    const bool liquefy_mode = milton->current_mode == MiltonMode::LIQUEFY;
    if ( (current_mode_is_for_drawing(milton) || fill_mode) && !drawing_blocked && !sel_consumed &&
        (input->input_count > 0 || end_stroke) ) {
        if (input->input_count && milton->canvas->animation) milton->canvas->animation->playing = false;
        if ( !is_user_drawing(milton) && !liquefy_active(milton)
             && gui_consume_input(milton->gui, input) ) {
            milton_update_brushes(milton);
            gpu_update_picker(milton->renderer, &milton->gui->picker);
        }
        else if ( liquefy_mode && !milton->gui->owns_user_input
                  && !(input->flags & (MiltonInputFlags_IMGUI_GRABBED_INPUT | MiltonInputFlags_UNDO | MiltonInputFlags_REDO))
                  && (liquefy_active(milton) || !gui_point_hovers(milton->gui, milton->platform->pointer))
                  && (input->mode_to_set == MiltonMode::MODE_COUNT || input->mode_to_set == MiltonMode::LIQUEFY) ) {
            liquefy_input(milton, input);
        }
        else if ( !fill_mode && !liquefy_mode && !milton->gui->owns_user_input
                  && (milton->canvas->working_layer->flags & LayerFlags_VISIBLE) ) {
            if ( milton->current_mode == MiltonMode::PRIMITIVE_LINE ) {
                milton_primitive_line_input(milton, input, end_stroke);
            }
            else if ( milton->current_mode == MiltonMode::PRIMITIVE_RECTANGLE ) {
                milton_primitive_rectangle_input(milton, input, end_stroke);
            }
            else if ( milton->current_mode == MiltonMode::PRIMITIVE_GRID ) {
                milton_primitive_grid_input(milton, input, end_stroke);
            }
            else if ( milton->current_mode != MiltonMode::DRAG_BRUSH_SIZE
                      && milton->current_mode != MiltonMode::DRAG_ZOOM )  {  // Input for eraser and pen
                Stroke* ws = &milton->working_stroke;
                auto prev_num_points = ws->num_points;
                milton_stroke_input(milton, input);
                if ( prev_num_points == 0 && ws->num_points > 0 ) {
                    // New stroke. Clear screen without blur.
                    milton->render_settings.do_full_redraw = true;
                }
            }
        }
    }

    if ( milton->current_mode == MiltonMode::EXPORTING ) {
        Exporter* exporter = &milton->gui->exporter;
        if ( !exporter->use_selection ) {
            exporter_input(exporter, input);
            i32 x = min(exporter->pivot.x, exporter->needle.x);
            i32 y = min(exporter->pivot.y, exporter->needle.y);
            i32 w = MLT_ABS(exporter->pivot.x - exporter->needle.x);
            i32 h = MLT_ABS(exporter->pivot.y - exporter->needle.y);

            float left = 2*((float)    x / (milton->view->screen_size.w))-1;
            float right = 2*((GLfloat)(x+w) / (milton->view->screen_size.w))-1;
            float top = -(2*((GLfloat)y     / (milton->view->screen_size.h))-1);
            float bottom = -(2*((GLfloat)(y+h) / (milton->view->screen_size.h))-1);

            imm_rect(milton->renderer, left, right, top, bottom, 2.0);
        }

        milton->gui->flags &= ~(MiltonGuiFlags_SHOWING_PREVIEW);
    }
    else if ( milton->current_mode == MiltonMode::EYEDROPPER ) {
        eyedropper_sample(milton);
        if( input->flags & MiltonInputFlags_CLICKUP ) {
            milton_update_brushes(milton);
            milton_leave_mode(milton);
        }
    }
    else if (milton->current_mode == MiltonMode::PEEK_OUT) {
        peek_out_tick(milton, input);
    }
    else if (milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE) {
        drag_brush_size_tick(milton, input);
    }
    else if (milton->current_mode == MiltonMode::DRAG_ZOOM) {
        drag_zoom_tick(milton, input);
        milton_update_brushes(milton);
    }
    else if (milton->current_mode == MiltonMode::TRANSFORM) {
        transform_tick(milton, input);
    }

    // Include the release packet, which may contain the last deformation.
    const bool liquefy_edit = liquefy_mode && liquefy_active(milton)
                              && !milton->settings->liquefy_fast_preview;
    if ( liquefy_mode && (end_stroke || drawing_blocked || sel_consumed
                          || !(milton->flags & MiltonStateFlags_RUNNING)) ) {
        should_save = liquefy_finish(milton) || should_save;
    }

    // ---- End stroke
    if ( end_stroke ) {
        if ( milton->gui->owns_user_input ) {
            gui_deactivate(milton->gui);
            brush_outline_should_draw = false;
        } else {
            if ( milton->working_stroke.num_points > 0 && (milton->working_stroke.flags & StrokeFlag_CUT) ) {
                selection_cut(milton, &milton->working_stroke);
                reset_working_stroke(milton);
                milton->render_settings.do_full_redraw = true;
            }
            else if ( milton->working_stroke.num_points > 0 ) {
                // We used the selected color to draw something. Push.
                if (  (milton->current_mode == MiltonMode::PEN ||
                       mode_is_for_primitives(milton->current_mode))
                     && gui_mark_color_used(milton->gui) ) {
                    // Tell the renderer to update the picker
                    gpu_update_picker(milton->renderer, &milton->gui->picker);
                }
                // Copy current stroke.
                Stroke new_stroke = {};
                CanvasState* canvas = milton->canvas;
                copy_stroke(&canvas->arena, milton->view, &milton->working_stroke, &new_stroke);
                {
                    new_stroke.layer_id = milton->view->working_layer_id;
                    new_stroke.bounding_rect = bounding_box_for_stroke(&new_stroke);

                    new_stroke.id = milton->canvas->stroke_id_count++;
                }

                mlt_assert(new_stroke.num_points > 0);
                mlt_assert(new_stroke.num_points <= STROKE_MAX_POINTS);
                bool created = animation_assign_stroke(milton,milton->canvas->working_layer,new_stroke);
                auto* stroke = layer::layer_push_stroke(milton->canvas->working_layer, new_stroke);

                // Invalidate working stroke render element

                HistoryElement h = { created || milton->blur_repeat_count > 0 ? HistoryElement_STROKE_ADD_JOINED
                                                                   : HistoryElement_STROKE_ADD,
                                     milton->canvas->working_layer->id };
                push(&milton->canvas->history, h);
                milton->blur_repeat_count = 0;

                reset_working_stroke(milton);

                clear_stroke_redo(milton);
                selection_auto_cleanup(milton, milton->canvas->working_layer);

                // Make sure we show blurred layers when finishing a stroke.
                milton->render_settings.do_full_redraw = true;
            }
        }
    }
    else if ( is_user_drawing(milton) ) {
        Rect previous_bounds = milton->working_stroke.bounding_rect;
        Rect new_bounds = bounding_box_for_stroke(&milton->working_stroke);

        new_bounds.left = min(new_bounds.left, previous_bounds.left);
        new_bounds.top = min(new_bounds.top, previous_bounds.top);
        new_bounds.right = max(new_bounds.right, previous_bounds.right);
        new_bounds.bottom = max(new_bounds.bottom, previous_bounds.bottom);

        milton->working_stroke.bounding_rect  = new_bounds;
        blur_continuous_tick(milton, SDL_GetTicks());
    }
    if ( (input->flags & MiltonInputFlags_END_STROKE)
         || (milton->platform && !milton->platform->is_pointer_down) ) {
        milton->flags &= ~MiltonStateFlags_STROKE_INPUT_ERROR;
    }

    MiltonMode current_mode = milton->current_mode;
    if ( input->mode_to_set == MiltonMode::PEN || input->mode_to_set == MiltonMode::ERASER
         || input->mode_to_set == MiltonMode::BLUR || input->mode_to_set == MiltonMode::FILL
         || input->mode_to_set == MiltonMode::MEMBRANE || input->mode_to_set == MiltonMode::LIQUEFY
         || mode_is_for_primitives(input->mode_to_set) ) {
        selection_disarm_lasso(milton);
    }
    if ( input->mode_to_set < MiltonMode::MODE_COUNT ) {
        if ( current_mode == input->mode_to_set ) {
            // Modes we can toggle
            MiltonMode toggleable_modes[] = {
                MiltonMode::EYEDROPPER,
                MiltonMode::PRIMITIVE_LINE,
                MiltonMode::PRIMITIVE_RECTANGLE,
                MiltonMode::PRIMITIVE_GRID,
            };

            for ( size_t i = 0; i < array_count(toggleable_modes); ++i ) {
                MiltonMode toggle = toggleable_modes[i];
                if ( current_mode == toggle ) {
                    if ( milton->n_mode_stack > 0 && milton->mode_stack[milton->n_mode_stack - 1] != toggle ) {
                        milton_leave_mode(milton);
                    }
                    else {
                        // This is not supposed to happen but if we get here we won't crash and burn.
                        milton_enter_mode(milton, MiltonMode::PEN);
                        milton_log("Warning: Unexpected code path: Toggling modes. Toggleable mode was set twice. Switching to pen.\n");
                    }
                }
            }
        }
        // Change the current mode if it's different from the mode to set
        else {
            if ( mode_is_for_drawing(input->mode_to_set) || input->mode_to_set == MiltonMode::FILL
                 || input->mode_to_set == MiltonMode::MEMBRANE ) {
                milton_update_brushes(milton);

                // There is no way of leaving a drawing mode to some previous
                // mode. Therefore, When entering a drawing mode we clear the
                // mode stack.
                while ( milton->n_mode_stack ) {
                    milton_leave_mode(milton);
                }
            }
            milton_enter_mode(milton, input->mode_to_set);
            if ( input->mode_to_set == MiltonMode::EYEDROPPER && (input->flags & MiltonInputFlags_CLICKUP) ) {
                eyedropper_sample(milton);
                milton_update_brushes(milton);
                milton_leave_mode(milton);
            }
        }
    }

    // Disable hover if panning.
    if ( (input->flags & MiltonInputFlags_PANNING) || pan_cursor_icon(milton) != GuiIcon_COUNT ) {
        brush_outline_should_draw = false;
    }
    if ( selection_cursor(milton) != 0 ) {
        brush_outline_should_draw = false;
    }
    if ( (SDL_GetModState() & SDL_KMOD_ALT) && current_mode_is_for_drawing(milton) && !selection_lasso_armed(milton)
         && milton->current_mode != MiltonMode::DRAG_BRUSH_SIZE && !milton->platform->is_right_button_down ) {
        brush_outline_should_draw = false;  // Alt primes the eyedropper
    }

    if ( !(milton->gui->flags & MiltonGuiFlags_SHOWING_PREVIEW) ) {
        float radius = -1;
        if (brush_outline_should_draw && current_mode_is_for_drawing(milton)) {
            radius = (float)milton_get_brush_radius(milton);
        }

        v2i brush_point = milton->platform->pointer;
        BrushOutlineEnum outline_fill = BrushOutline_NO_FILL;
        v4f outline_color = {};
        if ( milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE ) {
            MiltonDragBrush* drag = milton->drag_brush;
            brush_point = drag->outline_point;
            if ( drag->by_distance && drag->distance_engaged && radius > 0 ) {
                // SAI-style guide: a circle whose diameter spans the start point and the cursor,
                // filled with a preview of the brush at its new size.
                const v2i cursor = drag_brush_position(milton);
                brush_point = v2i{ (drag->outline_point.x + cursor.x) / 2, (drag->outline_point.y + cursor.y) / 2 };
                outline_fill = BrushOutline_FILL;
                outline_color.rgb = milton->view->background_color;
                outline_color.a = 1;
                if ( drag->brush_idx == BrushEnum_PEN ) {
                    outline_color = to_premultiplied(hsv_to_rgb(milton->gui->picker.data.hsv),
                                                     milton_get_brush_alpha(milton));
                }
                if ( ImGui::GetCurrentContext() ) {
                    const f32 dx = (f32)(cursor.x - drag->outline_point.x), dy = (f32)(cursor.y - drag->outline_point.y);
                    const ImVec2 a = ImVec2((f32)drag->outline_point.x, (f32)drag->outline_point.y);
                    const ImVec2 b = ImVec2((f32)cursor.x, (f32)cursor.y);
                    const ImVec2 mid = ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
                    const f32 thickness = max(1.0f, milton->gui->scale);
                    ImDrawList* dl = ImGui::GetForegroundDrawList();
                    dl->AddCircle(mid, 0.5f * sqrtf(dx*dx + dy*dy), IM_COL32(0, 0, 0, 150), 64, thickness + 2);
                    dl->AddCircle(mid, 0.5f * sqrtf(dx*dx + dy*dy), IM_COL32(255, 255, 255, 230), 64, thickness);
                    dl->AddLine(a, b, IM_COL32(255, 255, 255, 140), thickness);
                    dl->AddCircleFilled(a, 2.5f * thickness, IM_COL32(255, 255, 255, 230), 12);
                }
            }
        }

        i32 outline_shape = 0; f32 outline_aspect = 1.0f; f32 outline_angle = 0.0f;
        const SpeckleMap* bristles = get_outline_shape(milton, &outline_shape, &outline_aspect, &outline_angle);
        const f32 corner_radius = get_outline_corner_radius(milton);
#if MILTON_HARDWARE_BRUSH_CURSOR
        if ( milton->current_mode != MiltonMode::DRAG_BRUSH_SIZE && !bristles && corner_radius == 0 && radius > 0 && platform_update_brush_cursor(milton->platform, (i32)radius,
                                                       outline_shape, outline_aspect, outline_angle) ) {
            radius = -1;
        }
#endif
        gpu_update_brush_outline(milton->renderer,
                                brush_point.x, brush_point.y,
                                radius, outline_fill, outline_color,
                                outline_shape, outline_aspect, outline_angle,
                                corner_radius, bristles);
    }

    PROFILE_GRAPH_END(update);

    if ( !(milton->flags & MiltonStateFlags_RUNNING) ) {
        // Someone tried to kill milton from outside the update. Make sure we save.
        should_save = true;
        // Don't want to leave the system with the cursor hidden.
        platform_cursor_show();
    }

    b32 skip_write = false;
    bool paused_before_save = (milton->flags & MiltonStateFlags_AUTOSAVE_BLOCKED) != 0;
    if ( input->flags & MiltonInputFlags_SAVE_FILE ) {
        milton->flags &= ~MiltonStateFlags_AUTOSAVE_BLOCKED;
    }
    if ( (milton->flags & MiltonStateFlags_AUTOSAVE_BLOCKED) ) {
        if ( !(milton->flags & MiltonStateFlags_RUNNING) ) {
            if ( platform_dialog_yesno(loc(TXT_unsaved_operation), loc(TXT_dialog_save)) ) {
                milton->flags &= ~MiltonStateFlags_AUTOSAVE_BLOCKED;
            }
        }
        if ( (milton->flags & MiltonStateFlags_AUTOSAVE_BLOCKED) ) {
            skip_write = true;
#if MILTON_SAVE_ASYNC
            // Drop any save request queued before the irreversible edit.
            SDL_LockMutex(milton->save_mutex);
            if ( milton->save_flag == SaveEnum_SAVE_REQUESTED ) { milton->save_flag = SaveEnum_WAITING; }
            SDL_UnlockMutex(milton->save_mutex);
#endif
            // Quitting without saving still has to shut down cleanly.
            if ( !(milton->flags & MiltonStateFlags_RUNNING) ) { should_save = true; }
            else { should_save = false; }
        }
    }

    if ( should_save ) {
        if ( skip_write ) {
            // Autosave is paused. Do not touch the file.
        } else if ( (input->flags & MiltonInputFlags_SAVE_FILE)
                    || !(milton->flags & MiltonStateFlags_RUNNING) ) {
            // Explicit saves and exit must not depend on another frame tick.
            milton_save(milton);
            if (paused_before_save && (milton->flags & MiltonStateFlags_LAST_SAVE_FAILED))
                milton->flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
            if ( (milton->flags & MiltonStateFlags_RUNNING)
                 && (milton->flags & MiltonStateFlags_MOVE_FILE_FAILED) ) {
                platform_dialog(loc(TXT_dialog_could_not_replace_the_canvas_file_close_any), loc(TXT_dialog_save_failed));
            }
        } else {
#if MILTON_SAVE_ASYNC
            trigger_async_save(milton);
#else
            milton_save(milton);
#endif
        }
        // A failed exit save can lose a camera change even at the same stroke count.
        if (    !skip_write
             && !(milton->flags & MiltonStateFlags_RUNNING)
             && (milton->flags & MiltonStateFlags_LAST_SAVE_FAILED)
             && (milton->flags & MiltonStateFlags_MOVE_FILE_FAILED) ) {
            // TODO: Stop using MoveFileEx?
            //  Why does MoveFileEx fail? Ask someone who knows this stuff.
            // Wait a moment and try again. If this fails, prompt to save somewhere else.
            SDL_Delay(3000);
            milton_save(milton);

            if (    (milton->flags & MiltonStateFlags_LAST_SAVE_FAILED)
                 && (milton->flags & MiltonStateFlags_MOVE_FILE_FAILED) ) {
                char msg[1024];
                WallTime lst = milton->persist->last_save_time;
                snprintf(msg, 1024, loc(TXT_save_last),
                         lst.hours, lst.minutes, lst.seconds);
                b32 another = platform_dialog_yesno(msg, loc(TXT_dialog_try_another_file));
                if ( another ) {
                    // NOTE(possible refactor): There is similar code. Guipp.cpp save_milton_canvas
                    PATH_CHAR* name = platform_save_dialog(FileKind_MILTON_CANVAS);
                    if ( name ) {
                        milton_log("Saving to %s\n", name);
                        milton_set_canvas_file(milton, name);
                        milton_save(milton);
                        if ( (milton->flags & MiltonStateFlags_LAST_SAVE_FAILED) ) {
                            platform_dialog(loc(TXT_dialog_still_can_t_save_please_contact_us_for), loc(TXT_ui_info));
                        } else {
                            platform_dialog(loc(TXT_dialog_success), loc(TXT_ui_info));
                        }
                        b32 del = platform_delete_file_at_config(TO_PATH_STR("MiltonPersist.mlt"), DeleteErrorTolerance_OK_NOT_EXIST);
                        if ( del == false ) {
                            platform_dialog(loc(TXT_could_not_delete_default_canvas), loc(TXT_ui_info));
                        }
                    }
                }
            }
        }


        // About to quit.
        if ( !(milton->flags & MiltonStateFlags_RUNNING) ) {
            milton_kill_save_thread(milton);
            // Release resources
            milton_reset_canvas(milton);
            gpu_release_data(milton->renderer);

            debug_memory_dump_allocations();
        }
    }

    gpu_update_hud_picker(milton->renderer, milton->gui->hud_visible ? &milton->gui->hud : NULL);

    // Update render resources after loading
    if (milton->flags & MiltonStateFlags_JUST_SAVED) {
        milton_set_background_color(milton, milton->view->background_color);
        gpu_update_picker(milton->renderer, &milton->gui->picker);
        milton->flags &= ~MiltonStateFlags_JUST_SAVED;
    }

    i32 view_x = 0;
    i32 view_y = 0;
    i32 view_width = 0;
    i32 view_height = 0;

    ClipFlags clip_flags = ClipFlags_JUST_CLIP;

#if REDRAW_EVERY_FRAME
    milton->render_settings.do_full_redraw = true;
#endif

    b32 has_working_stroke = milton->working_stroke.num_points > 0;
    if ( brush_resize_active(milton, SDL_GetTicks()) ) {
        render_flags |= RenderBackendFlags_BRUSH_RESIZING;
        milton->platform->force_next_frame = true;
    }
    i64 render_scale = milton_render_scale(milton);
    bool transforming = canvas_transform_active(milton, input, render_scale);
    if ( transforming ) { render_flags |= RenderBackendFlags_CANVAS_TRANSFORMING; }
    bool selection_transforming = selection_is_dragging(milton);
    if ( selection_transforming ) { render_flags |= RenderBackendFlags_SELECTION_TRANSFORMING; }
    if ( liquefy_edit && !transforming && !selection_transforming
         && !(render_flags & RenderBackendFlags_HISTORY_CHANGED) ) {
        render_flags |= RenderBackendFlags_LIQUEFY_EDIT | RenderBackendFlags_LOCAL_STROKE_HISTORY;
        milton->render_settings.navigation_preview = false;
    }
    if ( milton->settings->liquefy_fast_preview && liquefy_active(milton) ) {
        const u64 refresh = liquefy_refresh_deadline(milton);
        const u64 now = SDL_GetTicks();
        if ( refresh && now >= refresh ) {
            render_flags |= RenderBackendFlags_LIQUEFY_SETTLE | RenderBackendFlags_LOCAL_STROKE_HISTORY;
        } else {
            render_flags |= RenderBackendFlags_LIQUEFY_DRAG;
            if ( refresh ) {
                i32& wake = milton->platform->wake_after_ms;
                const i32 wait = (i32)(refresh - now);
                if ( wake <= 0 || wait < wake ) wake = wait;
            }
        }
    }
    const bool playback_preview_frame = milton->flight_path->render_during_playback
                                      && milton->flight_path->preview_frame_pending;
    const bool rendered_playback = milton->flight_path->render_during_playback
                                 && (milton->flight_path->playing || playback_preview_frame);
    bool navigating = rendered_playback ? selection_transforming
                                        : transforming || selection_transforming;
    const bool onions_changed = gpu_begin_onions(milton);
    if (onions_changed) {
        render_flags |= RenderBackendFlags_HISTORY_CHANGED;
        stroke_history_only = false;
        milton->render_settings.do_full_redraw = true;
    }
    if ( render_flags & RenderBackendFlags_HISTORY_CHANGED ) {
        // Frame changes and geometry swaps keep the camera fixed. Request
        // the new artwork immediately instead of starting a navigation preview.
        if ( !navigating && !has_working_stroke && (cel_changed || onions_changed || geometry_history
             || (stroke_history_only && gpu_can_update_history_tiles(milton->renderer, milton->canvas, *milton->view))) ) {
            render_flags |= RenderBackendFlags_LOCAL_STROKE_HISTORY;
            milton->render_settings.navigation_preview = false;
        } else {
            navigating = true;
        }
    }
    const bool needs_navigation_preview = update_navigation_preview(
        &milton->render_settings, *milton->view, render_scale,
        navigating, has_working_stroke, SDL_GetTicks());
    // A moving selection changes the foreground only. Let the renderer
    // finish the stationary canvas even while the pointer keeps moving.
    if (gpu_prepare_selection(milton,selection_transforming && !has_working_stroke)) {
        milton->render_settings.navigation_preview = false;
        render_flags |= RenderBackendFlags_LOCAL_STROKE_HISTORY;
    } else if ( rendered_playback ) {
        milton->render_settings.navigation_preview = false;
        if ( playback_preview_frame ) { milton->render_settings.do_full_redraw = true; }
    } else if ( needs_navigation_preview ) {
        render_flags |= RenderBackendFlags_NAVIGATION_PREVIEW;
    }

    if (has_working_stroke) {
        b32 has_blur = (milton->working_stroke.flags
                        & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH)) != 0;

        Layer* layer = milton->canvas->root_layer;
        while (layer) {
            if (layer->flags & LayerFlags_VISIBLE) {
                for ( i64 i = 0; !has_blur && i < layer->strokes.count; ++i ) {
                    has_blur = (get(&layer->strokes, i)->flags
                                & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH)) != 0;
                }
                LayerEffect* e = layer->effects;
                while (e) {
                    if (e->enabled && e->type == LayerEffectType_BLUR) {
                        has_blur = true;
                        break;
                    }
                    e = e->next;
                }
            }
            if (has_blur) { break; }
            layer = layer->next;
        }

        if (has_blur) {
            milton->render_settings.do_full_redraw = true;
        }
    }

    static u64 scale_of_last_full_redraw = 0;
    static f32 angle_of_last_full_redraw = 0.0f;

    if (scale_of_last_full_redraw != milton_render_scale(milton) ||
        angle_of_last_full_redraw != milton->view->angle ) {
        // We want to draw everything when we're scaling up and down.
        milton->render_settings.do_full_redraw = true;
    }

    Rect dirty_bounds = {};
    if ( !milton->render_settings.do_full_redraw && has_working_stroke ) {
        b32 valid = try_canvas_to_raster_bounding_rect(milton->view, milton->working_stroke.bounding_rect,
                                                      &dirty_bounds)
                    && dirty_bounds.left >= INT32_MIN && dirty_bounds.top >= INT32_MIN
                    && dirty_bounds.right <= INT32_MAX && dirty_bounds.bottom <= INT32_MAX
                    && dirty_bounds.top >= (i64)milton->view->screen_size.h - INT32_MAX
                    && canvas_coordinate_difference(dirty_bounds.right, dirty_bounds.left) <= INT32_MAX
                    && canvas_coordinate_difference(dirty_bounds.bottom, dirty_bounds.top) <= INT32_MAX;
        if ( !valid ) {
            if ( !milton->render_settings.dirty_bounds_precision_limited ) {
                milton_log("Working stroke bounds exceed raster precision; using a full redraw.\n");
            }
            milton->render_settings.do_full_redraw = true;
        }
        milton->render_settings.dirty_bounds_precision_limited = !valid;
    } else if ( !has_working_stroke ) {
        milton->render_settings.dirty_bounds_precision_limited = false;
    }

    // Note: We flip the rectangles. GL is bottom-left by default.
    if ( milton->render_settings.do_full_redraw ) {
        view_width = milton->view->screen_size.w;
        view_height = milton->view->screen_size.h;
        // Only update GPU data if we are redrawing the full screen. This means
        // that the size of the screen will be used to determine if each stroke
        // should be freed from GPU memory.
        clip_flags = ClipFlags_UPDATE_GPU_DATA;
        scale_of_last_full_redraw = milton_render_scale(milton);
        angle_of_last_full_redraw = milton->view->angle;
    }
    else if (has_working_stroke) {
        view_x = (i32)dirty_bounds.left;
        view_y = (i32)dirty_bounds.top;
        view_width = (i32)(dirty_bounds.right - dirty_bounds.left);
        view_height = (i32)(dirty_bounds.bottom - dirty_bounds.top);
    }

    if (milton->render_settings.navigation_preview) milton->platform->force_next_frame = true;
    gpu_reset_render_flags(milton->renderer, render_flags);
    gpu_set_replay_options(milton->renderer, (u64)clamp(milton->settings->stroke_buffer_mb, 16, 512) * 1024 * 1024,
                           milton->settings->minimum_open_animation != 0);
    gpu_set_navigation_cache_budget(milton->renderer,
                                    (u64)clamp(milton->settings->navigation_cache_mb, 64, 2048) * 1024 * 1024);
    if (vulkan_presenter.renderer) {
        if ((milton->flags & MiltonStateFlags_RUNNING) && !render_portable_canvas(milton,render_scale))
            milton_die_gracefully(loc(TXT_vulkan_failure));
    } else {
        PROFILE_GRAPH_BEGIN(clipping);

        if ( milton->render_settings.navigation_preview ) {
            clip_flags = (ClipFlags)(clip_flags | ClipFlags_NAVIGATION_PREVIEW);
        }
        clip_flags = (ClipFlags)(clip_flags | ClipFlags_TILE_SCENE);
        gpu_set_cook_budget(milton->renderer, 0.008f);

        gpu_clip_strokes_and_update(&milton->root_arena, milton->renderer, milton->view, render_scale,
                                    milton->canvas->root_layer, &milton->working_stroke,
                                    view_x, view_y, view_width, view_height, clip_flags);
        gpu_set_cook_budget(milton->renderer, 0);
        PROFILE_GRAPH_END(clipping);

        gpu_render(milton->renderer, view_x, view_y, view_width, view_height);
    }
    gpu_end_onions(milton->renderer);
#if MILTON_SAVE_ASYNC
    // A save can precede the worker's first complete image of the new scene.
    // Refresh only that same view, never a subsequent pan or a paused edit.
    const u8* ready_pixels = nullptr;
    if ( milton->save_frame.pending && (milton->flags & MiltonStateFlags_RUNNING)
         && !(milton->flags & MiltonStateFlags_AUTOSAVE_BLOCKED)
         && !memcmp(&milton->save_frame.view, milton->view, sizeof(CanvasView))
         && gpu_preview_source(milton, &ready_pixels) ) {
        trigger_async_save(milton);
    }
    SDL_LockMutex(milton->save_mutex);
    SDL_SignalCondition(milton->save_cond);
    SDL_UnlockMutex(milton->save_mutex);
#endif
    milton->flight_path->preview_frame_pending = false;
    if ( gpu_tile_cache_pending(milton->renderer)
         || (milton->flight_path->render_during_playback && gpu_canvas_rendering(milton->renderer)) ) {
        milton->platform->force_next_frame = true;
    }

    ARENA_VALIDATE(&milton->root_arena);
}

static SDL_AtomicInt g_stroke_mask_serial;

StrokeMask*
stroke_mask_create(const v2l* points, i32 count)
{
    if ( !points || count < 3 ) { return NULL; }
    StrokeMask* mask = (StrokeMask*)calloc(1, sizeof(StrokeMask));
    v2l* copy = (v2l*)calloc((size_t)count, sizeof(v2l));
    if ( !mask || !copy ) { milton_die_gracefully(loc(TXT_fatal_selection_mask)); }
    memcpy(copy, points, (size_t)count * sizeof(v2l));
    mask->serial = (u64)SDL_AddAtomicInt(&g_stroke_mask_serial, 1) + 1;
    mask->shape = mask->serial;
    mask->depth = 1;
    mask->count = count;
    mask->points = copy;
    mask->bounds = rect_without_size();
    for ( i32 i = 0; i < count; ++i ) {
        mask->bounds.left = min(mask->bounds.left, copy[i].x);
        mask->bounds.right = max(mask->bounds.right, copy[i].x);
        mask->bounds.top = min(mask->bounds.top, copy[i].y);
        mask->bounds.bottom = max(mask->bounds.bottom, copy[i].y);
    }
    return mask;
}

StrokeMask*
stroke_mask_chain(const StrokeMask* shape, b32 inverted, StrokeMask* parent)
{
    if ( !shape || (parent && parent->depth >= STROKE_MASK_MAX_DEPTH) ) { return NULL; }
    StrokeMask* mask = stroke_mask_create(shape->points, shape->count);
    mask->shape = shape->shape;
    mask->inverted = inverted;
    mask->parent = parent;
    mask->depth = parent ? parent->depth + 1 : 1;
    return mask;
}

StrokeMask*
stroke_mask_copy(const StrokeMask* mask)
{
    if ( !mask ) { return NULL; }
    StrokeMask* copy = stroke_mask_create(mask->points, mask->count);
    copy->serial = mask->serial;
    copy->shape = mask->shape;
    copy->inverted = mask->inverted;
    copy->depth = mask->depth;
    copy->parent = stroke_mask_copy(mask->parent);
    copy->owns_parent = copy->parent != NULL;
    return copy;
}

void
stroke_mask_free(StrokeMask* mask)
{
    if ( mask ) {
        if ( mask->owns_parent ) { stroke_mask_free(mask->parent); }
        free(mask->points);
        free(mask);
    }
}
