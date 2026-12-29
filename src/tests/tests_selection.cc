static bool
test_selection_overlay_coordinates()
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Selection overlay FAILED: %s\n", message); passed = false; }
    };
    CanvasView view = {};
    view.screen_size = {256, 256};
    view.zoom_center = {128, 128};
    view.scale = 4;
    const i64 distance = (i64)1 << 30;
    for ( int side = 0; side < 2; ++side ) {
        view.pan_center = {side == 0 ? INT64_MAX - 2 * distance : INT64_MIN + 2 * distance, 0};
        for ( int variant = 0; variant < 4; ++variant ) {
            view.angle = variant & 1 ? 0.7853981634f : 0;
            view.flipped = variant & 2;
            v2l a = {view.pan_center.x - distance, 0}, b = {view.pan_center.x + distance, 0};
            v2l short_a = {view.pan_center.x - 4096, 0}, short_b = {view.pan_center.x + 4096, 0};
            ImVec2 p, q, ref_p, ref_q;
            SelOverlayClip result = sel_overlay_clip_canvas(&view, a, b, 8, &p, &q);
            SelOverlayClip reference = sel_overlay_clip_canvas(&view, short_a, short_b, 8, &ref_p, &ref_q);
            check(result == SelOverlay_VISIBLE && reference == SelOverlay_VISIBLE
                  && fabs(p.x - ref_p.x) <= 1 && fabs(p.y - ref_p.y) <= 1
                  && fabs(q.x - ref_q.x) <= 1 && fabs(q.y - ref_q.y) <= 1,
                  "long crossing segments clip like local geometry at signed boundaries");
        }
    }
    view.pan_center = {};
    view.angle = 0;
    view.flipped = 0;
    ImVec2 p = {12, 13}, q = {14, 15};
    check(sel_overlay_clip_canvas(&view, {INT64_MIN, 0}, {INT64_MAX, 0}, 8, &p, &q)
          == SelOverlay_UNREPRESENTABLE && p.x == 12 && p.y == 13 && q.x == 14 && q.y == 15,
          "extreme unsupported spans are reported without changing output");
    check(sel_overlay_clip_canvas(&view, {-10000, 20000}, {10000, 20000}, 8, &p, &q)
          == SelOverlay_OUTSIDE, "offscreen segments are culled");
    view.angle = NAN;
    SelOverlayPoint projected = {12, 13};
    check(!sel_overlay_project_canvas(&view, {}, &projected) && projected.x == 12 && projected.y == 13,
          "non-finite transforms fail without changing output");
    view.angle = 0;

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = {256, 256};
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    ImGui::NewFrame();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    v2l ordinary[] = {{-40, -20}, {0, 0}, {40, 20}};
    b32 limited = false;
    int start = dl->VtxBuffer.Size;
    const ImU32 color = IM_COL32(0, 190, 255, 255);
    sel_overlay_path(dl, &view, ordinary, 3, 1, false, color, 1.5f, 0, 0, 4, &limited);
    int middle = dl->VtxBuffer.Size;
    ImVec2 reference[3];
    for ( int i = 0; i < 3; ++i ) {
        v2l raster = canvas_to_raster(&view, ordinary[i]);
        reference[i] = {(f32)raster.x, (f32)raster.y};
    }
    dl->AddPolyline(reference, 3, color, 1.5f);
    int end = dl->VtxBuffer.Size;
    bool same = !limited && middle - start == end - middle;
    for ( int i = 0; i < middle - start && same; ++i ) {
        const ImDrawVert& a = dl->VtxBuffer[start + i];
        const ImDrawVert& b = dl->VtxBuffer[middle + i];
        same = a.pos.x == b.pos.x && a.pos.y == b.pos.y && a.col == b.col;
    }
    check(same, "normal selection paths preserve existing overlay vertices");
    v2l crossing[] = {{-distance, 0}, {distance, 0}};
    int before_crossing = dl->VtxBuffer.Size;
    sel_overlay_path(dl, &view, crossing, 2, 1, false, color, 1.5f, 0, 0, 4, &limited);
    check(!limited && dl->VtxBuffer.Size > before_crossing,
          "long crossing selection produces visible clipped overlay vertices");
    for ( int i = before_crossing; i < dl->VtxBuffer.Size; ++i ) {
        check(fabs(dl->VtxBuffer[i].pos.x) < 300 && fabs(dl->VtxBuffer[i].pos.y) < 300,
              "clipped overlay vertices stay near the viewport");
    }
    v2l extreme[] = {{INT64_MIN, 0}, {INT64_MAX, 0}};
    int before_extreme = dl->VtxBuffer.Size;
    sel_overlay_path(dl, &view, extreme, 2, 1, false, color, 1.5f, 0, 0, 4, &limited);
    check(limited && dl->VtxBuffer.Size == before_extreme,
          "unsupported overlay segments are flagged rather than drawn inaccurately");
    ImGui::Render();

    Layer* layer = (Layer*)calloc(1, sizeof(Layer));
    if ( !layer ) { milton_die_gracefully("Cannot allocate selection overlay test layer."); }
    layer->id = 1;
    strokelist_init_bucket(&layer->strokes.root);
    CanvasState canvas = {};
    canvas.root_layer = canvas.working_layer = layer;
    Selection selection = {};
    MiltonGui gui = {};
    gui.scale = 1;
    PlatformState platform = {};
    Milton milton = {};
    milton.canvas = &canvas;
    milton.view = &view;
    milton.selection = &selection;
    milton.gui = &gui;
    milton.platform = &platform;
    Stroke stroke = {};
    stroke.points = crossing;
    stroke.num_points = 2;
    stroke.brush = default_brush();
    stroke.brush.radius = 1;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);
    selection.active = true;
    selection.layer_id = layer->id;
    selection.n = 1;
    selection.items = (SelItem*)calloc(1, sizeof(SelItem));
    if ( !selection.items ) { milton_die_gracefully("Cannot allocate selection overlay test items."); }
    sel_snapshot(&milton);
    ImGui::NewFrame();
    selection_draw_overlay(&milton);
    dl = ImGui::GetForegroundDrawList();
    check(!selection.overlay_precision_limited && dl->VtxBuffer.Size > 0,
          "selection overlay renders a long representable crossing");
    for ( int i = 0; i < dl->VtxBuffer.Size; ++i ) {
        check(fabs(dl->VtxBuffer[i].pos.x) < 400 && fabs(dl->VtxBuffer[i].pos.y) < 400,
              "selected crossing and its box submit only bounded vertices");
    }
    ImGui::Render();
    get(&layer->strokes, 0)->points = extreme;
    get(&layer->strokes, 0)->bounding_rect = bounding_box_for_stroke(get(&layer->strokes, 0));
    sel_snapshot(&milton);
    platform.force_next_frame = false;
    ImGui::NewFrame();
    selection_draw_overlay(&milton);
    check(selection.overlay_precision_limited && platform.force_next_frame,
          "unsupported overlay sets a visible warning and requests another frame");
    ImGui::Render();
    ImGui::NewFrame();
    selection_draw_overlay(&milton);
    check(ImGui::GetForegroundDrawList()->VtxBuffer.Size > 0,
          "persistent overlay limitation displays its warning");
    ImGui::Render();
    get(&layer->strokes, 0)->points = ordinary;
    get(&layer->strokes, 0)->num_points = 3;
    get(&layer->strokes, 0)->bounding_rect = bounding_box_for_stroke(get(&layer->strokes, 0));
    sel_snapshot(&milton);
    platform.force_next_frame = false;
    ImGui::NewFrame();
    selection_draw_overlay(&milton);
    check(!selection.overlay_precision_limited && platform.force_next_frame,
          "overlay warning clears when geometry becomes representable");
    ImGui::Render();
    v2l huge_selection[] = {{0, 0}, {(i64)1 << 41, 0}};
    get(&layer->strokes, 0)->points = huge_selection;
    get(&layer->strokes, 0)->num_points = 2;
    get(&layer->strokes, 0)->bounding_rect = bounding_box_for_stroke(get(&layer->strokes, 0));
    sel_snapshot(&milton);
    selection.xform_mode = true;
    platform.pointer = {128, 128};
    platform.is_pointer_down = true;
    MiltonInput input = {};
    input.input_count = 1;
    input.points[0] = {128, 128};
    check(selection_tick(&milton, &input) && selection.input_rejected
          && selection.state == SelState_IDLE && selection.toast_n == -6
          && huge_selection[0] == v2l{0, 0} && huge_selection[1] == v2l{(i64)1 << 41, 0},
          "unrepresentable handles reject the drag without changing geometry");
    selection_reset(&milton);
    milton.working_stroke.points = crossing;
    milton.working_stroke.num_points = 2;
    milton.working_stroke.flags = StrokeFlag_CUT;
    milton.working_stroke.brush.radius = 4;
    ImGui::NewFrame();
    selection_draw_overlay(&milton);
    check(!selection.overlay_precision_limited && ImGui::GetForegroundDrawList()->VtxBuffer.Size > 0,
          "cut preview clips a long crossing segment");
    ImGui::Render();
    milton.working_stroke.points = extreme;
    ImGui::NewFrame();
    selection_draw_overlay(&milton);
    check(selection.overlay_precision_limited, "unsupported cut preview reports its precision limit");
    ImGui::Render();
    milton.working_stroke.num_points = 0;
    selection_reset(&milton);
    release(&selection.lasso);
    release(&selection.undo);
    release(&selection.redo);
    free(layer);
    ImGui::DestroyContext();
    fprintf(passed ? stdout : stderr, "Selection overlay coordinate safety: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_selection_input_coordinates()
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Selection input FAILED: %s\n", message); passed = false; }
    };
    for ( int side = 0; side < 2; ++side ) {
        const i64 origin = side == 0 ? INT64_MAX - 20 : INT64_MIN + 20;
        const i32 outward = side == 0 ? 1 : -1;
        CanvasState canvas = {};
        canvas.arena = arena_init(1024 * 1024);
        Layer* layer = (Layer*)calloc(1, sizeof(Layer));
        if ( !layer ) { milton_die_gracefully("Cannot allocate selection input test layer."); }
        layer->id = 1;
        layer->flags = LayerFlags_VISIBLE;
        strokelist_init_bucket(&layer->strokes.root);
        canvas.root_layer = canvas.working_layer = layer;
        CanvasView view = {};
        view.pan_center = {origin, 0};
        view.scale = 1;
        Selection selection = {};
        MiltonSettings settings = {};
        settings.lasso_whole = true;
        MiltonGui gui = {};
        gui.scale = 0.01f;
        PlatformState platform = {};
        Milton milton = {};
        milton.canvas = &canvas;
        milton.view = &view;
        milton.selection = &selection;
        milton.settings = &settings;
        milton.gui = &gui;
        milton.platform = &platform;
        milton.current_mode = MiltonMode::PEN;
        v2l points[] = {{origin, 0}, {origin - outward * 10, 0}};
        f32 pressures[] = {1, 1};
        Stroke stroke = {};
        stroke.points = points;
        stroke.pressures = pressures;
        stroke.num_points = 2;
        stroke.brush = default_brush();
        stroke.brush.radius = 1;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        push(&layer->strokes, stroke);
        selection.active = true;
        selection.layer_id = layer->id;
        selection.n = 1;
        selection.items = (SelItem*)calloc(1, sizeof(SelItem));
        if ( !selection.items ) { milton_die_gracefully("Cannot allocate selection input test items."); }
        sel_snapshot(&milton);
        auto tick = [&](bool down, const v2l* samples, int count, int flags = 0) {
            MiltonInput input = {};
            input.input_count = count;
            input.flags = flags;
            for ( int i = 0; i < count; ++i ) { input.points[i] = samples[i]; }
            if ( count ) { platform.pointer = {(i32)samples[count - 1].x, (i32)samples[count - 1].y}; }
            platform.is_pointer_down = down;
            return selection_tick(&milton, &input);
        };
        v2l press = {-outward * 5, 0};
        v2l move = {-outward * 3, 0};
        v2l invalid[] = {{-outward * 2, 0}, {outward * 21, 0}, {0, 0}};
        i64 history = canvas.history.count;
        check(tick(true, &press, 1) && selection.state == SelState_MOVE,
              "valid press begins a selection move");
        tick(true, &move, 1);
        check(points[0] == v2l{origin + outward * 2, 0}, "valid movement updates the selection");
        check(tick(true, invalid, 3) && selection.state == SelState_IDLE && selection.input_rejected
              && selection.toast_n == -6 && selection.active
              && points[0] == v2l{origin, 0} && points[1] == v2l{origin - outward * 10, 0}
              && canvas.history.count == history,
              "invalid intermediate sample rolls back the complete move without history");
        check(tick(true, &press, 1) && selection.state == SelState_IDLE,
              "rejected selection contact stays consumed while held");
        check(tick(false, NULL, 0, MiltonInputFlags_END_STROKE) && !selection.input_rejected,
              "release clears the rejected selection contact");
        tick(true, &press, 1);
        tick(true, &move, 1);
        tick(false, NULL, 0, MiltonInputFlags_END_STROKE);
        check(canvas.history.count == history + 1 && points[0] == v2l{origin + outward * 2, 0}
              && selection_undo_op(&milton) && points[0] == v2l{origin, 0}
              && selection_redo_op(&milton) && points[0] == v2l{origin + outward * 2, 0},
              "selection movement resumes and remains undoable after rejection");
        selection_undo_op(&milton);
        sel_snapshot(&milton);

        selection.xform_mode = true;
        selection.cx += outward;
        check(sel_apply(&milton), "prepare an existing uncommitted transform");
        v2l before_transform[] = {points[0], points[1]};
        double before_cx = selection.cx, before_cy = selection.cy;
        history = canvas.history.count;
        tick(true, &press, 1);
        check(selection.state == SelState_XFORM_DRAG, "valid press begins a free-transform drag");
        tick(true, &move, 1);
        check(tick(true, invalid, 3) && selection.input_rejected && selection.xform_mode
              && selection.cx == before_cx && selection.cy == before_cy
              && points[0] == before_transform[0] && points[1] == before_transform[1]
              && canvas.history.count == history,
              "failed free-transform drag restores its pre-drag uncommitted transform");
        tick(false, NULL, 0, MiltonInputFlags_END_STROKE);
        sel_cancel_xform(&milton);
        selection.xform_mode = false;
        selection.armed = true;
        v2l invalid_start = {outward * 21, 0};
        check(tick(true, &invalid_start, 1) && selection.input_rejected
              && selection.active && selection.armed && selection.lasso.count == 0,
              "invalid lasso start preserves the prior selection");
        tick(false, NULL, 0, MiltonInputFlags_END_STROKE);
        tick(true, &press, 1);
        check(selection.state == SelState_LASSO && selection.active, "lasso begins without discarding the prior selection");
        check(tick(true, invalid, 3) && selection.input_rejected && selection.lasso.count == 0
              && selection.active && selection.armed && points[0] == v2l{origin, 0}
              && canvas.history.count == history,
              "invalid lasso sample discards the path and preserves the prior selection");
        tick(false, NULL, 0, MiltonInputFlags_END_STROKE);
        v2l polygon[] = {{-outward * 15, -3}, {outward, -3}, {outward, 3}, {-outward * 15, 3}};
        tick(true, &polygon[0], 1);
        for ( int i = 1; i < 4; ++i ) { tick(true, &polygon[i], 1); }
        tick(false, NULL, 0, MiltonInputFlags_END_STROKE | MiltonInputFlags_PRIMARY_RELEASE);
        check(!selection.active && selection.n == 0 && selection.region && selection.armed
              && selection.state == SelState_IDLE && canvas.history.count == history + 1,
              "a fresh lasso defines a selection area after rejected input");
        ++history;  // The new area is one undoable step.
        selection.pending = SelCmd_TRANSFORM;
        tick(false, NULL, 0);
        check(selection.active && selection.n == 1 && selection.xform_mode && canvas.history.count == history,
              "Ctrl+T picks the strokes inside the selection area");
        selection.xform_mode = false;
        view.pan_center.x = origin - outward * ((i64)1 << 41);
        v2l distant = {};
        check(!tick(true, &distant, 1) && !selection.input_rejected && selection.active
              && selection.state == SelState_IDLE && canvas.history.count == history,
              "drawing outside a safely bounded distant selection is not blocked");
        tick(false, NULL, 0, MiltonInputFlags_END_STROKE);
        selection.xform_mode = true;
        check(tick(true, &distant, 1) && selection.input_rejected && selection.active
              && selection.toast_n == -6 && canvas.history.count == history,
              "free transform still rejects imprecise selection-relative offsets");
        tick(false, NULL, 0, MiltonInputFlags_END_STROKE);
        selection.xform_mode = false;
        double saved_half_width = selection.h0x;
        selection.h0x = (double)CANVAS_LOCAL_TRANSFORM_LIMIT * 4.0;
        check(tick(true, &distant, 1) && selection.input_rejected && selection.active,
              "an extreme selection cannot be assumed to exclude a distant point");
        tick(false, NULL, 0, MiltonInputFlags_END_STROKE);
        selection.h0x = saved_half_width;
        selection_reset(&milton);
        release(&selection.lasso);
        release(&selection.undo);
        release(&selection.redo);
        release(&canvas.history);
        release(&canvas.redo_stack);
        arena_free(&canvas.arena);
        free(layer);
    }
    fprintf(passed ? stdout : stderr, "Selection input coordinate safety: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_selection_wide_transform()
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Selection wide transform FAILED: %s\n", message); passed = false; }
    };
    Layer* layer = (Layer*)calloc(1, sizeof(Layer));
    if ( !layer ) {
        fprintf(stderr, "Selection wide transform FAILED: cannot allocate layer\n");
        return false;
    }
    CanvasState canvas = {};
    canvas.root_layer = layer;
    layer->id = 1;
    strokelist_init_bucket(&layer->strokes.root);
    CanvasView view = {};
    view.scale = 1;
    Selection selection = {};
    Milton milton = {};
    milton.canvas = &canvas;
    milton.view = &view;
    milton.selection = &selection;
    v2l points[] = {{10, 20}, {30, 40}};
    f32 angles[] = {0.25f, 0.75f};
    for ( int i = 0; i < 2; ++i ) {
        Stroke stroke = {};
        stroke.points = &points[i];
        stroke.angles = &angles[i];
        stroke.num_points = 1;
        stroke.brush = default_brush();
        stroke.brush.radius = i == 0 ? (i64)INT32_MAX + 1001 : 32;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        push(&layer->strokes, stroke);
    }
    selection.active = true;
    selection.layer_id = layer->id;
    selection.n = 2;
    selection.items = (SelItem*)calloc(2, sizeof(SelItem));
    if ( !selection.items ) {
        free(layer);
        fprintf(stderr, "Selection wide transform FAILED: cannot allocate selection\n");
        return false;
    }
    selection.items[0].index = 0;
    selection.items[1].index = 1;
    sel_snapshot(&milton);
    Stroke* first = get(&layer->strokes, 0);
    Stroke* second = get(&layer->strokes, 1);
    const i64 original_radius = first->brush.radius;
    v2l original_points[] = {points[0], points[1]};

    selection.sx = selection.sy = 2;
    selection.items[1].orig_radius = INT64_MAX;
    check(!sel_apply(&milton) && selection.toast_n == -1
          && first->brush.radius == original_radius && second->brush.radius == 32
          && points[0] == original_points[0] && points[1] == original_points[1],
          "unrepresentable radius must reject the entire transform");
    selection.items[1].orig_radius = 32;
    selection.sx = selection.sy = 1;
    selection.cx = 9223372036854775808.0;
    check(!sel_apply(&milton) && first->brush.radius == original_radius
          && points[0] == original_points[0] && points[1] == original_points[1],
          "unrepresentable point must reject the entire transform");

    selection.cx = selection.c0x;
    selection.drag_kind = SelDrag_TRANSLATE;
    selection.s_cx = 9223372036854775808.0;
    selection.s_cy = selection.cy;
    selection.drag_mx = selection.drag_my = 0;
    double previous_cx = selection.cx;
    sel_update_drag(&milton, {1, 0});
    check(selection.cx == previous_cx && points[0] == original_points[0],
          "rejected drag must restore its previous selection box");

    selection.sx = selection.sy = 2;
    check(sel_apply(&milton) && first->brush.radius == original_radius * 2
          && second->brush.radius == 64, "scale must retain 64-bit brush radii");
    sel_commit_xform(&milton);
    check(selection_undo_op(&milton) && first->brush.radius == original_radius
          && second->brush.radius == 32 && points[0] == original_points[0],
          "undo must restore the original 64-bit radii and points");
    check(selection_redo_op(&milton) && first->brush.radius == original_radius * 2
          && second->brush.radius == 64, "redo must restore the scaled radii");
    selection_undo_op(&milton);

    points[0] = {INT64_MAX - 2, INT64_MIN + 2};
    first->bounding_rect = bounding_box_for_stroke(first);
    sel_snapshot(&milton);
    points[0] = {0, 0};
    sel_cancel_xform(&milton);
    check(points[0].x == INT64_MAX - 2 && points[0].y == INT64_MIN + 2,
          "cancel must restore exact coordinates beyond double integer precision");

    i64 coordinate = 0;
    check(sel_add_local_coordinate(INT64_MAX - 2, 2, &coordinate) && coordinate == INT64_MAX
          && !sel_add_local_coordinate(INT64_MAX - 2, 3, &coordinate)
          && sel_add_local_coordinate(INT64_MIN + 2, -2, &coordinate) && coordinate == INT64_MIN
          && !sel_add_local_coordinate(INT64_MIN + 2, -3, &coordinate)
          && sel_add_local_coordinate(INT64_MIN, 9223372036854775808.0, &coordinate) && coordinate == 0
          && sel_add_local_coordinate(INT64_MAX, -9223372036854775808.0, &coordinate) && coordinate == -1,
          "local offsets must check both coordinate limits without signed overflow");

    const i64 large_origin = (i64)1 << 61;
    v2l far_points[] = {{large_origin + 10, -large_origin + 20}, {large_origin + 18, -large_origin + 28}};
    first->points = far_points;
    first->num_points = 2;
    first->angles = NULL;
    first->brush.radius = 2;
    first->bounding_rect = bounding_box_for_stroke(first);
    selection.n = 1;
    view.pan_center = far_points[0];
    view.zoom_center = {};
    sel_snapshot(&milton);
    check(sel_point_in_box(&milton, {4, 4}) && !sel_point_in_box(&milton, {100, 100}),
          "selection hit testing must use the local origin");
    SelOverlayPoint box_center;
    check(sel_overlay_project_local(&view, &selection, selection.cx, selection.cy, &box_center)
          && box_center.x == 4 && box_center.y == 4,
          "selection handles must remain aligned at large coordinates");
    selection.drag_kind = SelDrag_TRANSLATE;
    selection.s_cx = selection.cx;
    selection.s_cy = selection.cy;
    selection.drag_mx = selection.drag_my = 0;
    sel_update_drag(&milton, {3, -5});
    check(far_points[0] == v2l{large_origin + 13, -large_origin + 15}
          && far_points[1] == v2l{large_origin + 21, -large_origin + 23},
          "small drag must translate points at large coordinates exactly");
    sel_commit_xform(&milton);
    check(selection_undo_op(&milton) && far_points[0] == v2l{large_origin + 10, -large_origin + 20}
          && selection_redo_op(&milton) && far_points[1] == v2l{large_origin + 21, -large_origin + 23},
          "large-coordinate translation must round-trip through undo and redo");
    selection_undo_op(&milton);
    sel_snapshot(&milton);
    selection.theta = 3.14159265358979323846;
    check(sel_apply(&milton) && far_points[0] == v2l{large_origin + 18, -large_origin + 28}
          && far_points[1] == v2l{large_origin + 10, -large_origin + 20},
          "rotation must preserve local offsets at large coordinates");
    sel_cancel_xform(&milton);
    selection.sx = selection.sy = 2;
    check(sel_apply(&milton) && far_points[0] == v2l{large_origin + 6, -large_origin + 16}
          && far_points[1] == v2l{large_origin + 22, -large_origin + 32},
          "scaling must preserve local offsets at large coordinates");
    sel_cancel_xform(&milton);
    far_points[0] = {INT64_MAX - 4, INT64_MIN + 4};
    far_points[1] = {INT64_MAX - 2, INT64_MIN + 6};
    first->bounding_rect = bounding_box_for_stroke(first);
    sel_snapshot(&milton);
    selection.cx += 3;
    check(!sel_apply(&milton) && far_points[0] == v2l{INT64_MAX - 4, INT64_MIN + 4}
          && far_points[1] == v2l{INT64_MAX - 2, INT64_MIN + 6},
          "overflow at large coordinates must leave every point unchanged");
    sel_cancel_xform(&milton);
    selection.n = 2;
    selection_reset(&milton);
    release(&canvas.history);
    release(&canvas.redo_stack);
    release(&selection.undo);
    release(&selection.redo);
    free(layer);
    fprintf(passed ? stdout : stderr, "Wide selection scaling, overflow and undo/redo: %s\n",
            passed ? "passed" : "FAILED");
    bool input_passed = test_selection_input_coordinates();
    bool overlay_passed = test_selection_overlay_coordinates();
    return passed && input_passed && overlay_passed;
}

static bool
test_lasso_precision()
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Lasso precision FAILED: %s\n", message); passed = false; }
    };
    auto exercise = [&](v2l center) {
        CanvasState canvas = {};
        canvas.arena = arena_init(1024 * 1024);
        Layer* layer = (Layer*)calloc(1, sizeof(Layer));
        if ( !layer ) { milton_die_gracefully("Cannot allocate lasso test layer."); }
        layer->id = 1;
        layer->flags = LayerFlags_VISIBLE;
        strokelist_init_bucket(&layer->strokes.root);
        canvas.root_layer = canvas.working_layer = layer;
        Selection selection = {};
        MiltonSettings settings = {};
        Milton milton = {};
        milton.canvas = &canvas;
        milton.selection = &selection;
        milton.settings = &settings;

        v2l line[] = {{center.x - 20, center.y}, {center.x + 20, center.y}};
        v2l inside = {center.x + 1, center.y + 1};
        v2l outside = {center.x + 20, center.y + 20};
        f32 pressure[] = {0.25f, 0.75f};
        f32 angle[] = {0.0f, 1.0f};
        f32 single_pressure = 1;
        Stroke stroke = {};
        stroke.brush = default_brush();
        stroke.brush.radius = 1;
        stroke.points = line;
        stroke.pressures = pressure;
        stroke.angles = angle;
        stroke.num_points = 2;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        push(&layer->strokes, stroke);
        stroke.points = &inside;
        stroke.pressures = &single_pressure;
        stroke.angles = NULL;
        stroke.num_points = 1;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        push(&layer->strokes, stroke);
        stroke.points = &outside;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        push(&layer->strokes, stroke);
        push(&selection.lasso, v2l{center.x - 4, center.y - 4});
        push(&selection.lasso, v2l{center.x + 4, center.y - 4});
        push(&selection.lasso, v2l{center.x + 4, center.y + 4});
        push(&selection.lasso, v2l{center.x - 4, center.y + 4});

        settings.lasso_whole = true;
        sel_pick_from_lasso(&milton);
        check(selection.n == 2 && selection.items[0].index == 0 && selection.items[1].index == 1
              && layer->strokes.count == 3, "whole-stroke selection must detect crossings and enclosed points");
        sel_deselect(&milton);
        settings.lasso_whole = false;
        sel_pick_from_lasso(&milton);
        check(layer->strokes.count == 5 && selection.n == 2
              && selection.items[0].index == 1 && selection.items[1].index == 3,
              "split selection must preserve enclosed and outside strokes");
        if ( layer->strokes.count == 5 ) {
            Stroke* middle = get(&layer->strokes, 1);
            check(middle->points[0] == v2l{center.x - 4, center.y}
                  && middle->points[middle->num_points - 1] == v2l{center.x + 4, center.y}
                  && fabsf(middle->pressures[0] - 0.45f) < 0.0001f
                  && fabsf(middle->pressures[middle->num_points - 1] - 0.55f) < 0.0001f
                  && middle->angles && fabsf(middle->angles[0] - 0.4f) < 0.0001f
                  && fabsf(middle->angles[middle->num_points - 1] - 0.6f) < 0.0001f,
                  "split points, pressure and tilt must be interpolated precisely");
        }
        sel_free_items(&milton);
        check(selection_undo_op(&milton) && layer->strokes.count == 3
              && get(&layer->strokes, 0)->points[0] == line[0]
              && selection_redo_op(&milton) && layer->strokes.count == 5,
              "lasso split must round-trip through undo and redo");
        selection_reset(&milton);
        release(&selection.lasso);
        release(&selection.undo);
        release(&selection.redo);
        release(&canvas.history);
        release(&canvas.redo_stack);
        arena_free(&canvas.arena);
        free(layer);
    };
    const i64 large_origin = (i64)1 << 61;
    exercise({large_origin, -large_origin});
    exercise({INT64_MAX - 100, INT64_MIN + 100});

    CanvasState canvas = {};
    canvas.arena = arena_init(1024 * 1024);
    Layer* layer = (Layer*)calloc(1, sizeof(Layer));
    if ( !layer ) { milton_die_gracefully("Cannot allocate lasso test layer."); }
    layer->id = 1;
    layer->flags = LayerFlags_VISIBLE;
    strokelist_init_bucket(&layer->strokes.root);
    canvas.root_layer = canvas.working_layer = layer;
    Selection selection = {};
    MiltonSettings settings = {};
    Milton milton = {};
    milton.canvas = &canvas;
    milton.selection = &selection;
    milton.settings = &settings;
    const i64 half_length = (i64)1 << 39;
    v2l line[] = {{-half_length, 0}, {half_length, 0}};
    f32 pressure[] = {1, 1};
    Stroke stroke = {};
    stroke.brush = default_brush();
    stroke.brush.radius = 1;
    stroke.points = line;
    stroke.pressures = pressure;
    stroke.num_points = 2;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);
    push(&selection.lasso, v2l{-4, -4});
    push(&selection.lasso, v2l{4, -4});
    push(&selection.lasso, v2l{4, 4});
    push(&selection.lasso, v2l{-4, 4});
    sel_pick_from_lasso(&milton);
    check(layer->strokes.count == 3 && selection.n == 1
          && get(&layer->strokes, 1)->points[0] == v2l{-4, 0}
          && get(&layer->strokes, 1)->points[1] == v2l{4, 0},
          "small lasso must split a long segment without dropping short intervals");
    selection_reset(&milton);
    reset(&layer->strokes);
    v2l nearby[] = {{-20, 0}, {20, 0}};
    stroke.points = nearby;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);
    line[0] = {INT64_MIN + 1, 0};
    line[1] = {INT64_MAX - 1, 0};
    stroke.points = line;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);
    i32 old_id_count = canvas.stroke_id_count;
    i64 old_history_count = canvas.history.count;
    push(&selection.lasso, v2l{-4, -4});
    push(&selection.lasso, v2l{4, -4});
    push(&selection.lasso, v2l{4, 4});
    push(&selection.lasso, v2l{-4, 4});
    sel_pick_from_lasso(&milton);
    check(!selection.active && selection.toast_n == -2 && layer->strokes.count == 2
          && get(&layer->strokes, 0)->points[0] == nearby[0]
          && get(&layer->strokes, 1)->points[0] == line[0]
          && get(&layer->strokes, 1)->points[1] == line[1]
          && canvas.stroke_id_count == old_id_count && selection.undo.count == 0
          && canvas.history.count == old_history_count,
          "unsafe lasso must warn without changing strokes or history");
    settings.lasso_whole = true;
    selection.toast_n = 0;
    sel_pick_from_lasso(&milton);
    check(!selection.active && selection.toast_n == -2 && layer->strokes.count == 2,
          "whole-stroke lasso must also warn when its intersections cannot be processed safely");
    selection_reset(&milton);
    release(&selection.lasso);
    release(&selection.undo);
    release(&selection.redo);
    release(&canvas.history);
    release(&canvas.redo_stack);
    arena_free(&canvas.arena);
    free(layer);

    i64 rounded = 0;
    check(sel_lasso_round_coordinate(-10, 4.5, &rounded) && rounded == -6
          && sel_lasso_round_coordinate(0, -0.5, &rounded) && rounded == -1
          && sel_lasso_round_coordinate(10, -10.5, &rounded) && rounded == -1
          && sel_lasso_round_coordinate(10, -9.5, &rounded) && rounded == 1,
          "split rounding must preserve half-away-from-zero semantics");
    fprintf(passed ? stdout : stderr, "Large-coordinate lasso selection and splitting: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_selection_mask_region()
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Selection mask FAILED: %s\n", message); passed = false; }
    };
    CanvasState canvas = {};
    canvas.arena = arena_init(1024 * 1024);
    Layer* layer = (Layer*)calloc(1, sizeof(Layer));
    if ( !layer ) { milton_die_gracefully("Cannot allocate selection mask test layer."); }
    layer->id = 1;
    layer->flags = LayerFlags_VISIBLE;
    strokelist_init_bucket(&layer->strokes.root);
    canvas.root_layer = canvas.working_layer = layer;
    Selection selection = {};
    MiltonSettings settings = {};
    settings.lasso_whole = true;
    Milton milton = {};
    milton.canvas = &canvas;
    milton.selection = &selection;
    milton.settings = &settings;

    v2l inside_pts[] = {{-2, 0}, {2, 0}};
    v2l outside_pts[] = {{100, 100}, {104, 100}};
    f32 pressures[] = {1, 1};
    Stroke stroke = {};
    stroke.brush = default_brush();
    stroke.brush.radius = 1;
    stroke.pressures = pressures;
    stroke.num_points = 2;
    stroke.points = inside_pts;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);
    stroke.points = outside_pts;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);

    push(&selection.lasso, v2l{-10, -10});
    push(&selection.lasso, v2l{10, -10});
    push(&selection.lasso, v2l{10, 10});
    push(&selection.lasso, v2l{-10, 10});
    sel_set_region_from_lasso(&milton);
    StrokeMask* region = selection.region;
    check(region && region->count == 4 && selection_region(&milton) == region && !selection.active
          && canvas.masks.count == 1 && layer->strokes.count == 2,
          "a lasso defines a registered mask area without selecting strokes");

    // A stroke drawn while the area exists is clipped by it.
    get(&layer->strokes, 0)->mask = selection_region(&milton);

    sel_pick_from_region(&milton);
    check(selection.active && selection.n == 1 && selection.items[0].index == 0 && selection.region == region,
          "transform picks only the strokes inside the area");
    selection.xform_mode = true;
    check(selection_region(&milton) == region, "new strokes use the untransformed area during a transform");
    selection.cx += 50;
    check(sel_apply(&milton), "apply transform");
    Stroke* moved = get(&layer->strokes, 0);
    check(selection.region && selection.region != region && selection.region->points[0] == v2l{40, -10}
          && moved->points[0] == v2l{48, 0} && moved->mask == selection.region
          && get(&layer->strokes, 1)->points[0] == outside_pts[0],
          "the area and the masks of transformed strokes move with them");
    StrokeMask* moved_region = selection.region;
    sel_deselect(&milton);
    selection.xform_mode = false;
    check(!selection.active && selection.region == moved_region && selection.region_orig == moved_region
          && canvas.masks.count == 2,
          "committing keeps the moved area and registers its mask");
    check(selection_undo_op(&milton) && get(&layer->strokes, 0)->points[0] == v2l{-2, 0}
          && get(&layer->strokes, 0)->mask == region && selection.region == region,
          "undo restores the stroke mask and the area");
    check(selection_redo_op(&milton) && get(&layer->strokes, 0)->mask == moved_region
          && selection.region == moved_region,
          "redo reapplies the moved mask and area");

    // Sliced mode cuts pixels exactly at the area's edge, including strokes that only reach it with their radius.
    settings.lasso_whole = false;
    sel_deselect(&milton);
    selection_clear_redo(&milton);
    reset(&layer->strokes);
    v2l crossing_pts[] = {{-20, 0}, {20, 0}};
    v2l near_edge_pts[] = {{8, 5}, {8, -5}};
    v2l deep_pts[] = {{-1, -1}, {1, 1}};
    v2l clipped_pts[] = {{-20, 6}, {20, 6}};
    v2l other_area[] = {{-30, -30}, {30, -30}, {0, 30}};
    StrokeMask* other = stroke_mask_create(other_area, 3);
    push(&canvas.masks, other);
    stroke.mask = NULL;
    stroke.brush.radius = 1;
    stroke.points = crossing_pts;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);
    stroke.brush.radius = 3;
    stroke.points = near_edge_pts;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);
    stroke.brush.radius = 1;
    stroke.points = deep_pts;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);
    stroke.points = clipped_pts;
    stroke.mask = other;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);
    stroke.mask = NULL;
    reset(&selection.lasso);
    push(&selection.lasso, v2l{-10, -10});
    push(&selection.lasso, v2l{10, -10});
    push(&selection.lasso, v2l{10, 10});
    push(&selection.lasso, v2l{-10, 10});
    sel_set_region_from_lasso(&milton);
    StrokeMask* slice = selection.region;
    sel_pick_from_region(&milton);
    auto stroke_at = [&](i64 i) { return get(&layer->strokes, i); };
    check(slice && layer->strokes.count == 7 && selection.n == 4
          && selection.items[0].index == 1 && selection.items[1].index == 3
          && selection.items[2].index == 4 && selection.items[3].index == 6,
          "edge-touching strokes become an inside and an outside copy; only the inside copies are picked");
    check(stroke_at(1)->mask == slice && stroke_at(3)->mask == slice && !stroke_at(4)->mask
          && stroke_at(0)->mask && stroke_at(0)->mask == stroke_at(2)->mask && stroke_at(0)->mask->inverted
          && stroke_at(0)->mask->shape == slice->shape && !stroke_at(0)->mask->parent
          && stroke_at(1)->points[0] == crossing_pts[0] && stroke_at(0)->points[0] == crossing_pts[0],
          "copies keep the whole stroke and are clipped to the inside or the inverted area");
    check(stroke_at(6)->mask && stroke_at(6)->mask->parent == other && !stroke_at(6)->mask->inverted
          && stroke_at(6)->mask->depth == 2 && stroke_at(5)->mask->parent == other && stroke_at(5)->mask->inverted,
          "an already clipped stroke is clipped by both its old mask and the area");
    check(selection.h0x <= 10 && selection.h0y <= 10,
          "the transform box covers only the visible, clipped part of sliced strokes");
    check(!sel_mask_contains(stroke_at(0)->mask, v2l{0, 0}) && sel_mask_contains(stroke_at(0)->mask, v2l{15, 0})
          && sel_mask_contains(stroke_at(1)->mask, v2l{0, 0}) && !sel_mask_contains(stroke_at(1)->mask, v2l{15, 0}),
          "the clipped highlight follows the inside and outside of the area");
    selection.xform_mode = true;
    selection.cx += 50;
    check(sel_apply(&milton), "apply sliced transform");
    check(stroke_at(1)->points[0] == v2l{30, 0} && stroke_at(0)->points[0] == crossing_pts[0]
          && stroke_at(2)->points[0] == near_edge_pts[0] && stroke_at(1)->mask == selection.region
          && stroke_at(6)->mask->shape == selection.region->shape && stroke_at(6)->mask->parent != other
          && stroke_at(6)->mask->parent->points[0] == v2l{20, -30} && stroke_at(5)->mask->parent == other,
          "inside copies and their clips move; outside copies stay");
    sel_deselect(&milton);
    selection.xform_mode = false;
    i64 ops = selection.undo.count;
    sel_pick_from_region(&milton);
    check(layer->strokes.count == 7 && selection.n == 4 && selection.undo.count == ops,
          "strokes already clipped by the moved area are not sliced again");
    sel_deselect(&milton);
    check(selection_undo_op(&milton) && selection_undo_op(&milton) && layer->strokes.count == 4
          && stroke_at(0)->points[0] == crossing_pts[0] && !stroke_at(0)->mask && stroke_at(3)->mask == other,
          "undo restores the unsliced strokes");

    reset(&selection.lasso);
    push(&selection.lasso, v2l{0, 0});
    push(&selection.lasso, v2l{1, 0});
    push(&selection.lasso, v2l{2, 0});
    sel_set_region_from_lasso(&milton);
    check(!selection.region, "a degenerate outline clears the area");

    // Shift adds to the area and Alt removes from it. Separate outlines are joined by bridges.
    auto contains = [&](i64 x, i64 y) { return selection.region && sel_mask_contains(selection.region, v2l{x, y}); };
    auto lasso_rect = [&](i64 x0, i64 y0, i64 x1, i64 y1, i32 op) {
        reset(&selection.lasso);
        push(&selection.lasso, v2l{x0, y0});
        push(&selection.lasso, v2l{x1, y0});
        push(&selection.lasso, v2l{x1, y1});
        push(&selection.lasso, v2l{x0, y1});
        sel_set_region_from_lasso(&milton, op);
    };
    lasso_rect(-10, -10, 10, 10, SelLasso_REPLACE);
    lasso_rect(0, 0, 20, 20, SelLasso_ADD);
    check(contains(-5, -5) && contains(15, 15) && contains(5, 5) && !contains(-5, 15) && !contains(15, -5)
          && !contains(25, 25) && selection.region->count == 8
          && !sel_polygon_bridges(selection.region->points, selection.region->count),
          "adding an overlapping area unites both into one outline");
    lasso_rect(40, 40, 50, 50, SelLasso_ADD);
    u8* bridges = selection.region ? sel_polygon_bridges(selection.region->points, selection.region->count) : NULL;
    check(contains(45, 45) && contains(-5, -5) && contains(15, 15) && !contains(30, 30) && !contains(15, 25)
          && bridges != NULL,
          "adding a separate area keeps both, joined by a bridge");
    free(bridges);
    lasso_rect(-5, -5, 5, 5, SelLasso_SUBTRACT);
    check(!contains(0, 0) && contains(-8, -8) && contains(7, 7) && contains(15, 15) && contains(45, 45),
          "removing an inner area leaves a hole");
    lasso_rect(-20, -20, 30, 30, SelLasso_SUBTRACT);
    check(contains(45, 45) && !contains(-8, -8) && !contains(15, 15), "removing an area can drop a whole outline");
    StrokeMask* kept_region = selection.region;
    reset(&selection.lasso);
    push(&selection.lasso, v2l{0, 0});
    sel_set_region_from_lasso(&milton, SelLasso_ADD);
    check(selection.region == kept_region, "a click while adding keeps the area");
    lasso_rect(0, 0, 100, 100, SelLasso_SUBTRACT);
    check(!selection.region, "removing everything clears the area");
    lasso_rect(0, 0, 10, 10, SelLasso_SUBTRACT);
    check(!selection.region, "removing from no area selects nothing");
    lasso_rect(0, 0, 10, 10, SelLasso_ADD);
    check(contains(5, 5) && !contains(15, 5), "adding to no area starts a new one");
    auto lasso_circle = [&](double cx, double cy, double r, int n, i32 op) {
        reset(&selection.lasso);
        for ( int i = 0; i < n; ++i ) {
            double a = 2 * 3.14159265358979 * i / n;
            push(&selection.lasso, v2l{(i64)floor(cx + r * cos(a) + 0.5), (i64)floor(cy + r * sin(a) + 0.5)});
        }
        sel_set_region_from_lasso(&milton, op);
    };
    lasso_circle(0, 0, 1000, 700, SelLasso_REPLACE);
    lasso_circle(1200, 0, 1000, 650, SelLasso_ADD);
    lasso_circle(600, 0, 300, 500, SelLasso_SUBTRACT);
    lasso_circle(600, 0, 100, 300, SelLasso_ADD);
    check(contains(-900, 0) && contains(2100, 0) && contains(600, 700) && !contains(600, 200) && !contains(850, 0)
          && contains(600, 0) && !contains(600, 1000) && !contains(-1100, 0),
          "curved outlines combine through repeated adds and removals");

    // A large, previously clipped eraser must not enlarge a new transform.
    reset(&layer->strokes);
    lasso_rect(100,100,120,120,SelLasso_REPLACE);
    stroke.mask=selection.region;
    stroke.flags=StrokeFlag_ERASER;
    stroke.points=crossing_pts;
    stroke.brush.radius=200;
    stroke.bounding_rect=bounding_box_for_stroke(&stroke);
    push(&layer->strokes,stroke);
    stroke.mask=nullptr;
    stroke.flags=StrokeFlag_BLUR;
    stroke.brush.radius=2;
    stroke.bounding_rect=bounding_box_for_stroke(&stroke);
    push(&layer->strokes,stroke);
    lasso_rect(-10,-10,10,10,SelLasso_REPLACE);
    auto mask_count=canvas.masks.count;
    auto undo_count=selection.undo.count;
    for (int pass=0;pass<3;++pass) {
        sel_enter_transform(&milton);
        check(selection.n==1 && layer->strokes.count==2 && selection.pending_cut.n==1,
              "opening transform does not split strokes");
        if (pass) {
            selection.cx+=20;
            check(sel_apply(&milton) && layer->strokes.count==3,"first edit creates the clipped pieces");
            if (pass==2) {
                sel_deselect(&milton);
                check(selection.undo.count==undo_count+2 && selection_undo_op(&milton)
                      && selection_undo_op(&milton),"committed split and move undo independently");
            } else sel_cancel_xform(&milton);
        }
        sel_deselect(&milton);
        check(layer->strokes.count==2 && selection.undo.count==undo_count
              && (pass==2 || canvas.masks.count==mask_count),"unmodified or cancelled transforms leave no split");
    }
    sel_enter_transform(&milton);
    check(selection.n==1 && layer->strokes.count==2 && selection.h0x<=10 && selection.h0y<=10
          && (stroke_at(selection.items[0].index)->flags & StrokeFlag_BLUR),
          "only the visible blur intersects the lasso");
    sel_do_delete(&milton);
    check(layer->strokes.count==2 && selection_undo_op(&milton) && layer->strokes.count==3
          && selection_redo_op(&milton) && layer->strokes.count==2,"undo and redo clipped deletion");
    for (int whole : {0,1}) {
        settings.lasso_whole=whole;
        for (int extent : {10,8}) {
            lasso_rect(extent,extent,-extent,-extent,SelLasso_REPLACE);
            auto before=canvas.masks.count;
            sel_pick_from_region(&milton);
            check(!selection.active && layer->strokes.count==2 && canvas.masks.count==before,
                  "redrawing a deleted region in either mode creates no new pieces");
        }
    }
    stroke.flags=0;
    settings.lasso_whole=false;
    // In a rotated view an axis-aligned canvas box would protrude past
    // the lasso. Its scale handles must still act along the displayed axes.
    {
        reset(&layer->strokes);
        CanvasView rotated{};
        rotated.angle=0.785398163f;
        rotated.scale=1;
        milton.view=&rotated;
        v2l diamond[]={{0,-10},{10,0},{0,10},{-10,0}};
        reset(&selection.lasso);
        for (auto p:diamond) push(&selection.lasso,p);
        sel_set_region_from_lasso(&milton);
        stroke.mask=selection.region;
        stroke.flags=StrokeFlag_ERASER;
        stroke.brush.radius=100;
        stroke.bounding_rect=bounding_box_for_stroke(&stroke);
        push(&layer->strokes,stroke);
        sel_enter_transform(&milton);
        double x=0,y=0;
        box_to_canvas(&selection,1,-1,&x,&y);
        check(selection.active && fabs(selection.h0x-sqrt(50.))<.001
              && fabs(x+selection.origin.x-10)<.001 && fabs(y+selection.origin.y)<.001,
              "handles follow the clipped polygon in a rotated view");
        selection.sx=2;
        v2l p{};
        check(sel_transformed_point(&selection,{5,5},1,0,&p) && p==v2l{10,10}
              && sel_transformed_point(&selection,{-5,5},1,0,&p) && p==v2l{-5,5},
              "nonuniform scaling follows the handle axes");
        selection.sx=1;
        sel_deselect(&milton);
        milton.view=nullptr;
        stroke.mask=nullptr;
        stroke.flags=0;
    }
    // Strokes near the bridge between separate outlines are neither picked nor sliced.
    lasso_rect(-10, -10, 10, 10, SelLasso_REPLACE);
    lasso_rect(40, 40, 50, 50, SelLasso_ADD);
    bridges = selection.region ? sel_polygon_bridges(selection.region->points, selection.region->count) : NULL;
    i64 bridge = -1;
    for ( i64 e = 0; bridges && e < selection.region->count && bridge < 0; ++e ) { if ( bridges[e] ) { bridge = e; } }
    free(bridges);
    check(bridge >= 0, "a separate area has a bridge edge");
    if ( bridge >= 0 ) {
        v2l b0 = selection.region->points[bridge];
        v2l b1 = selection.region->points[(bridge + 1) % selection.region->count];
        double bx = (double)(b1.x - b0.x), by = (double)(b1.y - b0.y);
        double len = sqrt(bx * bx + by * by);
        v2l mid = {(b0.x + b1.x) / 2, (b0.y + b1.y) / 2};
        i64 nx = (i64)floor(-by / len * 3 + 0.5), ny = (i64)floor(bx / len * 3 + 0.5);
        v2l across_pts[] = {{mid.x - nx, mid.y - ny}, {mid.x + nx, mid.y + ny}};
        v2l inside_far_pts[] = {{44, 45}, {46, 45}};
        reset(&layer->strokes);
        stroke.mask = NULL;
        stroke.brush.radius = 1;
        stroke.points = across_pts;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        push(&layer->strokes, stroke);
        stroke.points = inside_far_pts;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        push(&layer->strokes, stroke);
        for ( int whole = 1; whole >= 0; --whole ) {
            settings.lasso_whole = whole;
            sel_pick_from_region(&milton);
            check(selection.active && selection.n == 1 && layer->strokes.count == 2
                  && get(&layer->strokes, selection.items[0].index)->points == inside_far_pts,
                  whole ? "whole mode ignores strokes crossing the bridge" : "sliced mode does not cut along the bridge");
            sel_deselect(&milton);
        }
    }

    // The lasso stays armed after each outline, and modifiers only apply outside Ctrl+T.
    {
        CanvasView view = {};
        view.scale = 1;
        MiltonGui gui = {};
        gui.scale = 0.01f;
        PlatformState platform = {};
        milton.view = &view;
        milton.gui = &gui;
        milton.platform = &platform;
        milton.current_mode = MiltonMode::PEN;
        auto tick = [&](bool down, const v2l* sample, int flags = 0) {
            MiltonInput input = {};
            input.input_count = sample ? 1 : 0;
            input.flags = flags;
            if ( sample ) {
                input.points[0] = *sample;
                platform.pointer = {(i32)sample->x, (i32)sample->y};
            }
            platform.is_pointer_down = down;
            return selection_tick(&milton, &input);
        };
        auto drag = [&](v2l a, v2l b, SDL_Keymod mods) {
            SDL_SetModState(mods);
            v2l corners[] = {a, {b.x, a.y}, b, {a.x, b.y}};
            for ( int i = 0; i < 4; ++i ) { tick(true, &corners[i]); }
            tick(false, NULL, MiltonInputFlags_END_STROKE | MiltonInputFlags_PRIMARY_RELEASE);
            SDL_SetModState(SDL_KMOD_NONE);
        };
        auto canvas_at = [&](i64 x, i64 y) {
            v2l c = {};
            try_raster_to_canvas_with_scale(&view, v2l{x, y}, view.scale, &c);
            return c;
        };
        auto raster_contains = [&](i64 x, i64 y) { return contains(canvas_at(x, y).x, canvas_at(x, y).y); };
        settings.lasso_whole = true;
        selection.region = selection.region_orig = NULL;
        selection_command(&milton, SelCmd_ARM_LASSO);
        tick(false, NULL);
        selection_command(&milton, SelCmd_ARM_LASSO);
        tick(false, NULL);
        check(selection.armed, "the lasso hotkey only activates the lasso");
        {
            i64 history = canvas.history.count;
            v2l corners[] = {{10, 10}, {30, 10}, {30, 30}, {10, 30}};
            for ( int i = 0; i < 3; ++i ) { tick(true, &corners[i]); }
            for ( int i = 0; i < 120; ++i ) { tick(true, NULL); }
            tick(false, NULL, MiltonInputFlags_IMGUI_GRABBED_INPUT);
            tick(false, NULL, MiltonInputFlags_END_STROKE | MiltonInputFlags_CLICKUP);
            check(selection_tracing_lasso(&milton) && selection.lasso.count == 3
                  && !selection.region && canvas.history.count == history,
                  "pausing and non-primary releases keep the outline pending");
            tick(true, &corners[3]);
            tick(false, NULL, MiltonInputFlags_PRIMARY_RELEASE);
            check(!selection_tracing_lasso(&milton) && raster_contains(13, 26)
                  && canvas.history.count == history + 1, "only lift commits the continued lasso");
            StrokeMask* previous = selection.region;
            for ( int i = 0; i < 3; ++i ) { tick(true, &corners[i]); }
            tick(false, NULL, MiltonInputFlags_FOCUS_LOST | MiltonInputFlags_END_STROKE);
            check(selection.armed && !selection_tracing_lasso(&milton) && selection.region == previous
                  && canvas.history.count == history + 1, "losing focus discards the pending path");
            selection_undo_op(&milton);
        }
        drag(v2l{10, 10}, v2l{30, 30}, SDL_KMOD_NONE);
        check(selection.armed && raster_contains(20, 20) && !raster_contains(35, 35),
              "the lasso stays armed after an outline");
        drag(v2l{20, 20}, v2l{40, 40}, SDL_KMOD_LSHIFT);
        check(selection.armed && raster_contains(15, 15) && raster_contains(35, 35), "Shift+drag adds");
        drag(v2l{22, 22}, v2l{28, 28}, SDL_KMOD_LALT);
        check(selection.armed && !raster_contains(25, 25) && raster_contains(15, 15) && raster_contains(35, 35),
              "Alt+drag removes");
        drag(v2l{50, 50}, v2l{70, 70}, SDL_KMOD_NONE);
        check(raster_contains(60, 60) && !raster_contains(15, 15), "a plain drag replaces the area");

        v2l c = canvas_at(60, 60);
        v2l target_pts[] = {{c.x - 1, c.y}, {c.x + 1, c.y}};
        reset(&layer->strokes);
        stroke.points = target_pts;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        push(&layer->strokes, stroke);
        StrokeMask* before = selection.region;
        selection_command(&milton, SelCmd_TRANSFORM);
        tick(false, NULL);
        check(selection.xform_mode && !selection.armed, "Ctrl+T suspends the lasso");
        SDL_SetModState(SDL_KMOD_LSHIFT);
        v2l grab = {60, 60}, moved_to = {64, 60};
        tick(true, &grab);
        check(selection.state == SelState_XFORM_DRAG, "Shift+drag during Ctrl+T transforms instead of adding");
        tick(true, &moved_to);
        tick(false, NULL, MiltonInputFlags_END_STROKE);
        SDL_SetModState(SDL_KMOD_NONE);
        check(selection.xform_mode && selection.region != before, "the transform moved the area");
        selection_command(&milton, SelCmd_COMMIT);
        tick(false, NULL);
        check(!selection.xform_mode && selection.armed, "the lasso resumes after Ctrl+T");
        selection_command(&milton, SelCmd_DESELECT);
        tick(false, NULL);
        check(!selection.region && selection.armed, "Ctrl+D clears the area but keeps the lasso");
        {
            // Area edits are undoable steps, and undo keeps the lasso active.
            selection_prepare_history(&milton);
            check(selection_undo_op(&milton) && selection.region && raster_contains(62, 60) && selection.armed,
                  "undo after Ctrl+D restores the area");
            check(selection_undo_op(&milton) && selection.region == before,
                  "undoing the transform restores the area it moved");
            check(selection_undo_op(&milton) && raster_contains(15, 15) && raster_contains(35, 35)
                  && !raster_contains(25, 25) && !raster_contains(60, 60),
                  "undo reverts a replacing outline");
            check(selection_undo_op(&milton) && raster_contains(25, 25), "undo reverts a removal");
            check(selection_undo_op(&milton) && raster_contains(20, 20) && !raster_contains(35, 35),
                  "undo reverts an addition");
            check(selection_undo_op(&milton) && !selection.region, "undo reverts the first outline");
            for ( int i = 0; i < 6; ++i ) { selection_redo_op(&milton); }
            check(!selection.region && selection.armed && selection.redo.count == 0,
                  "redo replays the area edits");
        }
        {
            CanvasView original = view;
            view.screen_size = {100, 80};
            view.scale = 4096;
            view.pan_center = {1LL << 55, -(1LL << 55)};
            view.angle = 0.47f;
            view.flipped = true;
            MiltonInput key = {};
            binding_dispatch_action(Action_SELECT_INVERT, &key, &milton, {});
            check(selection.pending == SelCmd_NONE, "invert without a selection does nothing");
            drag({-10, 10}, {40, 60}, SDL_KMOD_NONE);
            drag({10, 20}, {30, 40}, SDL_KMOD_LALT);
            StrokeMask* initial = selection.region;
            binding_dispatch_action(Action_SELECT_INVERT, &key, &milton, {});
            tick(false, NULL);
            check(selection.armed && raster_contains(90, 70) && raster_contains(20, 30)
                  && !raster_contains(35, 50) && !raster_contains(-5, 20) && !raster_contains(102, 40),
                  "invert clips to a rotated, mirrored view and selects holes");
            StrokeMask* inverse = selection.region;
            check(selection_undo_op(&milton) && selection.region == initial
                  && selection_redo_op(&milton) && selection.region == inverse,
                  "invert is one undoable region edit");
            selection_command(&milton, SelCmd_INVERT);
            tick(false, NULL);
            check(raster_contains(35, 50) && !raster_contains(20, 30) && !raster_contains(90, 70)
                  && !raster_contains(-5, 20), "inverting twice keeps only the original visible area");
            drag({0, 0}, {100, 80}, SDL_KMOD_NONE);
            selection_command(&milton, SelCmd_INVERT);
            tick(false, NULL);
            check(!selection.region, "inverting the entire view clears the selection");
            view = original;
        }
        {
            // Lasso outlines use the brush position filter, so pointer jitter is damped.
            u32 saved_flags = milton.flags;
            f32 saved_smoothing = settings.position_smoothing;
            milton.flags |= MiltonStateFlags_BRUSH_SMOOTHING;
            settings.position_smoothing = 0.5f;
            for ( int i = 0; i < 24; ++i ) {
                v2l p = {100 + i * 4, (i & 1) ? 106 : 100};
                tick(true, &p);
            }
            i64 y0 = canvas_at(100, 100).y, raw_span = canvas_at(100, 106).y - y0, max_dev = 0;
            for ( i64 i = 1; i < selection.lasso.count; ++i ) {
                max_dev = max(max_dev, selection.lasso.data[i].y - y0);
            }
            check(selection.state == SelState_LASSO && selection.lasso.count > 3 && max_dev < raw_span * 3 / 4,
                  "lasso points are smoothed like brush strokes");
            tick(false, NULL, MiltonInputFlags_END_STROKE | MiltonInputFlags_PRIMARY_RELEASE);

            settings.position_smoothing = 1.0f;
            v2l raw_start = {100, 100}, raw_next = {104, 106};
            tick(true, &raw_start);
            tick(true, &raw_next);
            check(selection.state == SelState_LASSO && selection.lasso.count == 2
                  && selection.lasso.data[1] == canvas_at(raw_next.x, raw_next.y),
                  "zero position smoothing records raw lasso points");
            tick(false, NULL, MiltonInputFlags_END_STROKE | MiltonInputFlags_PRIMARY_RELEASE);
            milton.flags = saved_flags;
            settings.position_smoothing = saved_smoothing;
        }
        selection_command(&milton, SelCmd_CANCEL);
        tick(false, NULL);
        check(!selection.armed, "Esc leaves the lasso");

        // Ctrl+drag on an area behaves like Ctrl+T followed by a gizmo drag.
        selection_command(&milton, SelCmd_ARM_LASSO);
        tick(false, NULL);
        drag(v2l{50, 50}, v2l{70, 70}, SDL_KMOD_NONE);
        before = selection.region;
        SDL_SetModState(SDL_KMOD_LCTRL);
        tick(true, &grab);
        check(selection.xform_mode && selection.state == SelState_XFORM_DRAG && !selection.armed,
              "Ctrl+drag starts a transform drag");
        tick(true, &moved_to);
        tick(false, NULL, MiltonInputFlags_END_STROKE);
        SDL_SetModState(SDL_KMOD_NONE);
        check(selection.xform_mode && selection.region != before, "Ctrl+drag moved the area");
        selection_command(&milton, SelCmd_COMMIT);
        tick(false, NULL);
        check(!selection.xform_mode && selection.armed, "the lasso resumes after a Ctrl+drag transform");
        drag(v2l{100, 100}, v2l{120, 120}, SDL_KMOD_NONE);
        SDL_SetModState(SDL_KMOD_LCTRL);
        v2l empty_grab = {110, 110};
        b32 consumed = tick(true, &empty_grab);
        consumed = consumed && tick(true, &empty_grab);
        check(consumed && !selection.xform_mode && selection.state == SelState_IDLE,
              "Ctrl+drag on an empty area does not paint or lasso");
        tick(false, NULL, MiltonInputFlags_END_STROKE);
        SDL_SetModState(SDL_KMOD_NONE);
        selection_command(&milton, SelCmd_CANCEL);
        tick(false, NULL);

        // Fill paints one hard stroke in the picker colour, clipped by the area, that follows Ctrl+T.
        auto covers = [](const Stroke* st, Rect b) {
            v2l a = st->points[0], e = st->points[1];
            double dx = (double)(e.x - a.x), dy = (double)(e.y - a.y), len2 = dx * dx + dy * dy;
            v2l corners[] = {{b.left, b.top}, {b.right, b.top}, {b.left, b.bottom}, {b.right, b.bottom}};
            for ( v2l c : corners ) {
                double px = (double)(c.x - a.x), py = (double)(c.y - a.y);
                double t = len2 > 0 ? (px * dx + py * dy) / len2 : 0.0;
                t = t < 0 ? 0 : t > 1 ? 1 : t;
                double ox = px - t * dx, oy = py - t * dy;
                if ( sqrt(ox * ox + oy * oy) > (double)st->brush.radius - 2 ) { return false; }
            }
            return true;
        };
        reset(&layer->strokes);
        selection_command(&milton, SelCmd_DESELECT);
        tick(false, NULL);
        reset(&canvas.history);
        selection_command(&milton, SelCmd_FILL);
        tick(false, NULL);
        check(layer->strokes.count == 0 && selection.toast_n == -9 && canvas.history.count == 0,
              "fill without an area only warns");
        gui.picker.data.hsv = {0, 1, 1};
        settings.fill_opacity = 0.5f;
        settings.fill_preserve_opacity = 1;
        selection_command(&milton, SelCmd_ARM_LASSO);
        tick(false, NULL);
        drag(v2l{10, 10}, v2l{70, 25}, SDL_KMOD_NONE);
        StrokeMask* area = selection.region;
        i64 history_before_fill = canvas.history.count;
        MiltonInput hotkey = {};
        hotkey.mode_to_set = MiltonMode::MODE_COUNT;
        binding_dispatch_action(Action_MODE_FILL, &hotkey, &milton, {});
        check(hotkey.mode_to_set == MiltonMode::MODE_COUNT && selection.pending == SelCmd_FILL,
              "the fill hotkey fills without changing the tool");
        tick(false, NULL);
        Stroke* filled = layer->strokes.count == 1 ? get(&layer->strokes, 0) : NULL;
        check(filled && area && filled->flags == (StrokeFlag_FILL | StrokeFlag_PRESERVE_OPACITY) && filled->mask == area && filled->num_points == 2
              && fabsf(filled->brush.color.r - 0.5f) < 1e-4f && filled->brush.color.g == 0
              && fabsf(filled->brush.color.a - 0.5f) < 1e-4f && filled->brush.hardness == k_max_hardness
              && covers(filled, area->bounds) && canvas.history.count == history_before_fill + 1
              && peek(&canvas.history)->type == HistoryElement_STROKE_ADD && selection.region == area && selection.armed,
              "fill adds one clipped stroke covering the area and keeps the area");
        settings.lasso_whole = false;
        selection_command(&milton, SelCmd_TRANSFORM);
        tick(false, NULL);
        check(selection.xform_mode && selection.n == 1 && layer->strokes.count == 1,
              "sliced Ctrl+T picks a fill whole instead of cutting it");
        selection.sy *= 3;
        selection.theta += 0.5;
        check(sel_apply(&milton), "apply fill transform");
        filled = get(&layer->strokes, 0);
        check(filled->mask == selection.region && covers(filled, selection.region->bounds),
              "a transformed fill still covers its transformed area");
        selection_command(&milton, SelCmd_COMMIT);
        tick(false, NULL);
        settings.lasso_whole = true;
        selection_command(&milton, SelCmd_CANCEL);
        tick(false, NULL);
        milton.view = NULL;
        milton.gui = NULL;
        milton.platform = NULL;
    }

    selection_reset(&milton);
    for ( i64 i = 0; i < canvas.masks.count; ++i ) { stroke_mask_free(canvas.masks[i]); }
    release(&canvas.masks);
    release(&selection.lasso);
    release(&selection.undo);
    release(&selection.redo);
    release(&canvas.history);
    release(&canvas.redo_stack);
    arena_free(&canvas.arena);
    free(layer);
    fprintf(passed ? stdout : stderr, "Selection mask area, transform and undo: %s\n", passed ? "passed" : "FAILED");
    return passed;
}


static bool
test_selection_export_mask()
{
    CanvasView view = {};
    view.screen_size = {6, 6};
    view.zoom_center = {3, 3};
    view.pan_center = {(i64)1 << 55, -((i64)1 << 55)};
    view.scale = 128;
    view.flipped = true;
    v2l outline[] = {
        {1, 1}, {5, 1}, {5, 5}, {1, 5}, {1, 1},
        {2, 2}, {4, 2}, {4, 4}, {2, 4}, {2, 2}
    };
    for ( v2l& point : outline ) { point = raster_to_canvas(&view, point); }
    StrokeMask* mask = stroke_mask_create(outline, array_count(outline));
    if ( !mask ) { return false; }

    Rect bounds = {};
    bool passed = selection_export_bounds(&view, mask, &bounds)
               && bounds.left == 1 && bounds.right == 5 && bounds.top == 1 && bounds.bottom == 5;
    u8 pixels[6 * 6 * 4];
    memset(pixels, 255, sizeof(pixels));
    selection_clip_export(&view, mask, rect_from_xywh(0, 0, 6, 6), {6, 6}, pixels, {});
    for ( int y = 0; y < 6; ++y ) {
        for ( int x = 0; x < 6; ++x ) {
            bool in_outline = x >= 1 && x < 5 && y >= 1 && y < 5;
            bool in_hole = x >= 2 && x < 4 && y >= 2 && y < 4;
            u8 expected = in_outline && !in_hole ? 255 : 0;
            for ( int channel = 0; channel < 4; ++channel ) {
                passed &= pixels[(y * 6 + x) * 4 + channel] == expected;
            }
        }
    }
    stroke_mask_free(mask);
    if ( !passed ) { fprintf(stderr, "Selected area export bounds or clipping failed.\n"); }
    return passed;
}
