// ---- Per-frame tick

b32
selection_tick(Milton* milton, MiltonInput const* input)
{
    Selection* s = milton->selection;
    PlatformState* platform = milton->platform;

    const bool membrane_mode = milton->current_mode == MiltonMode::MEMBRANE;
    const bool membrane_zooming = milton->current_mode == MiltonMode::DRAG_ZOOM && milton->n_mode_stack > 0
                                 && milton->mode_stack[milton->n_mode_stack - 1] == MiltonMode::MEMBRANE;
    if ( !membrane_mode && !membrane_zooming ) { membrane_cancel(s); }

    // Commands
    SelectionCommand cmd = s->pending;
    s->pending = SelCmd_NONE;
    if ( cmd != SelCmd_NONE && liquefy_active(milton) ) { liquefy_finish(milton); }
    switch ( cmd ) {
        case SelCmd_ARM_LASSO: {
            if ( milton->current_mode == MiltonMode::MEMBRANE ) { milton_leave_mode(milton); }
            if ( s->xform_mode ) {
                s->resume_lasso = false;
                sel_deselect(milton);
            }
            s->armed = true;
            s->state = SelState_IDLE;
        } break;
        case SelCmd_DELETE: {
            if ( !s->active ) { sel_pick_from_region(milton); }
            if ( s->active ) { sel_do_delete(milton); }
        } break;
        case SelCmd_INVERT: {
            if ( s->region ) {
                membrane_cancel(s);
                selection_prepare_history(milton);
                sel_invert_region(milton);
            }
        } break;
        case SelCmd_DESELECT: {
            // Clearing the area keeps the lasso tool active.
            sel_deselect(milton);
            StrokeMask* before = s->region;
            s->region = s->region_orig = NULL;
            sel_push_region_op(milton, before);
            s->state = SelState_IDLE;
            s->dirty = true;
        } break;
        case SelCmd_TRANSFORM: {
            if ( s->xform_mode ) {
                sel_deselect(milton);
            } else if ( s->region ) {
                sel_enter_transform(milton);
            }
        } break;
        case SelCmd_COMMIT: {
            if ( s->xform_mode ) { sel_deselect(milton); }
        } break;
        case SelCmd_CLEANUP: {
            sel_deselect(milton);
            sel_cleanup_layer(milton, milton->canvas->working_layer);
        } break;
        case SelCmd_FILL: {
            sel_fill(milton);
        } break;
        case SelCmd_CANCEL: {
            membrane_cancel(s);
            if ( s->xform_mode ) {
                sel_cancel_xform(milton);
                sel_free_items(milton);
            } else {
                s->armed = false;
            }
            s->state = SelState_IDLE;
        } break;
        case SelCmd_MEMBRANE_GROW:
        case SelCmd_MEMBRANE_SHRINK: {
            membrane_cancel(s);
            membrane_adjust_region(milton, cmd == SelCmd_MEMBRANE_GROW);
        } break;
        default: break;
    }

    if ( s->active && !sel_layer(milton) ) {
        sel_free_items(milton);
        s->state = SelState_IDLE;
    }

    SelState state_before = s->state;

    b32 down = platform->is_pointer_down;
    b32 pressed = down && !s->prev_down;
    b32 released = !down || (input->flags & MiltonInputFlags_END_STROKE);
    s->prev_down = down;
    if ( membrane_zooming && (s->membrane_gesture || s->membrane_pending) ) {
        if ( s->membrane_gesture && released ) { membrane_cancel(s); }
        return true;
    }
    if ( s->input_rejected ) {
        if ( released ) { s->input_rejected = false; }
        return true;
    }

    v2l cur = VEC2L(platform->pointer);
    if ( input->input_count > 0 ) {
        cur = input->points[input->input_count - 1];
    }

    b32 blocked =    (input->flags & (MiltonInputFlags_PANNING | MiltonInputFlags_IMGUI_GRABBED_INPUT))
                  || platform->is_space_down
                  || platform->is_panning
                  || milton->gui->owns_user_input
                  || gui_point_hovers(milton->gui, platform->pointer)
                  || milton->current_mode == MiltonMode::DRAG_ZOOM
                  || milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE
                  || milton->current_mode == MiltonMode::TRANSFORM
                  || milton->current_mode == MiltonMode::EYEDROPPER
                  || milton->current_mode == MiltonMode::EXPORTING
                  || milton->current_mode == MiltonMode::PEEK_OUT;

    if ( membrane_mode && milton->current_mode == MiltonMode::MEMBRANE && !s->xform_mode ) {
        return membrane_tick(milton, input, blocked || platform->is_middle_button_down, released);
    }

    // Ctrl+drag on an area starts a Ctrl+T transform and drags its gizmo right away.
    SDL_Keymod press_mods = SDL_GetModState();
    b32 ctrl_transform = !s->xform_mode && !s->active && s->region
                         && (press_mods & SDL_KMOD_CTRL) && !(press_mods & SDL_KMOD_ALT);

    b32 rejected = false;
    switch ( s->state ) {
        case SelState_IDLE: {
            if ( pressed && !blocked && ctrl_transform ) {
                v2l c;
                if ( !sel_input_coordinates_valid(milton, input, cur, false, &c) ) {
                    sel_reject_input(milton, released);
                    rejected = true;
                    break;
                }
                sel_enter_transform(milton);
                if ( !s->xform_mode ) {
                    // Nothing to transform: swallow the drag instead of painting.
                    s->input_rejected = !released;
                    rejected = true;
                    break;
                }
                if ( !sel_input_coordinates_valid(milton, input, cur, true, &c)
                     || !sel_begin_drag(milton, cur, c) ) {
                    sel_reject_input(milton, released);
                    rejected = true;
                    break;
                }
                s->state = SelState_XFORM_DRAG;
            }
            else if ( pressed && !blocked && (s->armed || s->active)
                      && !(s->armed && platform->is_middle_button_down) ) {
                v2l c;
                if ( !sel_input_coordinates_valid(milton, input, cur, false, &c)
                     || (!s->armed
                         && (s->xform_mode || !sel_distant_point_definitely_outside(s, c))
                         && !sel_input_coordinates_valid(milton, input, cur, true, &c)) ) {
                    sel_reject_input(milton, released);
                    rejected = true;
                    break;
                }
                if ( s->armed ) {
                    // Shift adds to the area and Alt removes from it; a plain drag replaces it.
                    SDL_Keymod mods = SDL_GetModState();
                    s->lasso_op = (mods & SDL_KMOD_SHIFT) ? SelLasso_ADD
                                  : (mods & SDL_KMOD_ALT) ? SelLasso_SUBTRACT : SelLasso_REPLACE;
                    reset(&s->lasso);
                    push(&s->lasso, c);
                    s->last_lasso_raster = v2f{(f32)cur.x, (f32)cur.y};
                    clear_smooth_filter(&s->lasso_filter, cur);
                    if ( milton->flags & MiltonStateFlags_BRUSH_SMOOTHING ) {
                        smooth_filter(&s->lasso_filter, cur, milton->settings->position_smoothing);
                    }
                    s->state = SelState_LASSO;
                }
                else if ( s->active && s->xform_mode ) {
                    if ( !sel_begin_drag(milton, cur, c) ) {
                        sel_reject_input(milton, released);
                        rejected = true;
                        break;
                    }
                    s->state = SelState_XFORM_DRAG;
                }
                else if ( s->active && sel_canvas_point_in_box(milton, c) ) {
                    if ( !sel_begin_drag(milton, cur, c) ) {
                        sel_reject_input(milton, released);
                        rejected = true;
                        break;
                    }
                    s->drag_kind = SelDrag_TRANSLATE;
                    s->state = SelState_MOVE;
                }
            }
        } break;
        case SelState_LASSO: {
            v2l checked;
            if ( input->input_count > 0
                 && !sel_input_coordinates_valid(milton, input, cur, false, &checked) ) {
                sel_reject_input(milton, released);
                rejected = true;
                break;
            }
            const bool smoothing = (milton->flags & MiltonStateFlags_BRUSH_SMOOTHING)
                                   && milton->settings->position_smoothing < 1.0f;
            for ( i32 i = 0; i < input->input_count; ++i ) {
                v2l raw = input->points[i];
                v2f p = smoothing
                        ? smooth_filter(&s->lasso_filter, raw, milton->settings->position_smoothing)
                        : v2f{(f32)raw.x, (f32)raw.y};
                f32 dx = p.x - s->last_lasso_raster.x;
                f32 dy = p.y - s->last_lasso_raster.y;
                if ( dx*dx + dy*dy >= 9 ) {
                    v2l point;
                    if ( smoothing ? !try_raster_to_canvas_f(milton->view, p, &point)
                         : !try_raster_to_canvas_with_scale(milton->view, raw, milton->view->scale, &point) ) {
                        sel_reject_input(milton, released);
                        rejected = true;
                        break;
                    }
                    push(&s->lasso, point);
                    s->last_lasso_raster = p;
                }
            }
            if ( rejected ) { break; }
            // A quiet frame, UI capture or another button ending a stroke
            // does not lift the pen or release the primary mouse button.
            if ( input->flags & (MiltonInputFlags_PRIMARY_RELEASE | MiltonInputFlags_FOCUS_LOST) ) {
                if ( input->flags & MiltonInputFlags_PRIMARY_RELEASE ) {
                    sel_set_region_from_lasso(milton, s->lasso_op);
                }
                reset(&s->lasso);
                s->state = SelState_IDLE;
            }
        } break;
        case SelState_MOVE:
        case SelState_XFORM_DRAG: {
            if ( input->input_count > 0 || released ) {
                v2l checked;
                if ( !sel_input_coordinates_valid(milton, input, cur, true, &checked)
                     || !sel_update_drag(milton, cur) ) {
                    sel_reject_input(milton, released);
                    rejected = true;
                    break;
                }
            }
            if ( released ) {
                if ( s->state == SelState_MOVE ) { sel_commit_xform(milton); }
                s->state = SelState_IDLE;
            }
        } break;
    }

    return rejected || state_before != SelState_IDLE || s->state != SelState_IDLE;
}

// ---- Overlay

enum SelOverlayClip
{
    SelOverlay_VISIBLE,
    SelOverlay_OUTSIDE,
    SelOverlay_UNREPRESENTABLE,
};

static b32
sel_overlay_project(CanvasView* view, double dx, double dy, b32 truncate, SelOverlayPoint* point)
{
    if ( view->scale <= 0 || view->scale > INT32_MAX ) { return false; }
    double limit = min((double)CANVAS_LOCAL_TRANSFORM_LIMIT, (double)view->scale * (double)((i64)1 << 37));
    if ( !(fabs(dx) <= limit && fabs(dy) <= limit) ) { return false; }
    double cs = cos(-(double)view->angle), sn = sin(-(double)view->angle);
    double x = (dx * cs - dy * sn) / view->scale;
    double y = (dy * cs + dx * sn) / view->scale;
    if ( truncate ) { x = trunc(x); y = trunc(y); }
    if ( view->flipped ) { x = -x; }
    x += view->zoom_center.x;
    y += view->zoom_center.y;
    if ( !(fabs(x) <= (double)((i64)1 << 38) && fabs(y) <= (double)((i64)1 << 38)) ) {
        return false;
    }
    *point = {x, y};
    return true;
}

static b32
sel_overlay_project_canvas(CanvasView* view, v2l canvas, SelOverlayPoint* point, b32 truncate = true)
{
    return sel_overlay_project(view, canvas_coordinate_difference(canvas.x, view->pan_center.x),
                               canvas_coordinate_difference(canvas.y, view->pan_center.y), truncate, point);
}

static b32
sel_overlay_project_local(CanvasView* view, Selection* selection, double x, double y, SelOverlayPoint* point)
{
    double ox = canvas_coordinate_difference(selection->origin.x, view->pan_center.x);
    double oy = canvas_coordinate_difference(selection->origin.y, view->pan_center.y);
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    if ( !(fabs(ox) <= limit && fabs(oy) <= limit && fabs(x) <= limit && fabs(y) <= limit) ) {
        return false;
    }
    return sel_overlay_project(view, ox + floor(x + 0.5), oy + floor(y + 0.5), false, point);
}

static SelOverlayClip
sel_overlay_clip(CanvasView* view, SelOverlayPoint a, SelOverlayPoint b, double margin,
                 ImVec2* out_a, ImVec2* out_b)
{
    if ( view->screen_size.x <= 0 || view->screen_size.y <= 0
         || !(margin >= 0.0 && margin <= 100000.0) ) { return SelOverlay_UNREPRESENTABLE; }
    double t0 = 0, t1 = 1;
    double dx = b.x - a.x, dy = b.y - a.y;
    auto clip_axis = [&](double start, double delta, double lo, double hi) {
        if ( delta == 0 ) { return start >= lo && start <= hi; }
        double tmin = (lo - start) / delta, tmax = (hi - start) / delta;
        if ( tmin > tmax ) { double tmp = tmin; tmin = tmax; tmax = tmp; }
        t0 = max(t0, tmin);
        t1 = min(t1, tmax);
        return t0 <= t1;
    };
    if ( !clip_axis(a.x, dx, -margin, view->screen_size.x + margin)
         || !clip_axis(a.y, dy, -margin, view->screen_size.y + margin) ) {
        return SelOverlay_OUTSIDE;
    }
    *out_a = {(f32)(a.x + t0 * dx), (f32)(a.y + t0 * dy)};
    *out_b = {(f32)(a.x + t1 * dx), (f32)(a.y + t1 * dy)};
    return SelOverlay_VISIBLE;
}

static SelOverlayClip
sel_overlay_clip_canvas(CanvasView* view, v2l a, v2l b, double margin, ImVec2* out_a, ImVec2* out_b,
                        b32 truncate = true)
{
    SelOverlayPoint p, q;
    if ( !sel_overlay_project_canvas(view, a, &p, truncate) || !sel_overlay_project_canvas(view, b, &q, truncate) ) {
        return SelOverlay_UNREPRESENTABLE;
    }
    return sel_overlay_clip(view, p, q, margin, out_a, out_b);
}

static void
sel_overlay_set_limited(Milton* milton, b32 limited)
{
    Selection* s = milton->selection;
    if ( s->overlay_precision_limited != limited ) {
        if ( limited ) { milton_log("Selection overlay partially omitted: precision limit exceeded.\n"); }
        if ( milton->platform ) { milton->platform->force_next_frame = true; }
        s->overlay_precision_limited = limited;
    }
}

static void
sel_overlay_path(ImDrawList* dl, CanvasView* view, const v2l* points, i64 count, i64 stride,
                 b32 closed, ImU32 color, f32 width, ImU32 under_color, f32 under_width,
                 f32 single_radius, b32* limited)
{
    if ( count <= 0 ) { return; }
    static ImVec2* pts = NULL;
    static i64 capacity = 0;
    i64 sampled = 1 + (count - 1) / stride;
    if ( capacity < sampled ) {
        free(pts);
        pts = (ImVec2*)malloc(sizeof(ImVec2) * (size_t)sampled);
        if ( !pts ) { milton_die_gracefully(loc(TXT_fatal_selection_points)); }
        capacity = sampled;
    }
    b32 normal = true;
    const double safe_raster = 32768.0 + max(view->screen_size.x, view->screen_size.y);
    i64 n = 0;
    for ( i64 i = 0; i < count; i += stride ) {
        SelOverlayPoint p;
        if ( !sel_overlay_project_canvas(view, points[i], &p)
             || !(fabs(p.x) <= safe_raster && fabs(p.y) <= safe_raster) ) {
            normal = false;
            break;
        }
        pts[n++] = {(f32)p.x, (f32)p.y};
    }
    if ( normal ) {
        if ( n == 1 && single_radius > 0 ) {
            dl->AddCircle(pts[0], single_radius, color, 12, width);
        } else if ( n > 1 ) {
            if ( under_width > 0 ) { dl->AddPolyline(pts, (int)n, under_color, under_width, closed ? ImDrawFlags_Closed : ImDrawFlags_None); }
            dl->AddPolyline(pts, (int)n, color, width, closed ? ImDrawFlags_Closed : ImDrawFlags_None);
        }
        return;
    }
    if ( sampled == 1 ) {
        SelOverlayPoint p;
        if ( !sel_overlay_project_canvas(view, points[0], &p) ) { *limited = true; }
        return;
    }
    i64 segments = sampled - 1 + (closed ? 1 : 0);
    for ( i64 i = 0; i < segments; ++i ) {
        i64 a = i * stride, b = i + 1 == sampled ? 0 : (i + 1) * stride;
        ImVec2 p, q;
        SelOverlayClip result = sel_overlay_clip_canvas(view, points[a], points[b],
                                                       max(width, under_width) * 2.0 + 8.0, &p, &q);
        if ( result == SelOverlay_UNREPRESENTABLE ) { *limited = true; }
        else if ( result == SelOverlay_VISIBLE ) {
            if ( under_width > 0 ) { dl->AddLine(p, q, under_color, under_width); }
            dl->AddLine(p, q, color, width);
        }
    }
}

// Highlights only the part of a stroke's centerline that its clip chain lets through.
static void
sel_overlay_masked_path(ImDrawList* dl, CanvasView* view, Stroke* st, i64 stride,
                        ImU32 color, f32 width, b32* limited)
{
    i64 count = st->num_points;
    if ( count <= 0 ) { return; }
    auto lerp = [](v2l a, v2l b, double t) {
        return v2l{ a.x + (i64)floor(canvas_coordinate_difference(b.x, a.x) * t + 0.5),
                    a.y + (i64)floor(canvas_coordinate_difference(b.y, a.y) * t + 0.5) };
    };
    auto draw = [&](v2l a, v2l b) {
        ImVec2 p, q;
        SelOverlayClip result = sel_overlay_clip_canvas(view, a, b, width * 2.0 + 8.0, &p, &q);
        if ( result == SelOverlay_UNREPRESENTABLE ) { *limited = true; }
        else if ( result == SelOverlay_VISIBLE ) { dl->AddLine(p, q, color, width); }
    };
    v2l prev = st->points[0];
    b32 prev_in = sel_mask_contains(st->mask, prev);
    if ( count == 1 ) {
        SelOverlayPoint p;
        if ( prev_in && sel_overlay_project_canvas(view, prev, &p) ) {
            dl->AddCircle({(f32)p.x, (f32)p.y}, width * 8.0f / 3.0f, color, 12, width);
        }
        return;
    }
    for ( i64 i = stride; ; i += stride ) {
        if ( i >= count ) { i = count - 1; }
        v2l cur = st->points[i];
        b32 cur_in = sel_mask_contains(st->mask, cur);
        if ( prev_in && cur_in ) {
            draw(prev, cur);
        } else if ( prev_in != cur_in ) {
            // Find the crossing by bisection and draw the inside part.
            double lo = 0, hi = 1;
            for ( int step = 0; step < 16; ++step ) {
                double mid = (lo + hi) * 0.5;
                if ( sel_mask_contains(st->mask, lerp(prev, cur, mid)) == prev_in ) { lo = mid; } else { hi = mid; }
            }
            if ( prev_in ) { draw(prev, lerp(prev, cur, lo)); } else { draw(lerp(prev, cur, hi), cur); }
        }
        prev = cur;
        prev_in = cur_in;
        if ( i == count - 1 ) { break; }
    }
}

// Marching ants: a dark outline with light dashes that crawl along it over time.
static void
sel_overlay_ants(ImDrawList* dl, CanvasView* view, StrokeMask* mask, const u8* bridges, f32 ui, b32* limited)
{
    const ImDrawListFlags old_flags = dl->Flags;
    dl->Flags |= ImDrawListFlags_AntiAliasedLines;
    const f32 dash = 4.0f * ui;
    const f32 period = 2.0f * dash;
    const f32 width = max(1.0f, ui);
    f32 phase = fmodf((f32)(SDL_GetTicks() / 80) * ui, period);
    i64 stride = max((i64)1, (i64)mask->count / 4000);
    f32 travelled = 0;
    auto segment = [&](i64 i, i64 j) {
        ImVec2 p, q;
        SelOverlayClip clip = sel_overlay_clip_canvas(view, mask->points[i], mask->points[j], width + 2.0, &p, &q, false);
        if ( clip == SelOverlay_UNREPRESENTABLE ) { *limited = true; return; }
        if ( clip != SelOverlay_VISIBLE ) { return; }
        dl->AddLine(p, q, IM_COL32(0, 0, 0, 255), width);
        f32 dx = q.x - p.x, dy = q.y - p.y;
        f32 len = sqrtf(dx * dx + dy * dy);
        if ( !(len > 0.0f) ) { return; }
        for ( f32 t = 0; t < len; ) {
            f32 pos = fmodf(travelled + t + phase, period);
            f32 end = min(len, t + (pos < dash ? dash - pos : period - pos));
            if ( pos < dash ) {
                dl->AddLine(ImVec2(p.x + dx * t / len, p.y + dy * t / len),
                            ImVec2(p.x + dx * end / len, p.y + dy * end / len),
                            IM_COL32(255, 255, 255, 255), width);
            }
            t = max(end, t + 0.01f);
        }
        travelled = fmodf(travelled + len, period);
    };
    // Thin long outlines by joining up to stride edges, but never across a bridge between outlines.
    i64 start = 0;
    for ( i64 e = 0; e < mask->count; ++e ) {
        if ( bridges && bridges[e] ) {
            if ( e > start ) { segment(start, e); }
            start = e + 1;
        } else if ( e + 1 - start >= stride || e + 1 == mask->count ) {
            segment(start, (e + 1) % mask->count);
            start = e + 1;
        }
    }
    dl->Flags = old_flags;
}

void
selection_draw_overlay(Milton* milton)
{
    Selection* s = milton->selection;
    CanvasView* view = milton->view;
    f32 ui = milton->gui->scale;
    ImDrawList* dl = ImGui::GetForegroundDrawList();

    const ImU32 dark = IM_COL32(0, 0, 0, 220);
    const ImU32 light = IM_COL32(255, 255, 255, 230);
    const ImU32 accent = IM_COL32(0, 190, 255, 255);
    b32 overlay_limited = false;

    {
        Stroke* ws = &milton->working_stroke;
        if ( (ws->flags & StrokeFlag_CUT) && ws->num_points > 0 ) {
            double width = view->scale > 0 ? 2.0 * ws->brush.radius / view->scale : -1;
            i32 step = ws->num_points > 1500 ? ws->num_points / 1500 : 1;
            const ImU32 cc = IM_COL32(255, 80, 80, 110);
            if ( !(width >= 0 && width <= 100000.0) ) {
                overlay_limited = true;
            } else {
                SelOverlayPoint first = {};
                bool first_valid = sel_overlay_project_canvas(view, ws->points[0], &first);
                if ( !first_valid ) { overlay_limited = true; }
                if ( ws->num_points == 1 && first_valid
                     && first.x >= -width && first.x <= view->screen_size.x + width
                     && first.y >= -width && first.y <= view->screen_size.y + width ) {
                    dl->AddCircleFilled({(f32)first.x, (f32)first.y}, (f32)(width * 0.5), cc, 32);
                }
                SelOverlayPoint previous = first;
                b32 previous_valid = first_valid;
                for ( i32 i = 1; i < ws->num_points; i += step ) {
                    SelOverlayPoint current;
                    b32 current_valid = sel_overlay_project_canvas(view, ws->points[i], &current);
                    ImVec2 p, q;
                    SelOverlayClip result = previous_valid && current_valid
                                            ? sel_overlay_clip(view, previous, current, width * 0.5 + 8.0, &p, &q)
                                            : SelOverlay_UNREPRESENTABLE;
                    if ( result == SelOverlay_UNREPRESENTABLE ) { overlay_limited = true; }
                    else if ( result == SelOverlay_VISIBLE ) { dl->AddLine(p, q, cc, (f32)width); }
                    if ( !current_valid ) {
                        overlay_limited = true;
                    } else if ( current.x >= -width && current.x <= view->screen_size.x + width
                                && current.y >= -width && current.y <= view->screen_size.y + width ) {
                        dl->AddCircleFilled({(f32)current.x, (f32)current.y}, (f32)(width * 0.5), cc, 16);
                    }
                    if ( current_valid ) { previous = current; }
                    previous_valid = current_valid;
                }
            }
        }
        if ( s->toast_until && (i32)(s->toast_until - SDL_GetTicks()) > 0 ) {
            char msg[256];
            if ( s->toast_n == -12 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_membrane_wait));
            } else if ( s->toast_n == -11 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_membrane_limit));
            } else if ( s->toast_n == -10 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_fill_hidden));
            } else if ( s->toast_n == -9 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_fill_empty));
            } else if ( s->toast_n == -8 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_fill_limit));
            } else if ( s->toast_n == -7 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_empty_strokes));
            } else if ( s->toast_n == -6 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_selection_limit));
            } else if ( s->toast_n == -5 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_navigation_limit));
            } else if ( s->toast_n == -4 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_invalid_grid));
            } else if ( s->toast_n == -3 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_stroke_limit));
            } else if ( s->toast_n == -2 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_lasso_limit));
            } else if ( s->toast_n < 0 ) {
                snprintf(msg, sizeof(msg), "%s", loc(TXT_transform_limit));
            } else {
                snprintf(msg, sizeof(msg), s->toast_n ? loc(TXT_removed_strokes) : loc(TXT_none_removed), s->toast_n);
            }
            ImVec2 ts = ImGui::CalcTextSize(msg);
            dl->AddText(ImVec2((ImGui::GetIO().DisplaySize.x - ts.x) * 0.5f, ui * 8 + ((milton->flags & MiltonStateFlags_AUTOSAVE_BLOCKED) ? ui * 48 : 0.0f)), light, msg);
            if ( milton->platform ) { milton->platform->force_next_frame = true; }
        }
        if ( s->overlay_precision_limited ) {
            const char* msg = "Selection overlay limited: precision";
            ImVec2 ts = ImGui::CalcTextSize(msg);
            dl->AddText(ImVec2((ImGui::GetIO().DisplaySize.x - ts.x) * 0.5f, ui * 68), light, msg);
        }
    }

    if ( milton->flags & MiltonStateFlags_AUTOSAVE_BLOCKED ) {
        const char* msg = loc(TXT_autosave_paused);
        ImVec2 ts = ImGui::CalcTextSize(msg);
        ImVec2 ds = ImGui::GetIO().DisplaySize;
        f32 top = (milton->gui->menu_visible ? ImGui::GetFrameHeight() : 0.0f) + ui * 6;
        ImVec2 p0 = ImVec2((ds.x - ts.x) * 0.5f - ui * 12, top);
        ImVec2 p1 = ImVec2(p0.x + ts.x + ui * 24, top + ts.y + ui * 10);
        dl->AddRectFilled(p0, p1, IM_COL32(220, 20, 20, 245), ui * 4);
        dl->AddText(ImVec2(p0.x + ui * 12, p0.y + ui * 5), IM_COL32(255, 255, 255, 255), msg);
    }

    if ( s->region && (s->state != SelState_LASSO || s->lasso_op != SelLasso_REPLACE) ) {
        sel_overlay_ants(dl, view, s->region, sel_region_bridges(s, s->region), ui, &overlay_limited);
        if ( milton->platform ) { milton->platform->wake_after_ms = 80; }
    }

    if ( s->state == SelState_LASSO && s->lasso.count > 1 ) {
        // Long lassos are thinned for display only; the selection test still uses every point.
        i64 stride = max((i64)1, s->lasso.count / 2000);
        sel_overlay_path(dl, view, s->lasso.data, s->lasso.count, stride, true,
                         accent, ui * 1.5f, dark, ui * 3, 0, &overlay_limited);
    }

    if ( !s->active || s->state == SelState_LASSO ) {
        sel_overlay_set_limited(milton, overlay_limited);
        return;
    }
    Layer* l = sel_layer(milton);
    if ( !l ) {
        sel_overlay_set_limited(milton, overlay_limited);
        return;
    }

    // Highlight the selected strokes.
    {
        // Keep the total drawn vertex count bounded however large the selection is.
        i64 total_points = 0;
        for ( i32 i = 0; i < s->n; ++i ) {
            Stroke* st = get(&l->strokes, s->items[i].index);
            Stroke preview=*st;
            if (s->pending_cut.n && !s->cut_applied) { preview.mask=s->items[i].orig_mask; st=&preview; }
            // Clipped highlights test every sampled point against the mask polygons.
            i64 edges = 0;
            for ( StrokeMask* level = st->mask; level; level = level->parent ) { edges += level->count; }
            total_points += st->num_points * max((i64)1, edges / 16);
        }
        const i64 budget = 60000;
        i32 min_stride = (i32)max((i64)1, total_points / budget);
        for ( i32 i = 0; i < s->n; ++i ) {
            Stroke* st = get(&l->strokes, s->items[i].index);
            Stroke preview=*st;
            if (s->pending_cut.n && !s->cut_applied) { preview.mask=s->items[i].orig_mask; st=&preview; }
            i32 stride = max(min_stride, max(1, st->num_points / 1500));
            if ( st->mask ) {
                sel_overlay_masked_path(dl, view, st, stride, accent, ui * 1.5f, &overlay_limited);
                continue;
            }
            sel_overlay_path(dl, view, st->points, st->num_points, stride, false,
                             accent, ui * 1.5f, 0, 0, ui * 4, &overlay_limited);
        }
    }

    // Bounding box
    SelOverlayPoint corners[4];
    b32 corner_valid[4];
    b32 normal_box = true;
    const double safe_raster = 32768.0 + max(view->screen_size.x, view->screen_size.y);
    const double cu[4][2] = { {-1,-1}, {1,-1}, {1,1}, {-1,1} };
    for ( i32 i = 0; i < 4; ++i ) {
        double wx, wy;
        box_to_canvas(s, cu[i][0], cu[i][1], &wx, &wy);
        corner_valid[i] = sel_overlay_project_local(view, s, wx, wy, &corners[i]);
        if ( !corner_valid[i] ) { overlay_limited = true; normal_box = false; }
        else if ( fabs(corners[i].x) > safe_raster || fabs(corners[i].y) > safe_raster ) {
            normal_box = false;
        }
    }
    if ( normal_box ) {
        ImVec2 box[4];
        for ( i32 i = 0; i < 4; ++i ) { box[i] = {(f32)corners[i].x, (f32)corners[i].y}; }
        dl->AddPolyline(box, 4, dark, ui * 3, ImDrawFlags_Closed);
        dl->AddPolyline(box, 4, light, ui * 1.5f, ImDrawFlags_Closed);
    } else {
        for ( i32 i = 0; i < 4; ++i ) {
            i32 j = (i + 1) % 4;
            if ( !corner_valid[i] || !corner_valid[j] ) { continue; }
            ImVec2 p, q;
            SelOverlayClip result = sel_overlay_clip(view, corners[i], corners[j], ui * 6 + 8, &p, &q);
            if ( result == SelOverlay_UNREPRESENTABLE ) { overlay_limited = true; }
            else if ( result == SelOverlay_VISIBLE ) {
                dl->AddLine(p, q, dark, ui * 3);
                dl->AddLine(p, q, light, ui * 1.5f);
            }
        }
    }

    if ( s->xform_mode ) {
        f32 hs = ui * 5;
        for ( i32 h = 0; h < 8; ++h ) {
            double wx, wy;
            box_to_canvas(s, k_handle_u[h][0], k_handle_u[h][1], &wx, &wy);
            SelOverlayPoint point;
            if ( !sel_overlay_project_local(view, s, wx, wy, &point) ) {
                overlay_limited = true;
                continue;
            }
            if ( point.x < -hs || point.x > view->screen_size.x + hs
                 || point.y < -hs || point.y > view->screen_size.y + hs ) { continue; }
            ImVec2 c = {(f32)point.x, (f32)point.y};
            dl->AddRectFilled(ImVec2(c.x - hs, c.y - hs), ImVec2(c.x + hs, c.y + hs), light);
            dl->AddRect(ImVec2(c.x - hs, c.y - hs), ImVec2(c.x + hs, c.y + hs), dark, 0.0f, ui * 1.5f);
        }
    }
    sel_overlay_set_limited(milton, overlay_limited);
}
