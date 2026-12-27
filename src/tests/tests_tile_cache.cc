test_tile_cache()
{
    setvbuf(stdout, NULL, _IONBF, 0);
    const int size = 768;
    const size_t bytes = (size_t)size * size * 4;
    if ( !SDL_Init(SDL_INIT_VIDEO) ) {
        fprintf(stderr, "Tile cache: cannot initialize SDL video: %s\n", SDL_GetError());
        return false;
    }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    SDL_Window* window = SDL_CreateWindow("Tile cache test", size, size,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Tile cache: cannot initialize OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DestroyContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }

    Milton milton = {};
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    RenderBackend* r = milton.renderer;
    CanvasView* view = milton.view;
    view->screen_size = {size, size};
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {0, 0};
    view->scale = 1024;
    view->angle = 0;
    view->flipped = 0;
    gui_anchor_picker_top_right(milton.gui, size);
    if ( !gpu_init(r, view, &milton.gui->picker) ) {
        fprintf(stderr, "Tile cache: cannot initialize renderer\n");
        arena_free(&milton.root_arena);
        SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    MiltonGLState startup_graphics = {};
    milton.gl = &startup_graphics;
    milton_resize_and_pan(&milton, {}, {size, size});
    milton.gl = NULL;
    bool startup_sized = r->width == size && r->height == size;
    gpu_resize(r, view);
    gpu_update_canvas(r, milton.canvas, view);
    gpu_update_brush_outline(r, -100, -100, 1);
    glViewport(0, 0, size, size);
    r->tile_cache_unlimited = true;
    r->disable_display_transitions = true;

    u8* tiled = (u8*)mlt_calloc(bytes, 1, "Tile cache test");
    u8* reference = (u8*)mlt_calloc(bytes, 1, "Tile cache test");
    u8* before = (u8*)mlt_calloc(bytes, 1, "Tile cache test");
    bool passed = true;
    i32 vertical_lines = 0, horizontal_lines = 0;
    bool grid_aligned = true;
    tile_visit_grid_lines(*view, [&](v2f a, v2f b) {
        if ( a.x == b.x ) {
            grid_aligned &= a.x == 128 + vertical_lines * 256;
            ++vertical_lines;
        } else {
            grid_aligned &= a.y == b.y && a.y == 128 + horizontal_lines * 256;
            ++horizontal_lines;
        }
    });
    if ( !grid_aligned || vertical_lines != 3 || horizontal_lines != 3 ) {
        fprintf(stderr, "Tile cache FAILED: debug grid alignment around the canvas origin.\n");
        passed = false;
    }
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) {
            fprintf(stderr, "Tile cache FAILED: %s\n", message);
            passed = false;
        }
    };
    check(startup_sized, "same-size startup must initialize renderer dimensions before the first frame");
    gpu_update_brush_outline(r, 100, 100, -1, BrushOutline_NO_FILL, {}, 1, 0.5f, 35);
    check(!r->brush_outline_visible, "a native cursor must suppress the stale GPU outline completely");
    gpu_update_brush_outline(r, -100, -100, 1);
    check(r->brush_outline_visible, "canvas footprint previews must remain available");
    gpu_update_brush_outline(r, -100, -100, -1);
    auto add = [&](Layer* layer, u32 flags, v3f color, float alpha, int radius,
                   v2l a, v2l b, float p0, float p1) {
        Stroke stroke = {};
        stroke.id = milton.canvas->stroke_id_count++;
        stroke.layer_id = layer->id;
        stroke.flags = flags;
        stroke.num_points = 2;
        stroke.points = arena_alloc_array(&milton.canvas->arena, 2, v2l);
        stroke.pressures = arena_alloc_array(&milton.canvas->arena, 2, f32);
        stroke.points[0] = raster_to_canvas(view, a);
        stroke.points[1] = raster_to_canvas(view, b);
        stroke.pressures[0] = p0;
        stroke.pressures[1] = p1;
        stroke.brush = default_brush();
        stroke.brush.radius = radius * view->scale;
        stroke.brush.alpha = alpha;
        stroke.brush.color = to_premultiplied(color, alpha);
        stroke.brush.pressure_opacity_min = 0.0f;
        stroke.brush.pressure_size = 0;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        layer::layer_push_stroke(layer, stroke);
    };
    auto clip = [&]() {
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                    &milton.working_stroke, 0, 0, size, size, ClipFlags_JUST_CLIP);
    };
    auto clip_scene = [&]() {
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                    &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
    };
    auto read = [&](u8* pixels) {
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    auto draw_tiles = [&](const char* label) {
        clip();
        bool rendered = gpu_render_tile_cache(r, 0, 0, size, size);
        check(rendered, label);
        if ( rendered ) { read(tiled); }
        return rendered;
    };
    auto compare = [&](const char* label) {
        clip();
        r->replay_valid = false;
        gpu_render_canvas(r, 0, 0, size, size, 1.0f, false);
        read(reference);
        int worst = 0;
        size_t worst_at = 0;
        for ( size_t i = 0; i < bytes; ++i ) {
            int diff = abs((int)tiled[i] - (int)reference[i]);
            if ( diff > worst ) { worst = diff; worst_at = i; }
        }
        fprintf(worst <= 2 ? stdout : stderr,
                "Tile cache %s: worst difference %d LSB at (%zu,%zu), channel %zu (tile %u, legacy %u)\n",
                label, worst, (worst_at / 4) % size, (worst_at / 4) / size, worst_at % 4,
                (unsigned)tiled[worst_at], (unsigned)reference[worst_at]);
        check(worst <= 2, label);
    };
    auto aligned = [&](const char* label) {
        if ( draw_tiles(label) ) { compare(label); }
    };
    auto changed = [&](const char* label) {
        check(memcmp(before, tiled, bytes) != 0, label);
    };

    // Keep the projected drawing identical while tile-local pans exceed signed 32-bit coordinates.
    Layer* zoom_layer = milton.canvas->working_layer;
    const v2l zoom_points[][2] = {{{40, 180}, {720, 230}}, {{60, 490}, {700, 530}}};
    for ( int i = 0; i < 2; ++i ) {
        add(zoom_layer, 0, {0, 0, 0}, 1, 12, zoom_points[i][0], zoom_points[i][1], 1, 1);
        Stroke* stroke = get(&zoom_layer->strokes, i);
        stroke->brush.shape = i == 0 ? BrushShape_ROUND : BrushShape_RECTANGLE;
        stroke->brush.shape_aspect = 0.5f;
        stroke->brush.shape_axis_x = 1;
        stroke->brush.shape_axis_y = 0;
        stroke->bounding_rect = bounding_box_for_stroke(stroke);
    }
    list_refresh_bounds(zoom_layer);
    aligned("zoomed-out baseline");
    memcpy(before, reference, bytes);
    const i64 zoom_scales[] = {1LL << 20, 1LL << 23, 1LL << 24};
    for ( i64 scale : zoom_scales ) {
        for ( int translated = 0; translated < 2; ++translated ) {
            gpu_clear_tile_cache(r);
            gpu_free_strokes(r, milton.canvas);
            view->scale = scale;
            view->pan_center = translated ? v2l{((i64)1 << 48) + 4*scale, -((i64)1 << 48) - 6*scale}
                                          : v2l{};
            for ( int i = 0; i < 2; ++i ) {
                Stroke* stroke = get(&zoom_layer->strokes, i);
                for ( int j = 0; j < 2; ++j ) {
                    stroke->points[j] = raster_to_canvas(view, zoom_points[i][j]);
                }
                stroke->brush.radius = 12 * scale;
                stroke->bounding_rect = bounding_box_for_stroke(stroke);
            }
            list_refresh_bounds(zoom_layer);
            gpu_update_canvas(r, milton.canvas, view);
            char label[128];
            snprintf(label, sizeof(label), "zoomed-out scale %lld, translated %d", (long long)scale, translated);
            aligned(label);
            int worst = 0;
            for ( size_t i = 0; i < bytes; ++i ) {
                worst = max(worst, abs((int)reference[i] - (int)before[i]));
            }
            check(worst <= 2, "zoomed-out direct rendering must preserve the baseline drawing");
        }
    }
    gpu_clear_tile_cache(r);
    gpu_free_strokes(r, milton.canvas);
    reset(&zoom_layer->strokes);
    list_refresh_bounds(zoom_layer);
    view->scale = 1024;
    view->pan_center = {};
    gpu_update_canvas(r, milton.canvas, view);

    const u32 sliced_flags[] = {0, StrokeFlag_PRESSURE_TO_OPACITY, StrokeFlag_DISTANCE_TO_OPACITY};
    for ( u32 sliced_flag : sliced_flags ) {
        // Sliced Ctrl+T moves only the part of a stroke inside the area and leaves a hole behind.
        Selection* selection = milton.selection;
        b32 whole = milton.settings->lasso_whole;
        milton.settings->lasso_whole = false;
        add(zoom_layer, sliced_flag, {0, 0, 0}, 1, 10, {100, 300}, {600, 300}, 1, 1);
        list_refresh_bounds(zoom_layer);
        reset(&selection->lasso);
        const v2l corners[] = {{300, 200}, {450, 200}, {450, 400}, {300, 400}};
        for ( v2l corner : corners ) { push(&selection->lasso, raster_to_canvas(view, corner)); }
        sel_set_region_from_lasso(&milton);
        sel_pick_from_region(&milton);
        check(zoom_layer->strokes.count == 2 && selection->n == 1, "sliced pick splits the crossing stroke");
        selection->xform_mode = true;
        selection->cy += 150.0 * (double)view->scale;
        check(sel_apply(&milton), "sliced move applies");
        auto painted = [&](int x, int y) {
            const u8* p = &tiled[((size_t)(size - 1 - y) * size + x) * 4];
            return p[3] > 200 && p[0] < 80;
        };
        if ( draw_tiles("sliced selection move") ) {
            check(painted(200, 300) && painted(520, 300), "the outside part stays");
            check(!painted(375, 300), "the moved part leaves a hole");
            check(painted(375, 450), "the inside part moves");
            check(!painted(200, 450) && !painted(520, 450), "the moved copy is clipped to the moved area");
        }
        sel_deselect(&milton);
        selection->xform_mode = false;
        selection->region = selection->region_orig = NULL;
        milton.settings->lasso_whole = whole;
        gpu_clear_tile_cache(r);
        gpu_free_strokes(r, milton.canvas);
        reset(&zoom_layer->strokes);
        list_refresh_bounds(zoom_layer);
    }

    // At this view, tile boundaries fall at raster coordinates 128, 384, and 640.
    Layer* lower = milton.canvas->working_layer;
    add(lower, 0, {0.1f, 0.35f, 0.9f}, 0.85f, 34, {175, 340}, {585, 410}, 1, 1);
    add(lower, StrokeFlag_PRESSURE_TO_OPACITY,
        {0.9f, 0.15f, 0.1f}, 0.8f, 30, {190, 385}, {570, 385}, 0.25f, 1);
    add(lower, StrokeFlag_PRESSURE_TO_OPACITY,
        {0.9f, 0.15f, 0.1f}, 0.8f, 30, {195, 388}, {565, 388}, 1, 0.35f);
    add(lower, StrokeFlag_BLUR, {1, 1, 1}, 0.8f, 60, {220, 380}, {540, 380}, 1, 1);
    add(lower, StrokeFlag_BLUR, {1, 1, 1}, 0.7f, 52, {260, 390}, {510, 390}, 1, 1);
    add(lower, StrokeFlag_ERASER, {1, 1, 1}, 0.55f, 18, {365, 320}, {405, 450}, 1, 1);

    milton_new_layer(&milton);
    Layer* upper = milton.canvas->working_layer;
    add(upper, 0, {0.1f, 0.8f, 0.25f}, 0.7f, 32, {240, 350}, {530, 425}, 1, 1);
    add(upper, StrokeFlag_ERASER, {1, 1, 1}, 0.8f, 20, {350, 325}, {415, 450}, 1, 1);
    add(upper, StrokeFlag_BLUR, {1, 1, 1}, 0.9f, 48, {280, 390}, {490, 390}, 1, 1);

    test_tile_core=128;
    aligned("split output with full blur halo");
    test_tile_core=CANVAS_TILE_SIZE;
    gpu_clear_tile_cache(r);
    if ( draw_tiles("cold render") ) {
        check(r->tile_builds > 0 && r->tile_composites > 0, "cold render must build and composite tiles");
        check(!gpu_tile_cache_pending(r), "unlimited cold render must finish rebuilding");
        compare("mixed pressure, repeated blur, erasers and layers");
    }
    if ( draw_tiles("warm redraw") ) {
        check(r->tile_builds == 0 && r->tile_hits > 0 && r->tile_composites == 0,
              "warm redraw must reuse tiles without rebuilding or recompositing");
        compare("warm redraw");
    }
    r->disable_display_transitions = false;
    read(reference);
    gpu_present_tile_transition(r, false, false, 1000);
    auto preview_frame = [&]() {
        clip();
        gpu_render_canvas(r, 0, 0, size, size, 1, true);
    };
    preview_frame();
    read(before);
    check(memcmp(before, reference, bytes) != 0, "fade fixture must distinguish preview from full quality");
    auto check_fade = [&](u32 now, bool preview, float amount, const char* label) {
        gpu_present_tile_transition(r, false, preview, now);
        read(tiled);
        int worst = 0;
        for ( size_t i = 0; i < bytes; ++i ) {
            float expected = preview ? reference[i] * (1 - amount) + before[i] * amount
                                     : before[i] * (1 - amount) + reference[i] * amount;
            worst = max(worst, abs((int)tiled[i] - (int)floorf(expected + 0.5f)));
        }
        check(worst <= 1, label);
    };
    check_fade(2000, true, 0, "fade-out must start at the previous full-quality image");
    check(gpu_tile_cache_pending(r), "fade-out must schedule animation frames");
    preview_frame();
    check_fade(2025, true, 0.5f, "fade-out must blend the entire view consistently");
    preview_frame();
    check_fade(2050, true, 1, "fade-out must reach the exact preview within 50 ms");
    check(!gpu_tile_cache_pending(r), "completed fade-out must stop requesting animation frames");
    preview_frame();
    check_fade(5000, true, 1, "held preview must not repeatedly restart its fade");
    clip();
    check(gpu_render_tile_cache(r, 0, 0, size, size), "fade-in target must render");
    read(reference);
    check_fade(6000, false, 0, "fade-in must start at the held preview");
    check(gpu_tile_cache_pending(r), "fade-in must schedule animation frames");
    clip();
    gpu_render_tile_cache(r, 0, 0, size, size);
    check_fade(6050, false, 0.5f, "fade-in must blend the entire view consistently");
    clip();
    gpu_render_tile_cache(r, 0, 0, size, size);
    check_fade(6100, false, 1, "fade-in must reach exact full quality within 100 ms");
    check(!gpu_tile_cache_pending(r), "completed fade-in must stop requesting animation frames");
    preview_frame();
    gpu_present_tile_transition(r, false, true, 7000);
    preview_frame();
    gpu_present_tile_transition(r, false, true, 7025);
    read(before);
    clip();
    gpu_render_tile_cache(r, 0, 0, size, size);
    gpu_present_tile_transition(r, false, false, 7025);
    read(tiled);
    check(memcmp(before, tiled, bytes) == 0, "reversing a fade must start from the displayed blend");
    clip();
    gpu_render_tile_cache(r, 0, 0, size, size);
    gpu_present_tile_transition(r, false, false, 7125);
    check(!gpu_tile_cache_pending(r), "reversed fade must complete");
    preview_frame();
    gpu_present_tile_transition(r, false, true, 0xFFFFFFF0u);
    preview_frame();
    gpu_present_tile_transition(r, false, true, 0);
    check(gpu_tile_cache_pending(r), "fade must survive timer wrap");
    preview_frame();
    gpu_present_tile_transition(r, false, true, 34);
    check(!gpu_tile_cache_pending(r), "wrapped fade must complete after 50 ms");
    preview_frame();
    gpu_present_tile_transition(r, false, false, 200);
    check(gpu_tile_cache_pending(r), "working-stroke test must start during a fade");
    clip();
    gpu_render_tile_cache(r, 0, 0, size, size);
    read(reference);
    milton.working_stroke.num_points = 1;
    gpu_present_tile_transition(r, false, false, 210);
    read(tiled);
    milton.working_stroke.num_points = 0;
    check(!gpu_tile_cache_pending(r) && memcmp(reference, tiled, bytes) == 0,
          "drawing must bypass the fade to keep new ink immediate");

    gpu_clear_tile_cache(r);
    r->flags |= RenderBackendFlags_NAVIGATION_PREVIEW;
    clip_scene();
    gpu_render(r, 0, 0, size, size);
    read(before);
    check(r->tile_builds == 0 && r->tiles->display_preview && !r->tiles->display_fading,
          "cold held navigation must show a stable whole-view preview without reconstruction");
    r->flags &= ~RenderBackendFlags_NAVIGATION_PREVIEW;
    clip_scene();
    gpu_render(r, 0, 0, size, size);
    read(tiled);
    check(!r->tiles->pending && r->tiles->display_fading && gpu_tile_cache_pending(r)
          && memcmp(before, tiled, bytes) == 0,
          "main render must fade from the held preview only after the whole view is ready");
    r->flags |= RenderBackendFlags_BRUSH_RESIZING;
    u32 fade_before_resize = r->tiles->display_changed_at;
    u64 frame_before_resize = r->tiles->frame;
    int original_size = milton_get_brush_radius(&milton);
    for ( int i = 1; i <= 2; ++i ) {
        milton_set_brush_size(&milton, original_size + i);
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        read(tiled);
        check(milton_get_brush_radius(&milton) == original_size + i
              && r->tiles->display_paused && r->tiles->frame == frame_before_resize
              && r->tile_builds == 0 && r->tile_composites == 0
              && r->tiles->display_changed_at == fade_before_resize
              && memcmp(before, tiled, bytes) == 0,
              "brush resizing must update size while holding the image and skipping canvas reconstruction");
        if ( i == 1 ) { SDL_Delay(25); }
    }
    r->flags &= ~RenderBackendFlags_BRUSH_RESIZING;
    clip_scene();
    gpu_render(r, 0, 0, size, size);
    check(!r->tiles->display_paused && r->tiles->display_fading
          && (u32)(r->tiles->display_changed_at - fade_before_resize) >= 25,
          "the fade must resume with its paused time excluded after resizing");
    PlatformState* saved_platform = milton.platform;
    RenderSettings saved_settings = milton.render_settings;
    MiltonMode saved_mode = milton.current_mode;
    for ( int i = 0; i < 9; ++i ) {
        PlatformState platform = {};
        MiltonInput input = {};
        milton.platform = &platform;
        milton.current_mode = MiltonMode::PEN;
        milton.render_settings.have_previous_view = true;
        milton.render_settings.previous_view = *view;
        switch ( i ) {
            case 0: platform.is_space_down = true; break;
            case 1: platform.is_middle_button_down = true; break;
            case 2: platform.is_panning = true; break;
            case 3: input.flags |= MiltonInputFlags_PANNING; break;
            case 4: input.scale = 1; break;
            case 5: milton.current_mode = MiltonMode::DRAG_ZOOM; break;
            case 6: milton.current_mode = MiltonMode::TRANSFORM; break;
            case 7: milton.current_mode = MiltonMode::PEEK_OUT; break;
        }
        check(canvas_transform_active(&milton, &input, view->scale) == (i != 8),
              "held transform controls must activate before the view moves");
        if ( i % 3 == 1 ) { SDL_Delay(25); }
        if ( i % 3 == 2 ) { SDL_Delay(90); }
        if ( i == 4 || i == 5 || i == 7 ) { view->scale = view->scale == 1024 ? 512 : 1024; }
        else if ( i == 6 || i == 8 ) { view->angle += 0.05f; }
        else { view->pan_center.x += 8 * view->scale; }
        check(canvas_transform_active(&milton, &input, view->scale),
              "direct view changes must also interrupt fades");
        gpu_update_canvas(r, milton.canvas, view);
        r->flags |= RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_CANVAS_TRANSFORMING;
        clip();
        gpu_render_canvas(r, 0, 0, size, size, 1, true);
        read(reference);
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        read(tiled);
        check(r->tiles->display_preview && !r->tiles->display_fading
              && r->tile_builds == 0 && r->tile_composites == 0
              && memcmp(tiled, reference, bytes) == 0,
              "the first transform frame must show the exact new view, not a faded old snapshot");
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        check(!r->tiles->display_fading && r->tiles->display_preview,
              "held transforms must not start another fade");
        r->flags &= ~(RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_CANVAS_TRANSFORMING);
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        check(!r->tiles->display_preview && r->tiles->display_fading,
              "rendered fade-in must remain available after ending each transform");
    }
    milton.platform = saved_platform;
    milton.render_settings = saved_settings;
    milton.current_mode = saved_mode;
    view->pan_center = {0, 0};
    view->scale = 1024;
    view->angle = 0;
    gpu_update_canvas(r, milton.canvas, view);
    r->flags &= ~RenderBackendFlags_NAVIGATION_PREVIEW;
    clip_scene();
    gpu_render(r, 0, 0, size, size);
    check(!r->tiles->display_preview && r->tiles->display_fading,
          "ending the transform must start a single rendered fade-in");
    SDL_Delay(110);
    clip_scene();
    gpu_render(r, 0, 0, size, size);
    check(!gpu_tile_cache_pending(r) && r->tile_builds == 0 && r->tile_composites == 0,
          "main-render fade must finish without replaying or recompositing tiles");
    read(tiled);
    compare("completed whole-view fade");
    PlatformState history_platform = {};
    milton.platform = &history_platform;
    u32 saved_flags = milton.flags;
    milton.flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
    bool saved_gui_visible = milton.mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING];
    milton.mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = false;
    saved_settings = milton.render_settings;
    HistoryElement history = {HistoryElement_STROKE_ADD, upper->id};
    push(&milton.canvas->history, history);
    push(&milton.canvas->history, history);
    i64 original_stroke_count = upper->strokes.count;
    for ( int i = 0; i < 4; ++i ) {
        r->flags = RenderBackendFlags_NAVIGATION_PREVIEW | RenderBackendFlags_CANVAS_TRANSFORMING;
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        r->flags = RenderBackendFlags_NONE;
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        check(r->tiles->display_fading && !r->tiles->display_preview,
              "history priority test must interrupt a rendered fade");
        if ( i == 0 ) {
            r->flags |= RenderBackendFlags_BRUSH_RESIZING;
            clip_scene();
            gpu_render(r, 0, 0, size, size);
            check(r->tiles->display_paused, "history priority must also cover a resize-paused fade");
            milton.render_settings.brush_resize_pending = true;
            milton.render_settings.brush_resize_changed_at = SDL_GetTicks();
        } else {
            SDL_Delay(i == 1 ? 25 : 90);
        }
        MiltonInput input = {};
        input.flags = (i < 2 ? MiltonInputFlags_UNDO : MiltonInputFlags_REDO)
                      | MiltonInputFlags_IMGUI_GRABBED_INPUT;
        input.mode_to_set = MiltonMode::MODE_COUNT;
        milton_update_and_render(&milton, &input);
        read(tiled);
        i64 expected_count = original_stroke_count - (i < 2 ? i + 1 : 3 - i);
        check(upper->strokes.count == expected_count
              && (r->flags & RenderBackendFlags_HISTORY_CHANGED)
              && r->tiles->display_preview && !r->tiles->display_fading
              && !r->tiles->display_paused
              && r->tile_builds == 0 && r->tile_composites == 0,
              "undo/redo must update history, cancel even paused fades and skip reconstruction immediately");
        clip();
        gpu_render_canvas(r, 0, 0, size, size, 1, true);
        read(reference);
        check(memcmp(tiled, reference, bytes) == 0,
              "the first undo/redo frame must match the updated preview without old-image blending");
    }
    v3f history_background = view->background_color;
    v3f changed_background = {0.2f, 0.3f, 0.4f};
    auto history_action = [&](int action) {
        MiltonInput input = {};
        input.flags = action | MiltonInputFlags_IMGUI_GRABBED_INPUT;
        input.mode_to_set = MiltonMode::MODE_COUNT;
        milton_update_and_render(&milton, &input);
    };
    milton_commit_background_color(&milton, changed_background);
    i64 entries = milton.canvas->history.count;
    milton_commit_background_color(&milton, changed_background);
    check(milton.canvas->history.count == entries, "unchanged background creates no history");
    history_action(MiltonInputFlags_UNDO);
    check(view->background_color == history_background && upper->strokes.count == original_stroke_count,
          "undo restores background without undoing a stroke");
    history_action(MiltonInputFlags_UNDO);
    check(upper->strokes.count == original_stroke_count - 1, "next undo restores stroke ordering");
    history_action(MiltonInputFlags_REDO);
    history_action(MiltonInputFlags_REDO);
    check(upper->strokes.count == original_stroke_count && view->background_color == changed_background,
          "stroke and background redo preserve ordering");
    SelOp selection_op = {};
    selection_op.kind = SelOp_DELETE;
    selection_op.layer_id = upper->id;
    selection_op.n = 1;
    selection_op.items = (SelOpItem*)calloc(1, sizeof(SelOpItem));
    selection_op.items[0].index = (i32)upper->strokes.count - 1;
    selection_op.items[0].stroke = *peek(&upper->strokes);
    list_remove(&milton, upper, selection_op.items, 1);
    sel_push_op(&milton, selection_op);
    history_action(MiltonInputFlags_UNDO);
    history_action(MiltonInputFlags_UNDO);
    check(upper->strokes.count == original_stroke_count && view->background_color == history_background,
          "selection and background undo preserve ordering");
    history_action(MiltonInputFlags_REDO);
    history_action(MiltonInputFlags_REDO);
    check(upper->strokes.count == original_stroke_count - 1 && view->background_color == changed_background,
          "selection and background redo preserve ordering");
    history_action(MiltonInputFlags_UNDO);
    history_action(MiltonInputFlags_UNDO);
    milton_commit_background_color(&milton, v3f{0.4f, 0.3f, 0.2f});
    check(milton.canvas->redo_stack.count == 0 && milton.selection->redo.count == 0,
          "a new background adjustment invalidates all redo");
    history_action(MiltonInputFlags_UNDO);
    check(view->background_color == history_background, "undo restores the color after branching");
    reset(&milton.canvas->redo_stack);
    reset(&milton.canvas->background_changes);
    pop(&milton.canvas->history);
    pop(&milton.canvas->history);
    // Warm the tile cache with a small stroke contained within one tile, then
    // exercise real stationary history input without entering navigation preview.
    add(upper, 0, {0.2f, 0.4f, 0.6f}, 0.6f, 5, {150, 150}, {170, 150}, 1, 1);
    push(&milton.canvas->history, HistoryElement{HistoryElement_STROKE_ADD, upper->id});
    r->flags = RenderBackendFlags_NONE;
    r->disable_display_transitions = true;
    milton.render_settings.navigation_preview = false;
    milton.render_settings.have_previous_view = false;
    clip_scene();
    gpu_render(r, 0, 0, size, size);
    check(gpu_can_update_history_tiles(r, milton.canvas, *view), "stationary history fixture has warm tiles");
    read(before);

    history_action(MiltonInputFlags_UNDO);
    check((r->flags & RenderBackendFlags_LOCAL_STROKE_HISTORY)
          && !(r->flags & RenderBackendFlags_NAVIGATION_PREVIEW)
          && r->tile_builds == 1 && r->tile_hits > 0 && !gpu_tile_cache_pending(r),
          "stationary undo rebuilds just the changed tile");
    read(tiled);
    check(memcmp(before, tiled, bytes) != 0, "stationary undo removes the stroke immediately");
    compare("stationary undo");

    history_action(MiltonInputFlags_REDO);
    check((r->flags & RenderBackendFlags_LOCAL_STROKE_HISTORY)
          && r->tile_builds == 1 && r->tile_hits > 0 && !gpu_tile_cache_pending(r),
          "stationary redo rebuilds just the changed tile");
    read(tiled);
    check(memcmp(before, tiled, bytes) == 0, "stationary redo reproduces the warm tiled frame");

    // Both edits change existing geometry without changing stroke order.
    // Exercise the real input history path with a warm, stationary camera.
    auto* selection=milton.selection;
    for (int shift : {28,288,0}) {
        if (shift==0) {
            std::vector<LiquefySample> samples;
            selection->liquefy_layer_id=upper->id;
            LiquefyIndex lookup;
            check(liquefy_batch(&milton,upper,{{raster_to_canvas(view,{160,150}),0,6.*view->scale}},
                                8*view->scale,lookup,samples),"liquefy fixture must bend the stroke");
            list_refresh_bounds(upper);
            check(liquefy_finish(&milton),"record liquefy edit");
        } else {
            selection->active=true;
            selection->layer_id=upper->id;
            selection->n=1;
            selection->items=(SelItem*)calloc(1,sizeof(SelItem));
            selection->items[0].index=i32(upper->strokes.count-1);
            sel_snapshot(&milton);
            selection->cx+=shift*view->scale;
            check(sel_apply(&milton),"move selection for history replay");
            sel_deselect(&milton);
        }
        r->flags=RenderBackendFlags_NONE;
        clip_scene();
        gpu_render(r,0,0,size,size);
        read(reference);
        check(memcmp(before,reference,bytes)!=0,"geometry edit changes visible ink");
        for (int action : {MiltonInputFlags_UNDO,MiltonInputFlags_REDO,MiltonInputFlags_UNDO}) {
            history_action(action);
            read(tiled);
            check((r->flags & RenderBackendFlags_LOCAL_STROKE_HISTORY)
                  && !(r->flags & RenderBackendFlags_NAVIGATION_PREVIEW)
                  && r->tile_builds==(shift==288 ? 2 : 1) && r->tile_hits>0 && !gpu_tile_cache_pending(r),
                  shift==0 ? "local liquefy undo/redo" : "local selection move undo/redo");
            check(!memcmp(tiled,action==MiltonInputFlags_UNDO ? before : reference,bytes),
                  "geometry undo/redo reproduces the exact warm image");
        }
    }
    history_action(MiltonInputFlags_UNDO);
    reset(&milton.canvas->redo_stack);
    clear_stroke_redo(&milton);

    milton.flags = saved_flags;
    milton.platform = saved_platform;
    milton.mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = saved_gui_visible;
    milton.gui->visible = saved_gui_visible;
    milton.render_settings = saved_settings;
    r->flags = RenderBackendFlags_NONE;
    r->disable_display_transitions = true;
    clip_scene();
    gpu_render(r, 0, 0, size, size);
    read(tiled);
    compare("after immediate undo/redo");
    fprintf(stdout, "Whole-view preview fades: 50/100 ms timing, resize pause, immediate pan/zoom/rotate and undo/redo, reversal and timer wrap checked\n");

    gpu_clear_tile_cache(r);
    auto timed_tile_frame = [&]() {
        clip_scene();
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        u8 pixel[4];
        glReadPixels(size / 2, size / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        u64 start = SDL_GetPerformanceCounter();
        bool rendered = gpu_render_tile_cache(r, 0, 0, size, size);
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(size / 2, size / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        double ms = 1000.0 * (SDL_GetPerformanceCounter() - start) / SDL_GetPerformanceFrequency();
        check(rendered && !gpu_tile_cache_pending(r), "metadata-only benchmark render must complete");
        return ms;
    };
    double cold_ms = timed_tile_frame();
    int cold_builds = r->tile_builds, cold_composites = r->tile_composites;
    double warm_ms = timed_tile_frame();
    int warm_builds = r->tile_builds, warm_composites = r->tile_composites, warm_hits = r->tile_hits;
    u64 cached_bytes = 0;
    for ( const CanvasTile& tile : r->tiles->entries ) {
        cached_bytes += (u64)(!!tile.texture + !!tile.paint) * CANVAS_TILE_TEXTURE_SIZE
                        * CANVAS_TILE_TEXTURE_SIZE * 4;
    }
    fprintf(stdout, "Tile cache 768x768 cold %.2f ms (%d builds, %d composites), warm %.2f ms "
            "(%d builds, %d composites, %d hits); cached textures %llu bytes\n",
            cold_ms, cold_builds, cold_composites, warm_ms, warm_builds, warm_composites, warm_hits,
            (unsigned long long)cached_bytes);
    check(cold_builds > 0 && cold_composites > 0 && warm_builds == 0
          && warm_composites == 0 && warm_hits > 0, "metadata-only clipping must build then reuse tiles");
    read(tiled);
    compare("metadata-only clipping");

    auto zoom_reuse = [&](i64 resident_scale, i64 target_scale, const char* label) {
        gpu_clear_tile_cache(r);
        r->flags |= RenderBackendFlags_NAVIGATION_PREVIEW;
        view->scale = target_scale;
        gpu_update_canvas(r, milton.canvas, view);
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        read(before);
        check(gpu_tile_cache_pending(r) && r->tile_builds == 0 && r->tile_composites == 0,
              "cold zoom preview must not reconstruct tiles");

        r->flags &= ~RenderBackendFlags_NAVIGATION_PREVIEW;
        view->scale = resident_scale;
        gpu_update_canvas(r, milton.canvas, view);
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        check(!gpu_tile_cache_pending(r) && r->tile_builds > 0,
              "resident zoom level must be built completely");

        view->scale = target_scale;
        r->flags |= RenderBackendFlags_NAVIGATION_PREVIEW;
        gpu_update_canvas(r, milton.canvas, view);
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        read(tiled);
        fprintf(stdout, "Tile cache %s: %d hits, %d builds, %d composites, pending %d\n",
                label, r->tile_hits, r->tile_builds, r->tile_composites, (int)gpu_tile_cache_pending(r));
        check(gpu_tile_cache_pending(r) && r->tile_hits > 0 && r->tile_builds == 0
              && r->tile_composites == 0, label);
        check(memcmp(before, tiled, bytes) == 0 && r->tiles->display_preview,
              "active zoom must hold the preview even when cached paint covers the whole view");
        r->flags &= ~RenderBackendFlags_NAVIGATION_PREVIEW;
    };
    zoom_reuse(1024, 512, "coarser resident zoom reuse");
    zoom_reuse(512, 1024, "finer resident zoom reuse");
    view->scale = 1024;
    gpu_update_canvas(r, milton.canvas, view);
    aligned("after zoom reuse");

    view->pan_center.x += 8 * view->scale;
    gpu_update_canvas(r, milton.canvas, view);
    if ( draw_tiles("pan") ) { check(r->tile_hits > 0, "pan must reuse tiles"); }
    view->angle = 0.12f;
    gpu_update_canvas(r, milton.canvas, view);
    if ( draw_tiles("rotation") ) { check(r->tile_hits > 0, "rotation must reuse tiles"); }
    view->flipped = 1;
    gpu_update_canvas(r, milton.canvas, view);
    if ( draw_tiles("flip") ) { check(r->tile_hits > 0, "flip must reuse tiles"); }
    view->pan_center = {0, 0};
    view->angle = 0;
    view->flipped = 0;
    gpu_update_canvas(r, milton.canvas, view);
    aligned("restored aligned view");

    // Export itself remains on the legacy path; cached navigation must not affect it.
    const int export_w = 320, export_h = 240, export_scale = 2;
    const size_t export_bytes = (size_t)export_w * export_h * export_scale * export_scale * 4;
    u8* export_before = (u8*)mlt_calloc(export_bytes, 1, "Tile export test");
    u8* export_after = (u8*)mlt_calloc(export_bytes, 1, "Tile export test");
    CanvasView saved_view = *view;
    gpu_clear_tile_cache(r);
    check(gpu_render_to_buffer(&milton, export_before, export_scale, 224, 280, export_w, export_h, 1.0f),
          "cropped export before navigation");
    check(memcmp(view, &saved_view, sizeof(saved_view)) == 0, "export must restore the view");
    bool exported_paint = false;
    for ( size_t i = 0; i < export_bytes; i += 4 ) {
        if ( export_before[i] < 245 || export_before[i + 1] < 245 || export_before[i + 2] < 245 ) {
            exported_paint = true;
            break;
        }
    }
    check(exported_paint, "cropped export must contain painted pixels");
    clip_scene();
    gpu_render(r, 0, 0, size, size);
    check(r->tile_hits > 0 && r->tile_builds == 0, "export setup must leave warm tiles");
    r->flags |= RenderBackendFlags_NAVIGATION_PREVIEW;
    view->pan_center.x += 8 * view->scale;
    gpu_update_canvas(r, milton.canvas, view);
    clip_scene();
    gpu_render(r, 0, 0, size, size);
    check(r->tile_builds == 0 && r->tile_composites == 0 && r->tile_hits > 0,
          "export setup navigation must reuse tiles without reconstruction");
    *view = saved_view;
    gpu_update_canvas(r, milton.canvas, view);
    check(gpu_render_to_buffer(&milton, export_after, export_scale, 224, 280, export_w, export_h, 1.0f),
          "cropped export after navigation");
    check((r->flags & RenderBackendFlags_NAVIGATION_PREVIEW) != 0
          && memcmp(view, &saved_view, sizeof(saved_view)) == 0,
          "export must restore view and preserve navigation state");
    int export_worst = 0;
    for ( size_t i = 0; i < export_bytes; ++i ) {
        int diff = abs((int)export_before[i] - (int)export_after[i]);
        if ( diff > export_worst ) { export_worst = diff; }
    }
    fprintf(stdout, "Tile cache cropped 2x export before/after navigation: worst difference %d LSB\n", export_worst);
    check(export_worst == 0, "cropped scaled export must be pixel-identical after tile activity");
    mlt_free(export_before, "Tile export test");
    mlt_free(export_after, "Tile export test");
    r->flags &= ~RenderBackendFlags_NAVIGATION_PREVIEW;
    aligned("after export");

    memcpy(before, tiled, bytes);
    Stroke* edited = get(&lower->strokes, 0);
    gpu_free_strokes(edited, 1, r);
    edited->brush.color = to_premultiplied(v3f{0.95f, 0.65f, 0.05f}, edited->brush.alpha);
    if ( draw_tiles("edit earlier stroke") ) {
        check(r->tile_builds > 0, "editing an earlier stroke must rebuild affected tiles");
        changed("editing an earlier stroke must change pixels");
        compare("edit earlier stroke");
    }
    memcpy(before, tiled, bytes);
    Stroke undone = pop(&upper->strokes);
    if ( draw_tiles("undo") ) {
        changed("undo must change pixels");
        compare("undo");
    }
    memcpy(before, tiled, bytes);
    push(&upper->strokes, undone);
    if ( draw_tiles("redo") ) {
        changed("redo must change pixels");
        compare("redo");
    }
    memcpy(before, tiled, bytes);
    lower->alpha = 0.4f;
    if ( draw_tiles("layer alpha") ) { changed("layer alpha must change pixels"); compare("layer alpha"); }
    memcpy(before, tiled, bytes);
    upper->flags &= ~LayerFlags_VISIBLE;
    if ( draw_tiles("layer visibility") ) { changed("hiding layer must change pixels"); compare("layer visibility"); }
    upper->flags |= LayerFlags_VISIBLE;
    aligned("restore layer visibility");
    memcpy(before, tiled, bytes);
    LayerEffect effect = {};
    effect.type = LayerEffectType_BLUR;
    effect.enabled = true;
    effect.blur.original_scale = (i32)view->scale;
    effect.blur.kernel_size = 5;
    upper->effects = &effect;
    if ( draw_tiles("enabled layer blur effect") ) {
        changed("enabled layer blur effect must change pixels");
        compare("enabled layer blur effect");
    }
    upper->effects = NULL;
    aligned("disabled layer blur effect");
    memcpy(before, tiled, bytes);
    milton.canvas->root_layer = upper;
    upper->prev = NULL;
    upper->next = lower;
    lower->prev = upper;
    lower->next = NULL;
    if ( draw_tiles("layer order") ) { changed("layer order must change pixels"); compare("layer order"); }

    Stroke* working = &milton.working_stroke;
    working->layer_id = upper->id;
    working->num_points = 2;
    working->points[0] = raster_to_canvas(view, {290, 405});
    working->points[1] = raster_to_canvas(view, {440, 435});
    working->pressures[0] = 0.35f;
    working->pressures[1] = 1;
    working->flags = StrokeFlag_PRESSURE_TO_OPACITY;
    working->brush = default_brush();
    working->brush.radius = 24 * view->scale;
    working->brush.alpha = 0.7f;
    working->brush.pressure_opacity_min = 0;
    working->brush.pressure_size = 0;
    working->brush.color = to_premultiplied(v3f{0.1f, 0.8f, 0.25f}, working->brush.alpha);
    working->bounding_rect = bounding_box_for_stroke(working);
    memcpy(before, tiled, bytes);
    // Drawing must finish its dirty tiles even when the ordinary time budget is enabled.
    r->tile_cache_unlimited = false;
    if ( draw_tiles("working pressure pen") ) {
        check(r->tile_builds > 0 && r->tile_hits > 0 && !gpu_tile_cache_pending(r),
              "working pressure pen must rebuild dirty tiles immediately and reuse others");
        changed("working pressure pen must change pixels");
        compare("working pressure pen");
    }
    memcpy(before, tiled, bytes);
    working->points[1].y += 35 * view->scale;
    working->bounding_rect = bounding_box_for_stroke(working);
    if ( draw_tiles("moved working pressure pen") ) {
        check(r->tile_builds > 0 && r->tile_hits > 0 && !gpu_tile_cache_pending(r),
              "moving working pressure pen must rebuild dirty tiles immediately");
        changed("moving working pressure pen must change pixels");
        compare("moved working pressure pen");
    }
    memcpy(before, tiled, bytes);
    working->flags = StrokeFlag_BLUR;
    working->brush.radius = 52 * view->scale;
    working->brush.alpha = 0.9f;
    working->bounding_rect = bounding_box_for_stroke(working);
    if ( draw_tiles("working blur") ) {
        check(r->tile_builds > 0 && r->tile_hits > 0 && !gpu_tile_cache_pending(r),
              "working blur must rebuild dirty tiles immediately");
        changed("working blur must change pixels");
        compare("working blur");
    }
    memcpy(before, tiled, bytes);
    working->points[1].x += 45 * view->scale;
    working->bounding_rect = bounding_box_for_stroke(working);
    if ( draw_tiles("moved working blur") ) {
        check(r->tile_builds > 0 && r->tile_hits > 0 && !gpu_tile_cache_pending(r),
              "moving working blur must rebuild dirty tiles immediately");
        changed("moving working blur must change pixels");
        compare("moved working blur");
    }
    reset_working_stroke(&milton);
    r->tile_cache_unlimited = true;
    aligned("after working stroke");
    gpu_clear_tile_cache(r);
    r->flags |= RenderBackendFlags_NAVIGATION_PREVIEW;
    for ( int i = 0; i < 3; ++i ) {
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        check(gpu_tile_cache_pending(r) && r->tile_builds == 0 && r->tile_composites == 0,
              "held navigation must remain pending without building or recompositing tiles");
    }
    check(r->tiles && r->tiles->worker.fbo == 0 && r->tiles->worker.canvas_texture == 0,
          "cold held navigation must not allocate a worker workspace");
    gpu_clear_tile_cache(r);
    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
    check(glCheckFramebufferStatusEXT(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
          "clearing a preview-only cache must preserve the main framebuffer");
    r->flags &= ~RenderBackendFlags_NAVIGATION_PREVIEW;
    r->tile_cache_unlimited = false;
    SDL_Event pending_key = {};
    pending_key.type = SDL_EVENT_KEY_DOWN;
    pending_key.key.windowID = SDL_GetWindowID(window);
    pending_key.key.key = SDLK_SPACE;
    check(SDL_PushEvent(&pending_key) == 1, "input-priority test must queue a key event");
    clip_scene();
    gpu_render(r, 0, 0, size, size);
    check(r->tile_builds == 0 && r->tile_composites == 0 && r->tiles->pending
          && r->tiles->display_preview && !r->tiles->can_build,
          "input arriving after polling must preempt even the first background tile job");
    SDL_Event queued_key = {};
    check(SDL_PeepEvents(&queued_key, 1, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN) == 1
          && queued_key.key.windowID == pending_key.key.windowID
          && queued_key.key.key == SDLK_SPACE,
          "background reconstruction must leave the key event intact for normal input handling");
    bool complete = false;
    bool saw_pending = false;
    int total_builds = 0;
    int frames = 0;
    for ( ; frames < 256; ++frames ) {
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        total_builds += r->tile_builds;
        if ( !gpu_tile_cache_pending(r) ) {
            complete = true;
            ++frames;
            read(tiled);
            break;
        }
        saw_pending = true;
    }
    fprintf(stdout, "Tile cache main-route refinement: %d frames, %d builds, pending observed: %s\n",
            frames, total_builds, saw_pending ? "yes" : "no");
    check(complete && total_builds > 0, "main-route budgeted tile refinement did not build and complete within 256 frames");
    if ( complete ) {
        compare("budgeted completion");
        clip_scene();
        gpu_render(r, 0, 0, size, size);
        read(tiled);
        check(!gpu_tile_cache_pending(r) && r->tile_builds == 0
              && r->tile_composites == 0 && r->tile_hits > 0,
              "completed main-route render must reuse warm tiles");
        compare("budgeted warm redraw");
    }
    r->tile_cache_unlimited = true;

    check(test_canvas_worker(&milton, window), "isolated background canvas rendering");

    // Save, alter the scene, then load over the warm cache.
    char filename[128];
    snprintf(filename, sizeof(filename), "TEST_tile_cache_%llu.mlt", (unsigned long long)SDL_GetPerformanceCounter());
    PATH_CHAR path[128] = {};
    str_to_path_char(filename, path, sizeof(path));
    FILE* existing = platform_fopen(path, TO_PATH_STR("rb"));
    check(!existing, "refusing to overwrite an existing tile test file");
    if ( existing ) {
        fclose(existing);
    } else {
        milton.persist->mlt_file_path = path;
        milton_save(&milton);
        bool saved = !(milton.flags & MiltonStateFlags_LAST_SAVE_FAILED);
        check(saved, "saving tile test scene failed");
        if ( saved ) {
            memcpy(before, tiled, bytes);
            upper->flags &= ~LayerFlags_VISIBLE;
            aligned("before load");
            changed("pre-load scene must differ from saved scene");
            gpu_render(r, 0, 0, r->width, r->height);
            const u8* sampling_pixels = NULL;
            CanvasView sampling_view = {};
            check(gpu_get_last_rendered_canvas(r, &sampling_pixels, &sampling_view),
                  "completed foreground frames must be available for CPU sampling");
            milton_load(&milton);
            check(!gpu_get_last_rendered_canvas(r, &sampling_pixels, &sampling_view),
                  "loading another canvas must discard the previous document's sampling frame");
            gpu_update_canvas(r, milton.canvas, view);
            if ( draw_tiles("load") ) {
                check(r->tile_builds > 0, "load must clear cached tiles");
                compare("load");
                int worst = 0;
                for ( size_t i = 0; i < bytes; ++i ) {
                    int diff = abs((int)before[i] - (int)tiled[i]);
                    if ( diff > worst ) { worst = diff; }
                }
                fprintf(worst <= 2 ? stdout : stderr, "Tile cache save/load: worst difference %d LSB\n", worst);
                check(worst <= 2, "load must restore saved tile pixels");
            }
        }
        remove(filename);
    }

    gpu_clear_tile_cache(r);
    if ( draw_tiles("explicit cache clear") ) {
        check(r->tile_builds > 0, "explicit clear must force rebuilding");
        compare("explicit cache clear");
    }
    gpu_free_strokes(r, milton.canvas);
    if ( draw_tiles("free all strokes") ) {
        check(r->tile_builds > 0, "freeing all strokes must clear cached tiles");
        compare("free all strokes");
    }
    milton_reset_canvas_and_set_default(&milton);
    view->screen_size = {size, size};
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {0, 0};
    view->scale = 1024;
    gpu_update_canvas(r, milton.canvas, view);
    if ( draw_tiles("reset") ) {
        check(r->tile_builds > 0, "canvas reset must clear cached tiles");
        changed("canvas reset must remove saved paint");
        compare("reset");
    }

    // Reset followed by explicit cache clearance must permit a cold empty-canvas render.
    fprintf(stdout, "Tile cache blank reset-clear cold render\n");
    gpu_clear_tile_cache(r);
    gpu_update_canvas(r, milton.canvas, view);
    if ( draw_tiles("blank reset-clear cold render") ) {
        check(r->tile_builds > 0 && !gpu_tile_cache_pending(r),
              "blank reset-clear cold render must rebuild and complete");
        compare("blank reset-clear cold render");
    }

    // Visit enough disjoint tile positions to force eviction under the pool cap.
    bool pool_rendered = true;
    for ( int i = 0; i < 40; ++i ) {
        view->pan_center = {(i64)i * 256 * view->scale, (i64)i * 256 * view->scale};
        gpu_update_canvas(r, milton.canvas, view);
        clip();
        if ( !gpu_render_tile_cache(r, 0, 0, size, size) || gpu_tile_cache_pending(r) ) {
            check(false, "unlimited pool-pressure render did not complete");
            pool_rendered = false;
            break;
        }
        u64 pool_bytes = (u64)r->tiles->entries.count * canvas_tile_bytes(r);
        if ( pool_bytes > CANVAS_TILE_BUDGET ) {
            check(false, "tile pool exceeded its byte budget");
            pool_rendered = false;
            break;
        }
    }
    if ( pool_rendered ) {
        CanvasTileCache* cache = r->tiles;
        u64 pool_bytes = (u64)cache->entries.count * canvas_tile_bytes(r);
        u64 workspace_bytes = (u64)cache->worker.width * cache->worker.height * 4;
        u64 workspace_max = workspace_bytes * 10;
        fprintf(stdout, "Tile cache pool: %llu / %llu bytes; workspace allowance: %llu / %llu bytes\n",
                (unsigned long long)pool_bytes, (unsigned long long)CANVAS_TILE_BUDGET,
                (unsigned long long)workspace_max, (unsigned long long)CANVAS_TILE_WORKSPACE_BUDGET);
        check((u64)(cache->entries.count + 1) * canvas_tile_bytes(r) > CANVAS_TILE_BUDGET,
              "pool-pressure test must reach eviction");
        check(workspace_bytes > 0 && workspace_max <= CANVAS_TILE_WORKSPACE_BUDGET,
              "workspace allowance must remain within its byte budget");
        if ( draw_tiles("pool-pressure warm redraw") ) {
            check(r->tile_builds == 0 && r->tile_composites == 0 && r->tile_hits > 0,
                  "warm redraw after eviction must reuse tiles");
        }
    }

    GLenum error = glGetError();
    if ( error != GL_NO_ERROR ) {
        fprintf(stderr, "Tile cache: OpenGL error 0x%x\n", error);
        passed = false;
    }
    mlt_free(before, "Tile cache test");
    mlt_free(reference, "Tile cache test");
    mlt_free(tiled, "Tile cache test");
    gpu_free_strokes(r, milton.canvas);
    gpu_release_data(r);
    arena_free(&milton.root_arena);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    fprintf(passed ? stdout : stderr, "Tile cache integration: %s\n", passed ? "passed" : "FAILED");
    return passed;
}
