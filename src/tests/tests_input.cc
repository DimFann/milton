
#if MILTON_HARDWARE_BRUSH_CURSOR
static bool
test_brush_cursor()
{
    if ( !SDL_Init(SDL_INIT_VIDEO) ) {
        fprintf(stderr, "Native cursor SDL initialization failed: %s\n", SDL_GetError());
        return false;
    }
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Native cursor FAILED: %s\n", message); passed = false; }
    };
    auto alpha = [](SDL_Surface* surface, int dx, int dy) {
        int x = surface->w / 2 + dx, y = surface->h / 2 + dy;
        u32 pixel = ((u32*)((u8*)surface->pixels + y * surface->pitch))[x];
        u8 r, g, b, a;
        SDL_GetRGBA(pixel, SDL_GetPixelFormatDetails(surface->format), NULL, &r, &g, &b, &a);
        return a;
    };
    SDL_Surface* circle = brush_cursor_surface(12, 0, 1, 0);
    check(circle != NULL, "round outline must allocate");
    if ( circle ) {
        check(alpha(circle, 12, 0) == 255 && alpha(circle, 0, 12) == 255
              && alpha(circle, 0, 0) == 0 && alpha(circle, 14, 0) == 0,
              "round outline must surround a transparent center at the brush radius");
        SDL_DestroySurface(circle);
    }
    for ( int angle = 0; angle <= 90; angle += 90 ) {
        SDL_Surface* rectangle = brush_cursor_surface(12, 1, 0.25f, (float)angle);
        check(rectangle != NULL, "rectangular outline must allocate");
        if ( rectangle ) {
            check((angle == 0
                       ? alpha(rectangle, 0, 3) == 255 && alpha(rectangle, 0, 8) == 0
                       : alpha(rectangle, 3, 0) == 255 && alpha(rectangle, 8, 0) == 0),
                  "rectangular outline must retain aspect and rotation");
            SDL_DestroySurface(rectangle);
        }
    }
    PlatformState platform = {};
    SDL_Cursor* original_cursor = SDL_GetCursor();
    platform.cursor_brush = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
    check(platform.cursor_brush != NULL, "fallback tip must be available");
    if ( platform.cursor_brush ) {
        platform_update_brush_cursor(&platform, 24, 1, 0.5f, 35);
        SDL_Cursor* outline = platform.cursor_brush_outline;
        check(outline != NULL, "shaped outline must create a native cursor");
        platform.pointer = {140, 180};
        platform_update_brush_cursor(&platform, 24, 1, 0.5f, 35);
        check(platform.cursor_brush_outline == outline, "pointer movement must not rebuild cursor resources");
        platform_update_brush_cursor(&platform, 1000, 1, 0.5f, 35);
        check(!platform.cursor_brush_outline, "oversized brushes must retain the native tip and canvas footprint");
        platform_update_brush_cursor(&platform, 12, 0, 1, 0);
        check(platform.cursor_brush_outline != NULL, "returning to a normal brush must restore the native outline");
        Milton milton = {};
        MiltonSettings settings = {};
        milton.settings = &settings;
        milton.platform = &platform;
        milton.current_mode = MiltonMode::PEN;
        milton.brushes[BrushEnum_PEN].shape = BrushShape_RECTANGLE;
        platform_set_drawing_cursor(&milton);
        check(SDL_CursorVisible() && SDL_GetCursor() == platform.cursor_brush_outline,
              "a rectangular brush must show its native outline");
        platform.tablet.proximity = true;
        platform_set_drawing_cursor(&milton);
        check(!SDL_CursorVisible() && !platform_update_brush_cursor(&platform, 12, 0, 1, 0),
              "hovering pen must keep the brush on the canvas after lift");
        platform.tablet.proximity = false;
        platform_set_drawing_cursor(&milton);
        check(SDL_CursorVisible() && SDL_GetCursor() == platform.cursor_brush_outline,
              "leaving pen proximity must restore the native mouse outline");
        milton.brushes[BrushEnum_PEN].shape = BrushShape_BRISTLE;
        platform_set_drawing_cursor(&milton);
        check(!SDL_CursorVisible(),
              "bristle preview must hide the previous native brush outline");
        milton.brushes[BrushEnum_PEN].shape = BrushShape_RECTANGLE;
        platform_set_drawing_cursor(&milton);
        check(SDL_CursorVisible() && SDL_GetCursor() == platform.cursor_brush_outline,
              "switching back must restore the native outline");
        SDL_Cursor* open = create_icon_cursor(g_icon_hand_open_png, sizeof(g_icon_hand_open_png), 1.0f);
        SDL_Cursor* closed = create_icon_cursor(g_icon_hand_closed_png, sizeof(g_icon_hand_closed_png), 1.0f);
        check(open && closed, "both pan icons must load as native cursors");
        const SDL_Keymod mods = SDL_GetModState();
        SDL_SetModState(SDL_KMOD_NONE);
        g_icon_textures[GuiIcon_HAND_OPEN] = 11;
        g_icon_textures[GuiIcon_HAND_CLOSED] = 12;
        for ( int pen = 0; pen <= 1; ++pen ) {
            platform.tablet.proximity = pen;
            platform.is_space_down = true;
            auto check_hand = [&](GuiIcon expected, SDL_Cursor* cursor, GLuint texture) {
                GuiIcon icon = pan_cursor_icon(&milton);
                check(icon == expected, "pan cursor must follow contact state");
                if ( icon != expected ) { return; }
                CursorOverlay overlay;
                overlay.select(platform, cursor, TabletCursor::Icon, icon);
                check(pen ? overlay.shape == TabletCursor::Icon && g_icon_textures[overlay.icon] == texture
                              && !SDL_CursorVisible()
                          : overlay.shape == TabletCursor::Hidden && SDL_CursorVisible() && SDL_GetCursor() == cursor,
                      "only the pen uses a hand overlay independent of the mouse");
            };
            check_hand(GuiIcon_HAND_OPEN, open, 11);
            platform.is_pointer_down = true;
            panning_update(&platform, false);
            check_hand(GuiIcon_HAND_CLOSED, closed, 12);
            platform.is_pointer_down = false;
            panning_update(&platform, false);
            check_hand(GuiIcon_HAND_OPEN, open, 11);
            platform.is_space_down = false;
            check(pan_cursor_icon(&milton) == GuiIcon_COUNT, "Space release restores the tool");
        }
        platform.is_space_down = true;
        SDL_SetModState(SDL_KMOD_LCTRL);
        check(pan_cursor_icon(&milton) == GuiIcon_COUNT, "Ctrl+Space reserves the zoom cursor");
        SDL_SetModState(mods);
        ImGuiContext* context = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = NULL;
        io.DisplaySize = ImVec2(800, 600);
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        io.AddMousePosEvent(20, 20);
        ImGui::NewFrame();
        MiltonGui gui = {};
        gui.scale = 1;
        gui_picker_from_rgb(&gui.picker, v3f{1, 0, 0});
        platform.pointer = {500, 400};
        g_icon_textures[GuiIcon_MEMBRANE] = 13;
        auto verify_tip = [&](TabletCursor shape, GuiIcon icon = GuiIcon_COUNT) {
            CursorOverlay overlay;
            platform.tablet.proximity = true;
            overlay.select(platform, open, shape, icon);
            check(overlay.shape == shape && !SDL_CursorVisible(), "pen hides the native cursor");
            ImDrawList* draw = ImGui::GetForegroundDrawList();
            const int first = draw->VtxBuffer.Size;
            draw_tablet_cursor(overlay, platform.pointer, &gui);
            check(draw->VtxBuffer.Size > first, "tablet cursor must draw visible geometry");
            bool red = false;
            for ( int i = first; i < draw->VtxBuffer.Size; ++i ) {
                const ImDrawVert& v = draw->VtxBuffer[i];
                check(fabsf(v.pos.x - 500) < 40 && fabsf(v.pos.y - 400) < 40,
                      "tablet cursor must follow the tip independently of the mouse");
                red |= v.col == IM_COL32(255, 0, 0, 255);
            }
            check(red == (shape == TabletCursor::Eyedropper), "only eyedropper includes sampled red swatch");
            platform.tablet.proximity = false;
            overlay.select(platform, open, shape, icon);
            check(overlay.shape == TabletCursor::Hidden && SDL_CursorVisible() && SDL_GetCursor() == open,
                  "leaving pen proximity restores the native cursor");
        };
        verify_tip(TabletCursor::Arrow);
        verify_tip(TabletCursor::Move);
        verify_tip(TabletCursor::Crosshair);
        verify_tip(TabletCursor::Eyedropper);
        verify_tip(TabletCursor::Icon, GuiIcon_MEMBRANE);
        verify_tip(TabletCursor::Icon, GuiIcon_HAND_OPEN);
        verify_tip(TabletCursor::Icon, GuiIcon_HAND_CLOSED);
        ImGui::EndFrame();
        ImGui::DestroyContext(context);
        g_icon_textures[GuiIcon_MEMBRANE] = 0;
        g_icon_textures[GuiIcon_HAND_OPEN] = g_icon_textures[GuiIcon_HAND_CLOSED] = 0;
        cursor_set_and_show(original_cursor);
        if ( open ) { SDL_DestroyCursor(open); }
        if ( closed ) { SDL_DestroyCursor(closed); }
        if ( platform.cursor_brush_outline ) { SDL_DestroyCursor(platform.cursor_brush_outline); }
        SDL_DestroyCursor(platform.cursor_brush);
    }
    fprintf(passed ? stdout : stderr, "Native brush cursor shape, rotation, caching and oversized fallback: %s\n",
            passed ? "passed" : "FAILED");
    SDL_Quit();
    return passed;
}
#endif

static bool
test_long_segment_precision()
{
    if ( !SDL_Init(SDL_INIT_VIDEO) ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 128;
    SDL_Window* window = SDL_CreateWindow("Long segment precision", size, size,
                                           SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize long segment OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DestroyContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    CanvasView* view = milton.view;
    view->scale = 4;
    view->pan_center = {};
    RenderBackend* r = milton.renderer;
    bool passed = gpu_init(r, view, &milton.gui->picker);
    if ( !passed ) {
        fprintf(stderr, "Cannot initialize long segment renderer\n");
        arena_free(&milton.root_arena);
        SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    gpu_resize(r, view);
    gpu_update_canvas(r, milton.canvas, view);
    glViewport(0, 0, size, size);
    Layer* layer = milton.canvas->working_layer;
    v2l points[] = {{-4096, -4093}, {4096, 4099}};
    f32 pressure[] = {1, 1};
    Stroke stroke = {};
    stroke.points = points;
    stroke.pressures = pressure;
    stroke.num_points = 2;
    stroke.layer_id = layer->id;
    stroke.brush = default_brush();
    stroke.brush.radius = 20;
    stroke.brush.pressure_size = 0;
    stroke.brush.color = to_premultiplied(v3f{0.8f, 0.3f, 0.2f}, 1);
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    Stroke* saved = layer::layer_push_stroke(layer, stroke);
    u8 reference[size * size * 4] = {};
    u8 actual[size * size * 4] = {};
    auto render = [&](u8* pixels) {
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                    &milton.working_stroke, 0, 0, size, size);
        gpu_render_canvas(r, 0, 0, size, size, 0);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    int worst = 0;
    size_t differences = 0;
    for ( int test = 0; test < 6; ++test ) {
        view->angle = test == 0 || test >= 4 ? 0.0f : test * 0.17f;
        view->flipped = test == 2;
        view->scale = test == 3 ? 8 : 4;
        view->pan_center = test == 0 || test >= 4 ? v2l{0, 0} : v2l{64, -32};
        gpu_update_canvas(r, milton.canvas, view);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-4096, -4093};
        points[1] = {4096, 4099};
        if ( test == 4 ) { points[0] = {-28, -25}; }
        if ( test == 5 ) { points[1] = {28, 31}; }
        saved->bounding_rect = bounding_box_for_stroke(saved);
        list_refresh_bounds(layer);
        render(reference);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-5000000000LL, -4999999997LL};
        points[1] = {5000000000LL, 5000000003LL};
        if ( test == 4 ) { points[0] = {-28, -25}; }
        if ( test == 5 ) { points[1] = {28, 31}; }
        saved->bounding_rect = bounding_box_for_stroke(saved);
        list_refresh_bounds(layer);
        render(actual);
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            int delta = abs((int)actual[i] - (int)reference[i]);
            worst = max(worst, delta);
            differences += delta > 2;
        }
    }
    RenderElement* element = get_render_element(saved->render_handle);
    i64 old_extent = element->precision_clip_extent;
    u64 old_revision = element->revision;
    view->zoom_center.x += 6000;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    element = get_render_element(saved->render_handle);
    bool recooked = old_extent > 0 && element->precision_clip_extent > old_extent
                    && element->revision != old_revision;
    view->angle = 0;
    view->flipped = 0;
    view->pan_center = {};
    view->zoom_center = {size / 2, size / 2};
    view->scale = 4194304;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    element = get_render_element(saved->render_handle);
    bool initially_uncut = element->precision_clip_extent == 0;
    old_revision = element->revision;
    view->scale = 4;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    element = get_render_element(saved->render_handle);
    bool zoom_recooked = initially_uncut && element->precision_clip_extent > 0
                         && element->revision != old_revision;
    ClippedSegment clipped;
    saved->flags = StrokeFlag_ERASER;
    bool supported = gpu_clip_segment(r, saved, 0, &clipped);
    saved->flags = StrokeFlag_BLUR;
    supported &= gpu_clip_segment(r, saved, 0, &clipped);
    saved->flags = StrokeFlag_DISTANCE_TO_OPACITY;
    supported &= gpu_clip_segment(r, saved, 0, &clipped);
    saved->flags = StrokeFlag_PRESSURE_TO_OPACITY;
    supported &= gpu_clip_segment(r, saved, 0, &clipped);
    saved->flags = 0;
    saved->brush.shape = BrushShape_RECTANGLE;
    saved->brush.shape_aspect = 0.25f;
    saved->brush.shape_axis_x = 1.0f;
    saved->brush.shape_axis_y = 0.0f;
    supported &= gpu_clip_segment(r, saved, 0, &clipped);
    f32 changing_angles[] = {0.0f, 0.3f};
    saved->angles = changing_angles;
    bool unsupported_unchanged = !gpu_clip_segment(r, saved, 0, &clipped);
    changing_angles[1] = changing_angles[0];
    supported &= gpu_clip_segment(r, saved, 0, &clipped);
    saved->angles = NULL;
    saved->brush.shape_axis_x = 0.5f;
    unsupported_unchanged &= !gpu_clip_segment(r, saved, 0, &clipped);
    saved->brush.shape_axis_x = 1.0f;
    saved->brush.shape_aspect = 0.01f;
    unsupported_unchanged &= !gpu_clip_segment(r, saved, 0, &clipped);
    saved->brush.shape = BrushShape_ROUND;
    pressure[1] = 0.5f;
    supported &= gpu_clip_segment(r, saved, 0, &clipped);
    pressure[1] = 1;
    saved->brush.alpha = 0.5f;
    supported &= gpu_clip_segment(r, saved, 0, &clipped);
    saved->brush.alpha = 1;
    pressure[0] = pressure[1] = 1.1f;
    unsupported_unchanged &= !gpu_clip_segment(r, saved, 0, &clipped);
    pressure[0] = pressure[1] = 1;
    unsupported_unchanged &= !gpu_clip_segment(r, saved, -1, &clipped);
    unsupported_unchanged &= !gpu_clip_segment(r, saved, 1, &clipped);
    i64 old_radius = saved->brush.radius;
    saved->brush.radius = (i64)r->scale * 1024 + 1;
    unsupported_unchanged &= !gpu_clip_segment(r, saved, 0, &clipped);
    saved->brush.radius = old_radius;
    view->angle = 0;
    view->flipped = 0;
    view->scale = 4;
    view->pan_center = {};
    view->zoom_center = {size / 2, size / 2};
    gpu_update_canvas(r, milton.canvas, view);
    r->tile_cache_unlimited = true;
    auto draw_tiles = [&](u8* pixels) {
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                    &milton.working_stroke, 0, 0, size, size);
        bool rendered = gpu_render_tile_cache(r, 0, 0, size, size);
        if ( rendered ) {
            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        }
        return rendered;
    };
    gpu_free_strokes(saved, 1, r);
    points[0] = {-4096, -4093}; points[1] = {4096, 4099};
    saved->bounding_rect = bounding_box_for_stroke(saved);
    list_refresh_bounds(layer);
    bool tile_ok = draw_tiles(reference);
    gpu_free_strokes(saved, 1, r);
    points[0] = {-5000000000LL, -4999999997LL}; points[1] = {5000000000LL, 5000000003LL};
    saved->bounding_rect = bounding_box_for_stroke(saved);
    list_refresh_bounds(layer);
    tile_ok = draw_tiles(actual) && tile_ok;
    int tile_worst = 0;
    for ( size_t i = 0; i < sizeof(actual); ++i ) {
        tile_worst = max(tile_worst, abs((int)actual[i] - (int)reference[i]));
    }
    r->disable_display_transitions = true;
    bool worker_ok = gpu_start_canvas_worker(r, window);
    int worker_worst = 0;
    if ( worker_ok ) {
        SDL_SetAtomicInt(&r->canvas_worker->disable_peripheral, 1);
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                    &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
        gpu_render(r, 0, 0, size, size);
        int generation = r->canvas_worker->requested_generation;
        u32 started = SDL_GetTicks();
        while ( SDL_GetAtomicInt(&r->canvas_worker->completed) != generation
                && (u32)(SDL_GetTicks() - started) < 10000 ) {
            SDL_PumpEvents();
            SDL_Delay(1);
        }
        worker_ok = SDL_GetAtomicInt(&r->canvas_worker->completed) == generation;
        if ( worker_ok ) {
            gpu_render(r, 0, 0, size, size);
            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, actual);
            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                worker_worst = max(worker_worst, abs((int)actual[i] - (int)reference[i]));
            }
        }
        gpu_stop_canvas_worker(r);
    }
    passed = worst <= 2 && recooked && zoom_recooked && supported && unsupported_unchanged && tile_ok && tile_worst <= 2
             && worker_ok && worker_worst <= 2
             && glGetError() == GL_NO_ERROR;
    fprintf(passed ? stdout : stderr, "Long segment precision: %s (%d LSB, %zu channels over 2 LSB)\n",
            passed ? "passed" : "FAILED", worst, differences);
    if ( !recooked ) { fprintf(stderr, "Long segment geometry did not recook for the expanded view\n"); }
    if ( !zoom_recooked ) { fprintf(stderr, "Long segment geometry did not recook when zooming in\n"); }
    if ( !supported ) { fprintf(stderr, "Supported round stroke was not precision-clipped\n"); }
    if ( !unsupported_unchanged ) { fprintf(stderr, "Ineligible stroke was precision-clipped\n"); }
    if ( !tile_ok || tile_worst > 2 ) { fprintf(stderr, "Long segment tile comparison failed: %d LSB\n", tile_worst); }
    if ( !worker_ok || worker_worst > 2 ) { fprintf(stderr, "Long segment worker comparison failed: %d LSB\n", worker_worst); }
    gpu_free_strokes(r, milton.canvas);
    gpu_release_data(r);
    arena_free(&milton.root_arena);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

