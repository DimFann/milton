static bool
test_membrane()
{
    bool passed = true;
    auto check = [&](bool ok, const char* message) {
        if ( !ok ) { fprintf(stderr, "Membrane FAILED: %s\n", message); passed = false; }
    };

    const MembraneGrid grid = {48, 32, {}};
    std::vector<u8> pixels(grid.size()*4, 255);
    auto paint = [&](i32 x, i32 y, u8 value) {
        memset(pixels.data() + 4*grid.index(x, y), value, 3);
    };
    const v3f white = {1, 1, 1};
    std::vector<u8> mask;
    for ( i32 x = 8; x <= 24; ++x ) { paint(x, 6, 0); paint(x, 24, 0); }
    for ( i32 y = 6; y <= 24; ++y ) { paint(8, y, 0); paint(24, y, 0); }
    check(membrane_select_pixels(grid, pixels.data(), white, {16, 16}, {}, 0, 0, 0, mask)
          && mask[grid.index(16, 16)] && !mask[grid.index(8, 16)], "click selects only the enclosed fill");
    check(!membrane_select_pixels(grid, pixels.data(), white, {2, 2}, {}, 0, 0, 0, mask),
          "outside background touching the viewport edge is rejected");
    paint(16, 6, 255);
    check(!membrane_select_pixels(grid, pixels.data(), white, {16, 16}, {}, 0, 0, 0, mask)
          && membrane_select_pixels(grid, pixels.data(), white, {16, 16}, {}, 1, 0, 0, mask),
          "bridging closes a narrow leak only when enabled");

    paint(16, 6, 0);
    for ( i32 x = 30; x < 39; ++x ) { paint(x, 15, 0); }
    const std::vector<SelOverlayPoint> path = {{4, 4}, {42, 4}, {42, 28}, {4, 28}};
    check(membrane_select_pixels(grid, pixels.data(), white, {}, path, 0, 0, 0, mask)
          && mask[grid.index(16, 16)] && mask[grid.index(35, 15)] && !mask[grid.index(27, 15)],
          "wrapping fills enclosed holes and keeps separated marks distinct");

    // The two pairs have identical spacing. Short islands leave too little contour
    // length to save by joining, while the long channel is worth spanning.
    const MembraneGrid wrap_grid = {80, 56, {}};
    const std::vector<u8> allowed(wrap_grid.size(), 1);
    std::vector<u8> wrap(wrap_grid.size(), 0);
    for ( i32 y = 7; y <= 45; ++y ) {
        for ( i32 x = 8; x <= 12; ++x ) {
            wrap[wrap_grid.index(x, y)] = 1;
            wrap[wrap_grid.index(x + 12, y)] = 1;
        }
    }
    for ( i32 y = 19; y <= 22; ++y ) {
        for ( i32 x = 46; x <= 50; ++x ) {
            wrap[wrap_grid.index(x, y)] = 1;
            wrap[wrap_grid.index(x + 12, y)] = 1;
        }
    }
    const auto artwork = wrap;
    membrane_tension_wrap(wrap_grid, allowed, 0, wrap);
    check(wrap == artwork, "zero tension hugs the artwork");
    membrane_tension_wrap(wrap_grid, allowed, 50, wrap);
    check(wrap[wrap_grid.index(16, 25)] && !wrap[wrap_grid.index(54, 20)] && !wrap[wrap_grid.index(34, 25)],
          "tension bridges deep channels while equally wide shallow gaps and open areas remain clear");

    std::vector<u8> creased(wrap_grid.size(), 0);
    for ( i32 y = 5; y <= 50; ++y ) {
        for ( i32 x = 8; x <= 72; ++x ) {
            const bool ear_crease = x >= 26 && x <= 29 && y <= 15;
            const bool chin_crease = x >= 53 && x <= 57 && y >= 42;
            const bool wide_bay = x >= 38 && x <= 50 && y <= 20;
            const bool enclosed_hole = x >= 16 && x <= 18 && y >= 26 && y <= 29;
            creased[wrap_grid.index(x, y)] = !(ear_crease || chin_crease || wide_bay || enclosed_hole);
        }
    }
    const auto before_pressure = creased;
    membrane_apply_outside_pressure(wrap_grid, allowed, 0, creased);
    check(creased == before_pressure, "zero outside pressure leaves the settled wrap unchanged");
    auto drawn_loop = allowed;
    drawn_loop[wrap_grid.index(26, 10)] = 0;
    membrane_apply_outside_pressure(wrap_grid, drawn_loop, 100, creased);
    check(creased[wrap_grid.index(27, 10)] && creased[wrap_grid.index(55, 46)]
          && !creased[wrap_grid.index(44, 11)] && !creased[wrap_grid.index(17, 27)]
          && !creased[wrap_grid.index(26, 10)] && !creased[wrap_grid.index(7, 25)],
          "outside pressure fills narrow exterior creases and respects wide bays, holes, and the drawn loop");
    for ( size_t i = 0; i < creased.size(); ++i ) {
        if ( before_pressure[i] && !creased[i] ) {
            check(false, "outside pressure preserves previously selected pixels");
            break;
        }
    }

    const MembraneGrid seam_grid = {160, 100, {}};
    std::vector<u8> seam_pixels(seam_grid.size()*4, 255);
    auto seam_ink = [&](i32 x, i32 y) { memset(seam_pixels.data() + 4*seam_grid.index(x, y), 0, 3); };
    for ( i32 x = 10; x <= 120; ++x ) {
        if ( x < 32 || x > 33 ) { seam_ink(x, 8); }
        seam_ink(x, 85);
    }
    for ( i32 y = 8; y <= 85; ++y ) { seam_ink(10, y); seam_ink(120, y); }
    const std::vector<SelOverlayPoint> seam_loop = {{2, 2}, {155, 2}, {155, 95}, {2, 95}};
    std::vector<u8> seam_mask;
    membrane_select_pixels(seam_grid, seam_pixels.data(), white, {}, seam_loop, 0, 0, 0, seam_mask);
    check(!seam_mask[seam_grid.index(60, 50)], "the unsealed break leaves the ink enclosure open");
    membrane_select_pixels(seam_grid, seam_pixels.data(), white, {}, seam_loop, 0, 0, 10, seam_mask);
    check(seam_mask[seam_grid.index(60, 50)] && !seam_mask[seam_grid.index(32, 5)]
          && !seam_mask[seam_grid.index(60, 86)] && !seam_mask[seam_grid.index(121, 85)],
          "low outside pressure seals a narrow break without rounding or expanding unrelated outside corners");

    // Exercise the bounded, coarser solve on a viewport-sized region.
    const MembraneGrid large_grid = {760, 500, {}};
    const std::vector<u8> large_allowed(large_grid.size(), 1);
    std::vector<u8> large(large_grid.size(), 0);
    for ( i32 y = 20; y < 480; ++y ) {
        large[large_grid.index(20, y)] = 1;
        large[large_grid.index(60, y)] = 1;
    }
    large[large_grid.index(740, 475)] = 1;
    membrane_tension_wrap(large_grid, large_allowed, 65, large);
    check(large[large_grid.index(40, 250)] && large[large_grid.index(740, 475)]
          && !large[large_grid.index(739, 475)] && !large[large_grid.index(500, 250)],
          "large wraps keep isolated strokes at pixel precision and leave large open areas clear");

    CanvasView view = {};
    view.scale = 16;
    view.screen_size = {grid.width, grid.height};
    view.zoom_center = {20, 15};
    view.pan_center = {(i64)1 << 45, -((i64)1 << 45)};
    view.angle = 0.37f;
    view.flipped = true;
    std::vector<v2l> outline;
    std::vector<SelOverlayPoint> projected;
    check(membrane_trace(&view, grid, mask, outline) && outline.size() >= 8
          && membrane_project(&view, outline.data(), (i32)outline.size(), projected)
          && membrane_rasterize(grid, projected) == mask,
          "multiple contours round-trip at deep coordinates in a rotated and flipped view");

    const MembraneGrid diagonal_grid = {60, 60, {}};
    std::vector<u8> diagonal(diagonal_grid.size());
    for ( i32 y = 0; y < diagonal_grid.height; ++y ) {
        for ( i32 x = 0; x < diagonal_grid.width; ++x ) {
            const bool diamond = abs(x - 28) + abs(y - 28) <= 20;
            diagonal[diagonal_grid.index(x, y)] = (diamond && !(x == 28 && y == 28)) || (x == 55 && y == 55);
        }
    }
    CanvasView fit_view = {};
    fit_view.scale = 256;
    fit_view.screen_size = {60, 60};
    std::vector<v2l> raster_outline, smooth_outline;
    std::vector<SelOverlayPoint> smooth_projected;
    check(membrane_trace(&fit_view, diagonal_grid, diagonal, raster_outline, 0)
          && membrane_trace(&fit_view, diagonal_grid, diagonal, smooth_outline, 50)
          && smooth_outline.size() < raster_outline.size() / 2
          && membrane_project(&fit_view, smooth_outline.data(), (i32)smooth_outline.size(), smooth_projected)
          && membrane_rasterize(diagonal_grid, smooth_projected) == diagonal,
          "default smoothness fits long diagonals while preserving holes and single-pixel islands");
    check(std::any_of(smooth_outline.begin(), smooth_outline.end(), [](v2l point) {
              return point.x % 256 != 0 || point.y % 256 != 0;
          }), "smoothed vertices are stored in canvas space at subpixel positions");
    ImVec2 projected_a, projected_b;
    check(sel_overlay_clip_canvas(&fit_view, {128, 128}, {512, 640}, 0,
                                  &projected_a, &projected_b, false) == SelOverlay_VISIBLE
          && projected_a.x == 0.5f && projected_a.y == 0.5f && projected_b.y == 2.5f,
          "the marquee projection preserves fractional raster coordinates");

    memset(pixels.data(), 255, pixels.size());
    for ( i32 x = 8; x <= 24; ++x ) { paint(x, 6, 0); paint(x, 24, 0); }
    for ( i32 y = 6; y <= 24; ++y ) { paint(8, y, 0); paint(24, y, 0); }
    Milton milton = {};
    milton_init(&milton, grid.width, grid.height, 1.0f, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    PlatformState platform = {};
    milton.platform = &platform;
    milton.current_mode = MiltonMode::MEMBRANE;
    milton.view->scale = 8;
    milton.view->background_color = white;
    RenderBackend renderer = {};
    renderer.sampling_view = *milton.view;
    renderer.sampling_pixels = pixels.data();
    milton.renderer = &renderer;
    auto click = [&](v2i point) {
        platform.pointer = point;
        MiltonInput input = {};
        input.flags = MiltonInputFlags_PRIMARY_PRESS | MiltonInputFlags_PRIMARY_RELEASE | MiltonInputFlags_END_STROKE;
        input.points[0] = VEC2L(point);
        input.input_count = 1;
        selection_tick(&milton, &input);
    };
    click({2, 2});
    check(!selection_region(&milton), "open background click leaves document selection empty");
    click({16, 16});
    StrokeMask* before = selection_region(&milton);
    check(before && before->bounds.left == raster_to_canvas(milton.view, {9, 7}).x,
          "a quick click creates a canvas-space marquee from the rendered frame");
    click({2, 2});
    check(selection_region(&milton) == before, "failed clicks preserve the previous marquee");

    if ( before ) {
        const Rect bounds = before->bounds;
        milton.view->scale = 4;
        milton.gui->membrane_step = 2;
        MiltonInput input = {};
        selection_command(&milton, SelCmd_MEMBRANE_GROW);
        selection_tick(&milton, &input);
        StrokeMask* grown = selection_region(&milton);
        check(grown && grown->bounds.left == bounds.left - 8 && grown->bounds.right == bounds.right + 8,
              "grow uses the new zoom and adjusts both sides");
        check(selection_undo_op(&milton) && selection_region(&milton) == before
              && selection_redo_op(&milton) && selection_region(&milton) == grown,
              "grow can be undone and redone");
        selection_command(&milton, SelCmd_MEMBRANE_SHRINK);
        selection_tick(&milton, &input);
        StrokeMask* shrunk = selection_region(&milton);
        check(shrunk && shrunk->bounds.left == bounds.left && shrunk->bounds.right == bounds.right,
              "shrink moves the edge inward by the same small amount");
    }
    for ( i32 x = 30; x < 39; ++x ) { paint(x, 15, 0); }
    renderer.sampling_view = *milton.view;
    MiltonInput drag = {};
    platform.is_pointer_down = true;
    drag.flags = MiltonInputFlags_PRIMARY_PRESS;
    drag.points[0] = {4, 4};
    drag.input_count = 1;
    selection_tick(&milton, &drag);
    check(milton.selection->state == SelState_LASSO, "the drag previews a path before committing");
    const v2l first = milton.selection->lasso.data[0];
    MiltonInput zoom = {};
    milton_enter_mode(&milton, MiltonMode::DRAG_ZOOM);
    selection_tick(&milton, &zoom);
    check(milton.selection->membrane_gesture, "temporary drag zoom leaves the active Membrane gesture intact");
    milton_leave_mode(&milton);
    milton.view->scale = 5;
    zoom.scale = -1;
    selection_tick(&milton, &zoom);
    check(milton.selection->membrane_gesture && milton.selection->lasso.count == 1
          && milton.selection->lasso.data[0] == first, "zoom preserves the canvas-space gesture");
    renderer.sampling_view = *milton.view;
    platform.is_pointer_down = false;
    drag.flags = MiltonInputFlags_PRIMARY_RELEASE | MiltonInputFlags_END_STROKE;
    drag.points[0] = {42, 4};
    drag.points[1] = {42, 28};
    drag.points[2] = {4, 28};
    drag.input_count = 3;
    selection_tick(&milton, &drag);
    StrokeMask* wrapped = selection_region(&milton);
    v2l ink_center, gap_center;
    check(wrapped && try_raster_to_canvas_f(milton.view, {35.5f, 15.5f}, &ink_center)
          && try_raster_to_canvas_f(milton.view, {27.5f, 16.5f}, &gap_center)
          && sel_mask_contains(wrapped, ink_center) && !sel_mask_contains(wrapped, gap_center)
          && milton.selection->state == SelState_IDLE, "drag commits the wrapped visible strokes to the marquee");

    selection_reset(&milton);
    for ( i64 i = 0; i < milton.canvas->masks.count; ++i ) { stroke_mask_free(milton.canvas->masks[i]); }
    release(&milton.canvas->masks);
    arena_free(&milton.root_arena);
    fprintf(passed ? stdout : stderr, "Membrane enclosures, gap bridging, wrapping, outside pressure and zoom-relative offsets: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}
