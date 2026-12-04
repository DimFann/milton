#undef main // SDL does things we don't want
#define IMGUI_DEFINE_MATH_OPERATORS
#include "imgui_internal.h"

#if defined(_WIN32)
static POINTER_PEN_INFO test_ink_history[4];
static UINT32 test_ink_count;

static BOOL WINAPI
test_ink_type(UINT32, POINTER_INPUT_TYPE* type)
{
    *type = PT_PEN;
    return TRUE;
}

static BOOL WINAPI
test_ink_latest(UINT32, POINTER_PEN_INFO* pen)
{
    *pen = test_ink_history[0];
    return TRUE;
}

static BOOL WINAPI
test_ink_get_history(UINT32, UINT32* count, POINTER_PEN_INFO* history)
{
    memcpy(history, test_ink_history, min(*count, test_ink_count) * sizeof(*history));
    *count = test_ink_count;
    return TRUE;
}

static void
test_ink_message(HWND hwnd, UINT message, int first_x, UINT32 count, bool release, bool tilt = false)
{
    test_ink_count = count;
    for ( UINT32 i = 0; i < count; ++i ) {
        auto& pen = test_ink_history[count - i - 1];
        pen = {};
        pen.pointerInfo.historyCount = count;
        pen.pointerInfo.pointerFlags = POINTER_FLAG_INRANGE;
        if ( !release || i < count - 1 ) {
            pen.pointerInfo.pointerFlags |= POINTER_FLAG_INCONTACT;
        }
        pen.pointerInfo.ptPixelLocation = POINT{first_x + (LONG)i, 20};
        ClientToScreen(hwnd, &pen.pointerInfo.ptPixelLocation);
        pen.penMask = PEN_MASK_PRESSURE;
        pen.pressure = 256 * (i + 1);
        if ( tilt && i != 2 ) {
            pen.penMask |= PEN_MASK_TILT_X | PEN_MASK_TILT_Y;
            pen.tiltX = i == 0 ? 30 : (i == 3 ? 1 : 0);
            pen.tiltY = i == 1 ? 30 : (i == 3 ? 1 : 0);
        }
    }
    ink_capture_message(hwnd, hwnd, message, 1, 0);
}

static bool
test_windows_ink()
{
    if ( SDL_Init(SDL_INIT_EVENTS) != 0 ) {
        fprintf(stderr, "Could not initialize SDL event queue: %s\n", SDL_GetError());
        return false;
    }
    ImGui::CreateContext();
    ink_event_type = SDL_RegisterEvents(1);
    ink_GetPointerType = test_ink_type;
    ink_GetPointerPenInfo = test_ink_latest;
    ink_GetPointerPenInfoHistory = test_ink_get_history;
    EasyTabInfo tablet = {};
    EasyTab = &tablet;
    HWND hwnd = GetDesktopWindow();
    PlatformState platform = {};
    MiltonSettings settings = {};
    Milton milton = {};
    milton.current_mode = MiltonMode::PEN;
    milton.settings = &settings;

    test_ink_message(hwnd, WM_POINTERUPDATE, 1, 4, false, true);
    MiltonInput tilt = sdl_event_loop(&milton, &platform);
    bool passed = platform.num_point_results == 4;
    const f32 expected_tilt[] = {0, 90, 90, 90};
    for ( int i = 0; i < 4; ++i ) {
        passed = passed && tilt.tilt_valid[i] && fabsf(tilt.tilt_angles[i] - expected_tilt[i]) < 0.01f;
    }
    tablet = {};
    platform = {};

    // Simulate one slow render frame with several native messages, including a lift
    // and the start of the next stroke. Capture must not defer reading message data.
    test_ink_message(hwnd, WM_POINTERDOWN, 10, 1, false);
    test_ink_message(hwnd, WM_POINTERUPDATE, 11, 3, false);
    test_ink_message(hwnd, WM_POINTERUP, 14, 2, true);
    test_ink_message(hwnd, WM_POINTERDOWN, 30, 1, false);
    MiltonInput input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.num_point_results == 5 && platform.num_pressure_results == 5
             && (input.flags & MiltonInputFlags_END_STROKE) && !platform.is_pointer_down;
    const f32 pressures[] = {0.25f, 0.25f, 0.5f, 0.75f, 0.25f};
    for ( int i = 0; passed && i < 5; ++i ) {
        passed = input.points[i].x == 10 + i && input.points[i].y == 20
                 && input.pressures[i] == pressures[i];
    }
    ink_GetPointerPenInfoHistory = NULL;
    test_ink_message(hwnd, WM_POINTERUPDATE, 31, 2, false);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.num_point_results == 2 && !(input.flags & MiltonInputFlags_END_STROKE)
             && input.points[0].x == 30 && input.points[1].x == 32 && input.pressures[1] == 0.5f;

    ink_GetPointerPenInfoHistory = test_ink_get_history;
    for ( int i = 0; i < 10; ++i ) {
        test_ink_message(hwnd, WM_POINTERUPDATE, 33 + i * 4, 4, false);
    }
    input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.num_point_results == 40 && platform.num_pressure_results == 40
             && input.points[0].x == 33 && input.points[39].x == 72 && input.pressures[39] == 1.0f;

    milton.current_mode = MiltonMode::EYEDROPPER;
    test_ink_message(hwnd, WM_POINTERUPDATE, 90, 3, false);
    SDL_Event alias = {};
    alias.type = SDL_MOUSEMOTION;
    alias.motion.windowID = platform.window_id;
    alias.motion.x = 4; alias.motion.y = 5;
    passed = passed && SDL_PushEvent(&alias) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.pointer == v2i{92, 20} && platform.num_point_results == 0
             && eyedropper_uses_tablet(&milton, &input);
    test_ink_message(hwnd, WM_POINTERUP, 93, 1, true);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.pointer == v2i{93, 20} && (input.flags & MiltonInputFlags_CLICKUP);
    tablet.PenInProximity = EASYTAB_FALSE;
    alias.motion.x = 120; alias.motion.y = 130;
    passed = passed && SDL_PushEvent(&alias) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.pointer == v2i{120, 130} && !eyedropper_uses_tablet(&milton, &input);

    milton.current_mode = MiltonMode::PEN;
    SDL_Event space = {};
    space.type = SDL_KEYDOWN;
    space.key.keysym.sym = SDLK_SPACE;
    space.key.keysym.scancode = SDL_SCANCODE_SPACE;
    passed = passed && SDL_PushEvent(&space) == 1;
    test_ink_message(hwnd, WM_POINTERDOWN, 150, 1, false);
    test_ink_message(hwnd, WM_POINTERUPDATE, 151, 2, false);
    space.type = SDL_KEYUP;
    passed = passed && SDL_PushEvent(&space) == 1;
    test_ink_message(hwnd, WM_POINTERUP, 153, 2, true);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && !platform.is_space_down && !platform.is_pointer_down
             && (input.flags & MiltonInputFlags_TRANSFORM_INPUT)
             && (input.flags & MiltonInputFlags_END_STROKE);

    SDL_SetModState(KMOD_LALT);
    test_ink_message(hwnd, WM_POINTERDOWN, 170, 1, false);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && input.mode_to_set == MiltonMode::EYEDROPPER && platform.is_pointer_down;
    milton.current_mode = MiltonMode::EYEDROPPER;
    test_ink_message(hwnd, WM_POINTERUPDATE, 171, 1, false);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.is_pointer_down && platform.num_point_results == 0;
    test_ink_message(hwnd, WM_POINTERUP, 172, 1, true);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && !platform.is_pointer_down && (input.flags & MiltonInputFlags_CLICKUP);
    milton.current_mode = MiltonMode::PEN;
    test_ink_message(hwnd, WM_POINTERDOWN, 175, 1, false);
    test_ink_message(hwnd, WM_POINTERUP, 176, 2, true);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && input.mode_to_set == MiltonMode::EYEDROPPER
             && (input.flags & MiltonInputFlags_CLICKUP) && !platform.is_pointer_down;
    tablet.PenInProximity = EASYTAB_FALSE;
    SDL_Event button = {};
    button.type = SDL_MOUSEBUTTONDOWN;
    button.button.windowID = platform.window_id;
    button.button.button = SDL_BUTTON_LEFT;
    button.button.x = 50;
    button.button.y = 50;
    passed = passed && SDL_PushEvent(&button) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && input.mode_to_set == MiltonMode::EYEDROPPER && platform.is_pointer_down;
    button.type = SDL_MOUSEBUTTONUP;
    passed = passed && SDL_PushEvent(&button) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && (input.flags & MiltonInputFlags_CLICKUP) && !platform.is_pointer_down;
    SDL_SetModState(KMOD_NONE);

    test_ink_message(hwnd, WM_POINTERDOWN, 180, 1, false);
    input = sdl_event_loop(&milton, &platform);
    int captured_flags = input.flags;
    suppress_imgui_pointer_input(&platform, true, &captured_flags);
    passed = passed && platform.imgui_pointer_captured && platform.num_point_results == 0;
    test_ink_message(hwnd, WM_POINTERUPDATE, 181, 2, false);
    input = sdl_event_loop(&milton, &platform);
    captured_flags = input.flags;
    suppress_imgui_pointer_input(&platform, false, &captured_flags);
    passed = passed && platform.imgui_pointer_captured && platform.num_point_results == 0;
    test_ink_message(hwnd, WM_POINTERUP, 183, 2, true);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && !platform.imgui_pointer_captured && platform.num_point_results == 0
             && (input.flags & MiltonInputFlags_END_STROKE);
    test_ink_message(hwnd, WM_POINTERDOWN, 190, 1, false);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.num_point_results == 1 && platform.is_pointer_down;
    test_ink_message(hwnd, WM_POINTERUP, 191, 1, true);
    sdl_event_loop(&milton, &platform);

    test_ink_message(hwnd, WM_POINTERDOWN, 200, 1, false);
    input = sdl_event_loop(&milton, &platform);
    captured_flags = input.flags;
    suppress_imgui_pointer_input(&platform, true, &captured_flags);
    platform.is_space_down = platform.is_middle_button_down = platform.is_right_button_down = true;
    platform.is_panning = true;
    ImGui::GetIO().MouseDown[0] = true;
    ImGui::GetIO().KeysDown[SDL_SCANCODE_SPACE] = true;
    ImGui::GetIO().KeyCtrl = true;
    SDL_Event focus = {};
    focus.type = SDL_WINDOWEVENT;
    focus.window.windowID = platform.window_id;
    focus.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    passed = passed && SDL_PushEvent(&focus) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && !platform.imgui_pointer_captured && !platform.is_pointer_down
             && !platform.is_space_down && !platform.is_middle_button_down && !platform.is_right_button_down
             && !platform.is_panning && !tablet.PenInProximity && !tablet.Buttons
             && !ImGui::GetIO().MouseDown[0] && !ImGui::GetIO().KeysDown[SDL_SCANCODE_SPACE]
             && !ImGui::GetIO().KeyCtrl && (input.flags & MiltonInputFlags_END_STROKE);
    focus.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    passed = passed && SDL_PushEvent(&focus) == 1;
    test_ink_message(hwnd, WM_POINTERDOWN, 210, 1, false);
    input = sdl_event_loop(&milton, &platform);
    captured_flags = input.flags;
    suppress_imgui_pointer_input(&platform, false, &captured_flags);
    passed = passed && platform.num_point_results == 1 && platform.is_pointer_down
             && !platform.imgui_pointer_captured && input.points[0].x == 210;
    test_ink_message(hwnd, WM_POINTERUP, 211, 1, true);
    sdl_event_loop(&milton, &platform);

    ink_deinit();
    EasyTab = NULL;
    ImGui::DestroyContext();
    SDL_Quit();
    if ( !passed ) {
        fprintf(stderr, "Windows Ink regression: samples, pressure, stroke boundaries, or focus recovery failed\n");
    } else {
        puts("Windows Ink regression test passed");
    }
    return passed;
}
#endif

#define INVALIDATE_COUNT(ptr, count) memset((u8*)(ptr), -1, sizeof(*(ptr)) * (count))

#define INVALIDATE(ptr) INVALIDATE_COUNT(ptr, 1)


#define COMPARE_BYTES_COUNT(ptrA, ptrB, count) \
    assert(sizeof(*(ptrA)) == sizeof(*(ptrB))), \
    compare_bytes((u8*)(ptrA), (u8*)(ptrB), sizeof(*(ptrA)) * (count) )

#define COMPARE_BYTES(ptrA, ptrB) \
    COMPARE_BYTES_COUNT(ptrA, ptrB, 1)

#define EXPECT_TRUE(expr) \
    if (!(expr)) { \
        failed_test(#expr); \
    }


void
failed_test(char* expr)
{
    fprintf(stderr, "Failed expression: [ %s ]\n", expr);
}

b32
compare_bytes(u8* bufA, u8* bufB, sz size)
{
    b32 equal = true;

    for (sz i = 0; i < size; ++i) {
        if (bufA[i] != bufB[i]) {
            equal = false;
            break;
        }
    }

    return equal;
}

static bool
test_save_load()
{
    Milton milton = {};

    PATH_CHAR* path = TO_PATH_STR("TEST_loading.mlt");

    milton_init(&milton, 0, 0, 1, path, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    auto& picker = milton.gui->picker;
    picker.controls_height = 80;
    bool layout_ok = true;
    const i32 widths[] = {160, 240, 480};
    for ( i32 width : widths ) {
        milton.gui->panel_width = (f32)width;
        gui_anchor_picker_top_right(milton.gui, 1000);
        const ColorButton* prev = NULL;
        for ( auto* swatch = picker.color_buttons; swatch; swatch = swatch->next ) {
            layout_ok = layout_ok && swatch->x >= picker.bounds.left
                        && swatch->x + swatch->w <= picker.bounds.right
                        && swatch->w == swatch->h && swatch->w > 0
                        && swatch->y >= picker.bounds.bottom + picker.controls_height
                        && (!prev || (prev->x + prev->w <= swatch->x && prev->y == swatch->y));
            prev = swatch;
        }
    }
    // A wheel shorter than the panel width stays centred while the swatches and hit area span the panel.
    milton.gui->panel_width = 240;
    milton.gui->picker_size = 120;
    gui_anchor_picker_top_right(milton.gui, 1000);
    {
        const Rect panel = get_bounds_for_picker_and_colors(&picker);
        const ColorButton* last = picker.color_buttons;
        while ( last->next ) { last = last->next; }
        layout_ok = layout_ok && picker.bounds.right - picker.bounds.left == 120
                    && panel.left == 760 && panel.right == 1000 && picker.center.x == 880
                    && picker.color_buttons->x < picker.bounds.left && last->x + last->w > picker.bounds.right
                    && gui_point_hovers(milton.gui, v2i{765, picker.center.y});
        milton.gui->picker_collapsed = true;
        layout_ok = layout_ok && !gui_point_hovers(milton.gui, picker.center);
        milton.gui->picker_collapsed = false;
    }
    milton.gui->picker_size = 0;
    gui_anchor_picker_top_right(milton.gui, 1000);
    int index = 0;
    for ( auto* swatch = picker.color_buttons; swatch; swatch = swatch->next ) {
        swatch->rgba = v4f{0.25f, index++ / 10.0f, 0.75f, 1.0f};
    }
    milton.flight_path->duration = 12.5;
    milton.flight_path->loop = true;
    push(&milton.canvas->flight_path, FlightPathKeyframe{0.0, {10, -20}, 100, 0.25f, 0, 0, 1});
    push(&milton.canvas->flight_path, FlightPathKeyframe{6.0, {300, 400}, 800, 1.5f, 1, 1});
    milton.persist->mlt_file_path = path;
    milton_save(&milton);

    Milton loaded_milton = {};

    milton_init(&loaded_milton, 0, 0, 1, TO_PATH_STR("TEST_loading.mlt"), MiltonInit_FOR_TEST);

    INVALIDATE(loaded_milton.view);
    loaded_milton.view->screen_size = milton.view->screen_size;

    INVALIDATE_COUNT(loaded_milton.brushes, 3);
    INVALIDATE_COUNT(loaded_milton.brush_sizes, 3); // We only save PEN, ERASER and PRIMITIVE

    milton_load(&loaded_milton);

    EXPECT_TRUE( COMPARE_BYTES(milton.view, loaded_milton.view) );

    EXPECT_TRUE( milton.canvas->layer_guid == loaded_milton.canvas->layer_guid );

    for ( int i = BrushEnum_PEN; i <= BrushEnum_PRIMITIVE; ++i ) {
        if ( !brush_equal(milton.brushes[i], loaded_milton.brushes[i]) ) {
            fprintf(stderr, "Brush %d did not survive save/load\n", i);
            return false;
        }
    }
    EXPECT_TRUE( COMPARE_BYTES_COUNT(milton.brush_sizes, loaded_milton.brush_sizes, BrushEnum_COUNT) );
    EXPECT_TRUE( loaded_milton.canvas->flight_path.count == 2 );
    EXPECT_TRUE( (loaded_milton.canvas->flight_path[0].center == v2l{10, -20}
                 && loaded_milton.canvas->flight_path[1].center == v2l{300, 400}
                 && loaded_milton.canvas->flight_path[1].scale == 800
                 && loaded_milton.canvas->flight_path[1].angle == 1.5f
                 && loaded_milton.canvas->flight_path[1].flipped == 1
                 && loaded_milton.canvas->flight_path[1].flythrough == 1
                 && loaded_milton.canvas->flight_path[0].scene == 1) );
    EXPECT_TRUE( loaded_milton.flight_path->duration == 12.5
                 && loaded_milton.flight_path->loop
                 && !loaded_milton.flight_path->playing
                 && loaded_milton.flight_path->playhead == 0.0 );

    auto* loaded = loaded_milton.gui->picker.color_buttons;
    bool history_ok = index == 10;
    for ( auto* swatch = picker.color_buttons; swatch && loaded; swatch = swatch->next, loaded = loaded->next ) {
        history_ok = history_ok && (COMPARE_BYTES(&swatch->rgba, &loaded->rgba));
    }
    if ( !layout_ok || !history_ok ) {
        fprintf(stderr, "Color picker regression: swatches did not fit or did not survive save/load\n");
        return false;
    }
    puts("Color picker layout and history round-trip passed");
    return true;
}

static bool
test_flight_path()
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Flight path check failed: %s\n", message); }
        passed = passed && condition;
    };

    CanvasState canvas = {};
    FlightPath path = {};
    Milton milton = {};
    CanvasView view = {};
    milton.canvas = &canvas;
    milton.flight_path = &path;
    milton.view = &view;
    path.duration = 10.0;
    path.selected_keyframe = -1;

    const f32 pi = 3.14159265358979323846f;
    push(&canvas.flight_path, FlightPathKeyframe{0.0, {100, -200}, 100, pi - 0.1f, 0});
    push(&canvas.flight_path, FlightPathKeyframe{10.0, {300, 200}, 400, -pi + 0.1f, 1});
    FlightPathKeyframe sample = {};
    check(milton_flight_path_sample(&milton, 5.0, &sample), "sample between keyframes");
    check(sample.center == v2l{200, 0}, "interpolates both coordinate axes");
    check(sample.scale == 200, "interpolates zoom logarithmically");
    check(fabsf(sample.angle - pi) < 0.001f, "rotation takes the shortest path across the wrap");
    check(sample.flipped == 1, "discrete flip changes at the midpoint");
    check(milton_flight_path_sample(&milton, 2.5, &sample) && sample.center == v2l{131, -137},
          "eases into and out of each keyframe with smoothstep");
    check(milton_flight_path_sample(&milton, -1.0, &sample) && sample.center == v2l{100, -200},
          "clamps sampling before the first keyframe");
    check(milton_flight_path_sample(&milton, 11.0, &sample) && sample.center == v2l{300, 200},
          "clamps sampling after the last keyframe");
    check(!milton_flight_path_sample(NULL, 1.0, &sample), "handles missing state");
    reset(&canvas.flight_path);
    push(&canvas.flight_path, FlightPathKeyframe{0.0, {0, 0}, 100, 0.0f, 0, 0, 0});
    push(&canvas.flight_path, FlightPathKeyframe{10.0, {1000, 500}, 100, 0.0f, 0, 0, 1});
    check(milton_flight_path_sample(&milton, 5.0, &sample)
          && sample.center == v2l{0, 0}
          && milton_flight_path_sample(&milton, 10.0, &sample)
          && sample.center == v2l{1000, 500},
          "scene keyframes hold until their timestamp and then snap");
    reset(&canvas.flight_path);
    push(&canvas.flight_path, FlightPathKeyframe{0.0, {0, 0}, 100, 0.0f, 0, 0});
    push(&canvas.flight_path, FlightPathKeyframe{5.0, {10000, 0}, 100, 0.0f, 0, 1});
    push(&canvas.flight_path, FlightPathKeyframe{10.0, {20000, 0}, 100, 0.0f, 0, 0});
    FlightPathKeyframe before = {}, through = {}, after = {};
    check(milton_flight_path_sample(&milton, 4.99, &before)
          && milton_flight_path_sample(&milton, 5.0, &through)
          && milton_flight_path_sample(&milton, 5.01, &after)
          && fabs((double)(through.center.x - before.center.x) / 0.01 - 2000.0) < 1.0
          && fabs((double)(after.center.x - through.center.x) / 0.01 - 2000.0) < 1.0,
          "flythrough keyframes preserve path velocity on both sides");

    reset(&canvas.flight_path);
    view.screen_size = {100, 100};
    view.zoom_center = view.screen_size / 2;
    view.scale = 100;
    path.playhead = 0.0;
    view.pan_center = {0, 0};
    check(milton_flight_path_add_keyframe(&milton), "captures the first keyframe");
    check(path.playhead == 0.0, "adds at the current playhead position");
    path.selected_keyframe = -1;
    path.playhead = 4.0;
    view.pan_center = {400, 0};
    check(milton_flight_path_add_keyframe(&milton), "captures the last keyframe");
    path.selected_keyframe = -1;
    path.playhead = 2.0;
    view.pan_center = {200, 0};
    check(milton_flight_path_add_keyframe(&milton), "captures an inserted keyframe");
    check(canvas.flight_path.count == 3
          && canvas.flight_path[0].time == 0.0
          && canvas.flight_path[1].time == 2.0
          && canvas.flight_path[2].time == 4.0,
          "keeps keyframes sorted by timestamp");
    view.pan_center = {300, 0};
    check(milton_flight_path_add_keyframe(&milton)
          && canvas.flight_path.count == 4
          && canvas.flight_path[2].time == 3.0
          && path.playhead == 3.0 && path.selected_keyframe == 2,
          "inserts after the selected keyframe and moves the playhead to the midpoint");
    path.selected_keyframe = -1;
    path.playhead = 2.0;
    view.pan_center = {999, 0};
    check(milton_flight_path_add_keyframe(&milton)
          && canvas.flight_path.count == 4
          && path.selected_keyframe == 1
          && canvas.flight_path[1].center == v2l{200, 0},
          "selects an existing keyframe instead of duplicating its timestamp");
    milton_flight_path_play(&milton, false);
    check(path.selected_keyframe == -1 && path.playing, "playback deselects the selected keyframe");
    milton_flight_path_stop(&milton);
    check(flight_path_playback_end(&milton) == 4.0,
          "uses the final keyframe as the playback endpoint");
    milton_flight_path_clear_selection(&milton);
    milton_flight_path_select(&milton, 1, false, false);
    milton_flight_path_select(&milton, 3, true, false);
    milton_flight_path_move_selection(&milton, 1, 0.5, false);
    check(fabs(canvas.flight_path[0].time - 0.0) < 0.001
          && fabs(canvas.flight_path[1].time - 2.5) < 0.001
          && fabs(canvas.flight_path[2].time - 3.0) < 0.001
          && fabs(canvas.flight_path[3].time - 4.5) < 0.001,
          "moves multiple selected keyframes together");
    milton_flight_path_clear_selection(&milton);
    milton_flight_path_select(&milton, 1, false, false);
    milton_flight_path_move_selection(&milton, 1, 1.0, true);
    check(fabs(canvas.flight_path[0].time - 0.0) < 0.001
          && fabs(canvas.flight_path[1].time - 3.5) < 0.001
          && fabs(canvas.flight_path[2].time - 4.0) < 0.001
          && fabs(canvas.flight_path[3].time - 5.5) < 0.001,
          "shift-drag ripples every keyframe after the dragged keyframe");
    canvas.flight_path[1].flythrough = 1;
    view.pan_center = {700, -300};
    view.scale = 900;
    view.angle = 0.75f;
    view.flipped = 1;
    check(milton_flight_path_update_keyframe(&milton, 1)
          && canvas.flight_path[1].time == 3.5
          && canvas.flight_path[1].center == v2l{700, -300}
          && canvas.flight_path[1].scale == 900
          && canvas.flight_path[1].angle == 0.75f
          && canvas.flight_path[1].flipped == 1
          && canvas.flight_path[1].flythrough == 1
          && path.selected_keyframe == 1,
          "updates the selected camera pose without changing timing or mode");
    milton_flight_path_delete_all(&milton);
    check(canvas.flight_path.count == 0 && path.selected_keyframe == -1
          && path.playhead == 0.0 && !path.playing,
          "deletes all keyframes and stops playback");
    path.playhead = 0.0;
    check(milton_flight_path_add_keyframe(&milton), "captures a replacement final keyframe");
    milton_flight_path_delete_keyframe(&milton, 0);
    check(canvas.flight_path.count == 0 && path.selected_keyframe == -1,
          "deletes the final keyframe safely");

    release(&canvas.flight_path);
    Milton video_milton = {};
    FlightVideoExport video = {};
    video_milton.flight_video = &video;
    video.width = 16;
    video.height = 16;
    video.total_frames = 3;
    video.fps_index = 0;
    video.pixels = (u8*)mlt_calloc((size_t)video.width * video.height * 4, 1,
                                  "Flight video test pixels");
    video.file = platform_fopen(TO_PATH_STR("TEST_flight_video.avi"), TO_PATH_STR("wb"));
    check(video.file != NULL, "opens an AVI output for validation");
    if ( video.file ) {
        check(flight_video_write_avi_header(&video_milton), "writes an MJPEG AVI header");
        check(flight_video_write_avi_frame(&video_milton)
              && flight_video_write_avi_frame(&video_milton)
              && flight_video_write_avi_frame(&video_milton),
              "writes indexed MJPEG frames");
        flight_video_close_avi(&video_milton, true);
        FILE* file = platform_fopen(TO_PATH_STR("TEST_flight_video.avi"), TO_PATH_STR("rb"));
        char signature[12] = {};
        check(file && fread(signature, 1, sizeof(signature), file) == sizeof(signature)
              && memcmp(signature, "RIFF", 4) == 0
              && memcmp(signature + 8, "AVI ", 4) == 0,
              "produces a valid RIFF AVI signature");
        if ( file ) { fclose(file); }
#if defined(_WIN32)
        DeleteFileW(TO_PATH_STR("TEST_flight_video.avi"));
#else
        remove("TEST_flight_video.avi");
#endif
    }
    mlt_free(video.pixels, "Flight video test pixels");
    video.pixels = NULL;
    release(&video.indices);
    MiltonSettings video_settings = {};
    FlightVideoExport command_export = {};
    Milton command_milton = {};
    command_milton.settings = &video_settings;
    command_milton.flight_video = &command_export;
    strcpy(video_settings.ffmpeg_path, "/tools/ffmpeg");
    command_export.format = FlightVideoFormat_MP4;
    command_export.fps_index = 2;
    command_export.quality_index = 1;
    PATH_STRCPY(command_export.output_path, TO_PATH_STR("flight.mp4"));
    check(milton_flight_video_build_ffmpeg_command(&command_milton, NULL)
          && strstr(command_export.command, "libx264") != NULL
          && strstr(command_export.command, "-framerate 60") != NULL
          && strstr(command_export.command, "flight_%06d.png") != NULL,
          "builds an explicit MP4 FFmpeg command");
    command_export.format = FlightVideoFormat_WEBM;
    check(milton_flight_video_build_ffmpeg_command(&command_milton, NULL)
          && strstr(command_export.command, "libvpx-vp9") != NULL,
          "builds an explicit WebM FFmpeg command");
    if ( const char* ffmpeg = getenv("MILTON_TEST_FFMPEG") ) {
        char version[256] = {};
        check(platform_ffmpeg_verify(ffmpeg, version, sizeof(version))
              && strstr(version, "ffmpeg version") != NULL,
              "verifies an actual FFmpeg executable");
        char command[MAX_PATH * 2] = {};
        snprintf(command, sizeof(command), "\"%s\" -version", ffmpeg);
        void* process = platform_process_start(command);
        check(process != NULL, "starts an FFmpeg verification process");
        b32 finished = false;
        int exit_code = 1;
        u64 started = SDL_GetPerformanceCounter();
        while ( process && !finished
                && (SDL_GetPerformanceCounter() - started) < 5 * SDL_GetPerformanceFrequency() ) {
            platform_process_poll(process, &finished, &exit_code);
            if ( !finished ) { SDL_Delay(10); }
        }
        if ( process && !finished ) { platform_process_stop(process); }
        check(finished && exit_code == 0, "FFmpeg process exits successfully");
    }
    fprintf(passed ? stdout : stderr, "Flight path interpolation and keyframe ordering: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_background_picker_deferred()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = ImVec2(600, 500);
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    Milton milton = {};
    milton_init(&milton, 600, 500, 1, TO_PATH_STR("background-picker-test.mlt"), MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    bool passed = true;
    auto check = [&](bool ok, const char* message) {
        if ( !ok ) { fprintf(stderr, "Background picker FAILED: %s\n", message); passed = false; }
    };
    for ( int source = BackgroundPickerSource_SWATCH; source <= BackgroundPickerSource_MENU; ++source ) {
        milton_set_background_color(&milton, v3f{0.7f, 0.3f, 0.2f});
        v3f original = milton.view->background_color;
        ImVec2 pos = {};
        auto frame = [&](ImVec2 mouse, bool down, bool show = true) {
            io.MousePos = mouse;
            io.MouseDown[0] = down;
            ImGui::NewFrame();
            milton.gui->background_picker_active = false;
            MiltonInput input = {};
            ImGui::SetNextWindowPos(ImVec2(20, 20));
            ImGui::SetNextWindowSize(ImVec2(500, 450));
            ImGui::Begin("##background-test", NULL, ImGuiWindowFlags_NoDecoration);
            ImGui::PushItemWidth(200);
            pos = ImGui::GetCursorScreenPos();
            if ( show ) { gui_background_picker(&milton, (BackgroundPickerSource)source); }
            ImGui::PopItemWidth();
            gui_commit_background_picker(&input, &milton);
            ImGui::End();
            ImGui::Render();
            return input.flags;
        };
        frame(ImVec2(0, 0), false);
        ImVec2 start = source == BackgroundPickerSource_SWATCH
                       ? ImVec2(pos.x + 45, pos.y + 45) : ImVec2(pos.x + 30, pos.y + 10);
        frame(start, true);
        int flags = frame(ImVec2(start.x + 35, start.y + 12), true);
        check(milton.gui->background_picker_source == source, "drag must retain a pending color");
        check(milton.view->background_color == original && !(flags & MiltonInputFlags_FULL_REFRESH),
              "drag must not change the canvas or request reconstruction");
        check(milton.renderer->background_color == original, "renderer background must remain unchanged during drag");
        check(milton.renderer->preview_background, "drag must show a live canvas preview");
        v3f pending = milton.gui->pending_background_color;
        check(pending != original, "drag must update the picker preview");
        flags = frame(ImVec2(start.x + 35, start.y + 12), false);
        check(milton.view->background_color == pending && (flags & MiltonInputFlags_FULL_REFRESH)
              && (flags & MiltonInputFlags_BACKGROUND_CHANGED)
              && milton.gui->background_picker_source == BackgroundPickerSource_NONE
              && !milton.renderer->preview_background,
              "release must apply the final color once");
        check(milton.canvas->history.count > 0
              && peek(&milton.canvas->history)->type == HistoryElement_BACKGROUND_COLOR,
              "completed adjustment must create a background undo entry");
        flags = frame(ImVec2(0, 0), false);
        check(!(flags & MiltonInputFlags_FULL_REFRESH), "idle frames must not request another refresh");
        original = milton.view->background_color;
        frame(start, true);
        frame(ImVec2(start.x + 20, start.y + 10), true);
        pending = milton.gui->pending_background_color;
        frame(ImVec2(start.x + 20, start.y + 10), true, false);
        check(milton.view->background_color == original, "closing while held must not apply before release");
        flags = frame(ImVec2(start.x + 20, start.y + 10), false, false);
        check(milton.view->background_color == pending && (flags & MiltonInputFlags_FULL_REFRESH),
              "closing the picker must commit the pending color on release");
        milton.gui->pending_background_color = milton.view->background_color;
        milton.gui->background_picker_source = source;
        flags = frame(ImVec2(0, 0), false, false);
        check(!(flags & MiltonInputFlags_FULL_REFRESH), "unchanged color must not trigger reconstruction");
    }
    const f32 scales[] = {0.5f, 0.75f, 1.0f, 1.5f, 2.0f};
    for ( f32 scale : scales ) {
        milton.gui->scale = scale;
        io.FontGlobalScale = scale;
        io.DisplaySize = ImVec2(max(400.0f, scale*600), max(320.0f, scale*500));
        gui_anchor_picker_top_right(milton.gui, (i32)io.DisplaySize.x);
        ImGuiWindow* popup = NULL;
        for ( int frame = 0; frame < 4; ++frame ) {
            io.MousePos = ImVec2(0, 0);
            io.MouseDown[0] = false;
            ImGui::NewFrame();
            ImGui::Begin("##background-layout");
            if ( frame == 0 ) { ImGui::OpenPopup("bg_picker"); }
            gui_background_picker_popup(&milton);
            if ( GImGui->OpenPopupStack.Size > 0 ) {
                popup = GImGui->OpenPopupStack.back().Window;
            }
            ImGui::End();
            ImGui::Render();
        }
        check(popup != NULL, "anchored picker must open");
        if ( popup ) {
            check(fabsf(popup->Pos.x + popup->Size.x - (milton.gui->picker.panel_left - scale*6)) <= 1.0f,
                  "picker must sit just left of the colour panel");
            check(fabsf(popup->Pos.y - scale*6) <= 1.0f,
                  "picker must stay pinned to the top margin");
            check(fabsf(popup->Size.x - scale*230) <= 1.0f,
                  "picker must be no wider than Tool Options");
            check(popup->Pos.y >= 0 && popup->Pos.x + popup->Size.x <= io.DisplaySize.x,
                  "picker must fit entirely inside the canvas viewport");
            check(popup->SizeContents.x <= popup->Size.x + 1.0f,
                  "picker controls and hint must not overflow at small scales");
        }
    }
    {
        // Clicking the wheel's bottom-left background swatch requests the popup; elsewhere it doesn't.
        milton.gui->visible = true;
        milton.gui->picker_collapsed = false;
        gui_anchor_picker_top_right(milton.gui, (i32)io.DisplaySize.x);
        const ColorPicker& picker = milton.gui->picker;
        const f32 r = (f32)picker.bounds_radius_px;
        auto click = [&](f32 nx, f32 ny) {
            if ( GImGui->OpenPopupStack.Size > 0 ) { ImGui::ClosePopupToLevel(0, false); }
            milton.gui->background_picker_requested = false;
            gui_deactivate(milton.gui);
            const v2i point = { (i32)(picker.center.x + nx*r), (i32)(picker.center.y + ny*r) };
            gui_background_picker_press(milton.gui, point, true);
            const b32 requested = milton.gui->background_picker_requested;
            milton.gui->background_picker_requested = false;
            MiltonInput input = {};
            input.input_count = 1;
            input.points[0] = v2l{ point.x, point.y };
            gui_consume_input(milton.gui, &input);
            return requested && !milton.gui->background_picker_requested;
        };
        const v3f hsv = milton.gui->picker.data.hsv;
        check(click(-0.80f, 0.80f) && milton.gui->picker.data.hsv == hsv,
              "pressing the background swatch must request the popup once without changing the colour");
        check(!click(0.80f, 0.80f) && !click(-0.80f, -0.80f),
              "clicks away from the background swatch must not open the popup");

        // A press on the wheel while the popup is open closes it right away and reaches the wheel.
        auto open_frame = [&](ImVec2 mouse, bool down) {
            io.MousePos = mouse;
            io.MouseDown[0] = down;
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(20, 20));
            ImGui::Begin("##picker_hsv_test", NULL, ImGuiWindowFlags_NoDecoration);
            if ( milton.gui->background_picker_requested ) {
                milton.gui->background_picker_requested = false;
                ImGui::OpenPopup("bg_picker");
                milton.gui->background_picker_popup_id = ImGui::GetID("bg_picker");
            }
            gui_background_picker_popup(&milton);
            ImGui::End();
            ImGui::Render();
        };
        milton.gui->background_picker_requested = true;
        open_frame(ImVec2(0, 0), false);
        open_frame(ImVec2(0, 0), false);
        ImGuiWindow* popup = GImGui->OpenPopupStack.Size ? GImGui->OpenPopupStack.back().Window : NULL;
        check(popup != NULL, "background popup must open");
        const v2i wheel = { (i32)picker.center.x, (i32)(picker.center.y - 0.85f*r) };
        const v2i canvas_point = { 5, (i32)io.DisplaySize.y - 5 };
        if ( popup ) {
            const v2i inside = { (i32)(popup->Pos.x + popup->Size.x*0.5f), (i32)(popup->Pos.y + popup->Size.y*0.5f) };
            check(!gui_background_picker_press(milton.gui, inside, true)
                  && !gui_background_picker_press(milton.gui, canvas_point, true)
                  && GImGui->OpenPopupStack.Size == 1,
                  "presses inside the popup or on the canvas must leave it to ImGui");
        }
        check(gui_background_picker_press(milton.gui, wheel, true) && GImGui->OpenPopupStack.Size == 0,
              "a press on the wheel must close the popup immediately");
        open_frame(ImVec2((f32)wheel.x, (f32)wheel.y), true);
        check(!io.WantCaptureMouse, "the closing press must not be captured by ImGui");
        open_frame(ImVec2((f32)wheel.x, (f32)wheel.y), false);
        check(!gui_background_picker_press(milton.gui, wheel, true) && !milton.gui->background_picker_requested,
              "a closed popup must not be closed again");

        // Swatch presses toggle the popup at press time, with no frames needed in between (Milton only
        // renders on events, and a quick click's points never reach gui_consume_input).
        const v2i swatch = { (i32)(picker.center.x - 0.80f*r), (i32)(picker.center.y + 0.80f*r) };
        for ( int i = 0; i < 3; ++i ) {
            check(!gui_background_picker_press(milton.gui, swatch, true) && milton.gui->background_picker_requested,
                  "a swatch press must open the closed popup");
            open_frame(ImVec2(0, 0), false);
            check(GImGui->OpenPopupStack.Size == 1, "background popup must reopen");
            check(gui_background_picker_press(milton.gui, swatch, true) && GImGui->OpenPopupStack.Size == 0
                  && !milton.gui->background_picker_requested,
                  "a swatch press must close the open popup without reopening it");
        }
        check(!gui_background_picker_press(milton.gui, swatch, false) && !milton.gui->background_picker_requested,
              "an Alt press on the swatch must not open the popup");
    }
    arena_free(&milton.root_arena);
    ImGui::DestroyContext();
    fprintf(passed ? stdout : stderr, "Background picker deferred swatch/menu drag and close: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_picker_slider_input()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = ImVec2(320, 160);
    io.KeyMap[ImGuiKey_Enter] = 13;
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    v3f hsv = {240.0f, 0.0f, 1.0f};
    ImVec2 track = {}, field = {};
    auto frame = [&](ImVec2 mouse, bool down, bool enter = false) {
        io.MousePos = mouse;
        io.MouseDown[0] = down;
        io.KeysDown[13] = enter;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(5, 5));
        ImGui::SetNextWindowSize(ImVec2(300, 140));
        ImGui::Begin("##test_picker_slider", NULL, ImGuiWindowFlags_NoDecoration);
        const auto& style = ImGui::GetStyle();
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const f32 y = start.y + ImGui::GetFrameHeight() * 0.5f;
        const f32 x = start.x + ImGui::CalcTextSize("S").x + style.ItemSpacing.x;
        track = ImVec2(x + 50, y);
        field = ImVec2(x + 100 + style.ItemSpacing.x + 15, y);
        gui_picker_slider_row("S", "%", &hsv, 1, 100, 30);
        ImGui::End();
        ImGui::Render();
    };
    frame(ImVec2(0, 0), false);
    frame(track, true);
    bool passed = fabsf(hsv.s - 0.5f) < 0.01f;
    frame(track, false);
    frame(field, true);
    frame(field, false);
    io.AddInputCharactersUTF8("75");
    frame(field, false);
    frame(field, false, true);
    passed = passed && fabsf(hsv.s - 0.75f) < 0.01f && hsv.h == 240.0f && hsv.v == 1.0f;
    ImGui::DestroyContext();
    if ( !passed ) {
        fprintf(stderr, "HSV slider did not respond to dragging or typed input\n");
    }
    return passed;
}

static bool
test_hud_picker()
{
    MiltonGui gui = {};
    gui.scale = 1.0f;
    gui.picker.data.hsv = {0.0f, 1.0f, 1.0f};
    v2i screen = {800, 600};

    // The HUD stays centred on the cursor, even near a corner.
    gui_hud_picker_open(&gui, v2i{5, 5}, screen);
    bool passed = gui.hud_visible && gui.hud.center.x == 5 && gui.hud.center.y == 5;

    gui_hud_picker_open(&gui, v2i{400, 300}, screen);
    passed = passed && gui_point_hovers(&gui, v2i{0, 0}) && gui.hud.data.hsv.s == 1.0f;

    // Dragging on the top of the wheel picks hue 90 and writes it through to the main picker.
    MiltonInput input = {};
    input.input_count = 1;
    input.points[0] = v2l{400, 300 - (i64)gui.hud.wheel_radius};
    passed = passed && gui_consume_input(&gui, &input) && gui.owns_user_input;
    passed = passed && fabsf(gui.picker.data.hsv.h - 90.0f) < 1.0f && gui.picker.data.hsv.s == 1.0f;

    // Releasing the chord mid-drag still swallows the rest of the stroke without changing colour.
    gui_hud_picker_close(&gui);
    input.points[0] = v2l{400 + (i64)gui.hud.wheel_radius, 300};
    passed = passed && !gui_point_hovers(&gui, v2i{0, 0}) && gui_consume_input(&gui, &input);
    passed = passed && fabsf(gui.picker.data.hsv.h - 90.0f) < 1.0f;
    gui_deactivate(&gui);
    passed = passed && !gui.hud_owns_input && !gui.owns_user_input;
    if ( !passed ) {
        fprintf(stderr, "Shift+Alt HUD picker did not place, pick, or release correctly\n");
    }
    return passed;
}

static bool
test_eyedropper_preview()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) {
        fprintf(stderr, "Cannot initialize eyedropper cursor test: %s\n", SDL_GetError());
        return false;
    }
    SDL_Window* window = SDL_CreateWindow("Eyedropper cursor test", 0, 0, 64, 64, SDL_WINDOW_HIDDEN);
    if ( !window ) {
        fprintf(stderr, "Cannot create eyedropper test window: %s\n", SDL_GetError());
        SDL_Quit();
        return false;
    }
    MiltonGui gui = {};
    PlatformState platform = {};
    gui.picker.bounds_radius_px = 40;
    platform.cursor_pick = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
    if ( !platform.cursor_pick ) {
        fprintf(stderr, "Cannot create eyedropper test crosshair: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    SDL_SetCursor(platform.cursor_pick);
    u32 pixels[4] = {};
    Eyedropper eyedropper = {};
    eyedropper.buffer = (u8*)pixels;
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Eyedropper preview FAILED: %s\n", message); passed = false; }
    };
    const v4i colors[] = {{0, 0, 255, 255}, {255, 0, 0, 255},
                          {23, 147, 211, 255}, {102, 102, 102, 255}};
    for ( int unit = 1; unit <= 2; ++unit ) {
        for ( v4i color : colors ) {
            pixels[3] = (u32)color.r | ((u32)color.g << 8) | ((u32)color.b << 16) | (255u << 24);
            eyedropper_input(&eyedropper, &gui, 2, 2, v2i{1, 1});
            const v3f selected = gui_get_picker_rgb(&gui);
            check((i32)roundf(selected.r * 255) == color.r && (i32)roundf(selected.g * 255) == color.g
                  && (i32)roundf(selected.b * 255) == color.b, "resulting HSV must preserve the sampled RGB channels");
            platform_update_eyedropper_cursor(&platform, gui_get_picker_rgb(&gui), (f32)unit);
            check(platform.cursor_eyedropper && SDL_GetCursor() == platform.cursor_eyedropper,
                  "sampled color must install a native cursor without presenting a GPU frame");
            SDL_Cursor* cursor = platform.cursor_eyedropper;
            platform.pointer = {319, 199};
            platform_update_eyedropper_cursor(&platform, gui_get_picker_rgb(&gui), (f32)unit);
            check(platform.cursor_eyedropper == cursor, "cursor movement must not rebuild swatch resources");
            SDL_Surface* surface = pick_cursor_surface(unit, true, platform.cursor_eyedropper_color);
            check(surface != NULL, "native cursor pixels must be available");
            if ( surface ) {
                auto pixel = [&](int x, int y) {
                    return ((u32*)((u8*)surface->pixels + y * unit * surface->pitch))[x * unit];
                };
                check(pixel(35, 35) == SDL_MapRGBA(surface->format, (u8)color.r, (u8)color.g, (u8)color.b, 255)
                      && pixel(33, 33) == SDL_MapRGBA(surface->format, 0, 0, 0, 255)
                      && pixel(34, 34) == SDL_MapRGBA(surface->format, 255, 255, 255, 255),
                      "native swatch must preserve the sampled color and contrasting borders");
                check(pixel(15, 15) == 0, "native swatch must not cover the sampling hotspot");
                SDL_FreeSurface(surface);
            }
            pixels[0] = color_v4f_to_u32(v4f{0, 1, 0, 1});
            eyedropper_input(&eyedropper, &gui, 2, 2, v2i{0, 0});
            check(gui_get_picker_rgb(&gui) == v3f{0, 1, 0}, "top-left pixel must be sampled using zero-based bounds");
            eyedropper_input(&eyedropper, &gui, 2, 2, v2i{2, 2});
            check(gui_get_picker_rgb(&gui) == v3f{0, 1, 0}, "out-of-bounds tablet coordinates must not read past the sample image");
            pixels[1] = color_v4f_to_u32(v4f{0, 0, 1, 1});
            eyedropper.sample_view.scale = 100;
            eyedropper.sample_view.screen_size = {2, 2};
            eyedropper.sample_view.zoom_center = {1, 1};
            CanvasView transformed = eyedropper.sample_view;
            transformed.pan_center.x = 100;
            eyedropper_input(&eyedropper, &gui, 2, 2, v2i{0, 0}, &transformed);
            check(gui_get_picker_rgb(&gui) == v3f{0, 0, 1}, "sampling a cached frame must account for a newer camera pan");
            transformed = eyedropper.sample_view;
            transformed.flipped = true;
            eyedropper_input(&eyedropper, &gui, 2, 2, v2i{0, 0}, &transformed);
            check(gui_get_picker_rgb(&gui) == v3f{0, 0, 1}, "sampling a cached frame must account for a flipped camera");
        }
    }
    Milton mode = {};
    Eyedropper empty = {};
    mode.current_mode = MiltonMode::EYEDROPPER;
    mode.eyedropper = &empty;
    mode.platform = &platform;
    milton_leave_mode(&mode);
    check(SDL_GetCursor() == platform.cursor_pick, "leaving eyedropper mode must remove the color swatch immediately");
    SDL_SetCursor(SDL_GetDefaultCursor());
    platform_update_eyedropper_cursor(&platform, v3f{0, 1, 0}, 1);
    check(SDL_GetCursor() == SDL_GetDefaultCursor(), "color updates must not replace the normal UI cursor");
    if ( platform.cursor_eyedropper ) { SDL_FreeCursor(platform.cursor_eyedropper); }
    SDL_FreeCursor(platform.cursor_pick);
    SDL_DestroyWindow(window);
    SDL_Quit();
    fprintf(passed ? stdout : stderr, "Native eyedropper color, DPI and pointer-independent caching: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_blur_tool_ui()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = ImVec2(1000, 800);
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    Milton milton = {};
    milton_init(&milton, 1000, 800, 1, NULL, MiltonInit_FOR_TEST);
    milton.current_mode = MiltonMode::BLUR;
    milton.brushes[BrushEnum_BLUR].alpha = 0.9f;
    MiltonInput input = {};
    input.mode_to_set = MiltonMode::MODE_COUNT;
    auto frame = [&](ImVec2 mouse, bool down) {
        io.MousePos = mouse;
        io.MouseDown[0] = down;
        ImGui::NewFrame();
        gui_brush_window(&input, nullptr, &milton, nullptr, false);
        ImGui::Render();
    };
    frame(ImVec2(900, 700), false);
    frame(ImVec2(900, 700), false);
    ImGuiWindow* tools = ImGui::FindWindowByName("Tools");
    ImGuiWindow* options = ImGui::FindWindowByName("Tool Options (Blur)###brush_options");
    bool passed = tools && options;
    if ( passed ) {
        ImVec2 strength(options->Pos.x + 6 + 55,
                        options->Pos.y + options->TitleBarHeight() + 4 + ImGui::GetFrameHeight() * 0.5f);
        frame(strength, true);
        frame(strength, false);
        passed = milton.brushes[BrushEnum_BLUR].alpha > 0.4f
                 && milton.brushes[BrushEnum_BLUR].alpha < 0.6f;
        ImVec2 blur_button(tools->Pos.x + 4 + 15,
                           tools->Pos.y + 4 + 2 * (30 + ImGui::GetStyle().ItemSpacing.y) + 15);
        frame(blur_button, true);
        frame(blur_button, false);
        passed = passed && input.mode_to_set == MiltonMode::BLUR;
    }
    if ( !passed ) {
        fprintf(stderr, "Blur UI: tools=%p options=%p alpha=%f mode=%d scale=%f\n",
                tools, options, milton.brushes[BrushEnum_BLUR].alpha, (int)input.mode_to_set, milton.gui->scale);
    }
    fprintf(passed ? stdout : stderr, "Blur toolbar, tool-pane title and strength slider: %s\n", passed ? "passed" : "FAILED");
    arena_free(&milton.root_arena);
    ImGui::DestroyContext();
    return passed;
}

static bool
test_navigation_preview()
{
    RenderSettings settings = {};
    CanvasView view = {};
    view.scale = 512;
    auto update = [&](bool navigating, bool drawing, u32 now) {
        return update_navigation_preview(&settings, view, view.scale, navigating, drawing, now);
    };
    bool passed = !update(false, false, 0);
    view.pan_center.x = 100;
    passed = passed && update(false, false, 100);
    settings.do_full_redraw = false;
    passed = passed && update(false, false, 219);
    passed = passed && !update(false, false, 220)
             && settings.do_full_redraw;
    settings.do_full_redraw = false;
    passed = passed && !update(false, false, 221)
             && !settings.do_full_redraw;
    view.scale /= 2;
    passed = passed && update(false, false, 230);
    passed = passed && !update(false, true, 231);

    passed = passed && update(true, false, 300);
    passed = passed && update(true, false, 5300);
    passed = passed && update(true, true, 10300);
    passed = passed && update(false, false, 10301);
    view.angle = 0.05f;
    passed = passed && update(false, false, 10400);
    passed = passed && update(false, false, 10519);
    passed = passed && !update(false, false, 10520);
    passed = passed && update(true, false, 10600);
    passed = passed && !update(false, true, 10601);

    view.angle = 0.1f;
    passed = passed && update(true, false, 0xFFFFFFD0u);
    passed = passed && update(false, false, 20);
    passed = passed && !update(false, false, 80);
    passed = passed && update(true, false, 200);
    passed = passed && update(false, false, 319);
    passed = passed && !update(false, false, 320);

    Selection selection = {};
    Milton milton = {};
    milton.selection = &selection;
    auto selection_preview = [&](u32 now) {
        return update(selection_is_dragging(&milton), false, now);
    };
    selection.armed = true;
    selection.state = SelState_LASSO;
    passed = passed && !selection_preview(400);
    selection.state = SelState_MOVE;
    passed = passed && selection_preview(500) && selection_preview(5500);
    selection.state = SelState_IDLE;
    passed = passed && selection_preview(5619) && !selection_preview(5620);
    selection.xform_mode = true;
    passed = passed && !selection_preview(5700);
    selection.state = SelState_XFORM_DRAG;
    passed = passed && selection_preview(5800) && selection_preview(10800);
    selection.state = SelState_IDLE;
    passed = passed && selection_preview(10919) && !selection_preview(10920);
    fprintf(passed ? stdout : stderr, "Navigation preview held controls, settling, redraw, drawing cancellation and timer wrap: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_input_priority()
{
    if ( SDL_Init(SDL_INIT_EVENTS) != 0 ) {
        fprintf(stderr, "Input priority: cannot initialize SDL events: %s\n", SDL_GetError());
        return false;
    }
    ImGui::CreateContext();
    SDL_SetModState(KMOD_NONE);
    SDL_Event key = {};
    key.type = SDL_KEYDOWN;
    key.key.keysym.sym = SDLK_z;
    key.key.keysym.scancode = SDL_SCANCODE_Z;
    key.key.keysym.mod = KMOD_LCTRL;
    bool passed = SDL_PushEvent(&key) == 1;
    CanvasTileCache cache = {};
    cache.can_build = true;
    cache.deadline = ~0ULL;
    passed = passed && !tile_time_available(&cache) && !cache.can_build;
    cache.can_build = true;
    cache.jobs = 1;
    passed = passed && !tile_time_available(&cache) && !cache.can_build;
    SDL_Event queued = {};
    passed = passed && SDL_PeepEvents(&queued, 1, SDL_GETEVENT, SDL_KEYDOWN, SDL_KEYDOWN) == 1
             && queued.key.keysym.sym == SDLK_z && queued.key.keysym.mod == KMOD_LCTRL;
    cache.can_build = true;
    passed = passed && tile_time_available(&cache);
    SDL_Event mouse = {};
    mouse.type = SDL_MOUSEMOTION;
    passed = passed && SDL_PushEvent(&mouse) == 1 && tile_time_available(&cache);
    passed = passed && SDL_PeepEvents(&queued, 1, SDL_GETEVENT, SDL_MOUSEMOTION, SDL_MOUSEMOTION) == 1;
    mouse.type = SDL_MOUSEWHEEL;
    passed = passed && SDL_PushEvent(&mouse) == 1
             && !tile_time_available(&cache) && !cache.can_build;
    passed = passed && SDL_PeepEvents(&queued, 1, SDL_GETEVENT, SDL_MOUSEWHEEL, SDL_MOUSEWHEEL) == 1;

    Milton milton = {};
    MiltonSettings settings = {};
    PlatformState platform = {};
    MiltonInput input = {};
    milton.settings = &settings;
    set_default_bindings(&settings.bindings);
    shortcut_handle_key(&milton, &platform, &key, &input, false);
    passed = passed && (input.flags & MiltonInputFlags_UNDO);
    SDL_SetModState(KMOD_LCTRL);
    key.key.keysym.mod = KMOD_NONE;
    input.flags = 0;
    shortcut_handle_key(&milton, &platform, &key, &input, false);
    passed = passed && !(input.flags & MiltonInputFlags_UNDO);

    SDL_SetModState(KMOD_NONE);
    binding(&settings.bindings, Modifier_SPACE, 'z', Action_UNDO);
    platform.is_space_down = true;
    shortcut_handle_key(&milton, &platform, &key, &input, false);
    passed = passed && (input.flags & MiltonInputFlags_UNDO);
    ImGui::GetIO().WantCaptureKeyboard = true;
    key.key.keysym.mod = KMOD_LALT;
    shortcut_handle_key(&milton, &platform, &key, &input, false);
    passed = passed && ImGui::GetIO().KeyAlt && !ImGui::GetIO().KeyCtrl;
    ImGui::DestroyContext();
    SDL_Quit();
    fprintf(passed ? stdout : stderr,
            "Input priority: queued keys preempt first/subsequent tile jobs without consumption; event-time shortcut modifiers: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_brush_resize_by_distance()
{
    MiltonDragBrush drag = {};
    drag.outline_point = v2i{100, 100};
    i32 radius = 7;
    // A tap that never moves keeps the size; any drag, even a short one, sizes the diameter to the
    // screen distance in any direction, including after coming back near the start.
    bool passed = !drag_brush_distance_radius(&drag, v2i{100, 100}, &radius) && radius == 7;
    passed = passed && drag_brush_distance_radius(&drag, v2i{103, 100}, &radius) && radius == 2;
    passed = passed && drag_brush_distance_radius(&drag, v2i{100, 110}, &radius) && radius == 5;
    passed = passed && drag_brush_distance_radius(&drag, v2i{70, 60}, &radius) && radius == 25;
    passed = passed && drag_brush_distance_radius(&drag, v2i{101, 100}, &radius) && radius == 1;
    passed = passed && drag_brush_distance_radius(&drag, v2i{2000, 100}, &radius) && radius == MILTON_MAX_BRUSH_SIZE;
    if ( !passed ) { fprintf(stderr, "Ctrl+Alt distance brush resize did not size correctly\n"); }
    return passed;
}

static bool
test_brush_resize_priority()
{
    Milton milton = {};
    MiltonGui gui = {};
    CanvasView view = {};
    MiltonDragBrush drag = {};
    view.scale = 1024;
    milton.gui = &gui;
    milton.view = &view;
    milton.drag_brush = &drag;
    milton.current_mode = MiltonMode::PEN;
    milton.brush_sizes[BrushEnum_PEN] = 20;
    bool passed = !brush_resize_active(&milton, 0);
    milton_increase_brush_size(&milton);
    u32 changed_at = milton.render_settings.brush_resize_changed_at;
    passed = passed && milton_get_brush_radius(&milton) == 21
             && brush_resize_active(&milton, changed_at)
             && brush_resize_active(&milton, changed_at + 119)
             && !brush_resize_active(&milton, changed_at + 120);
    milton.current_mode = MiltonMode::DRAG_BRUSH_SIZE;
    drag.brush_idx = BrushEnum_PEN;
    passed = passed && brush_resize_active(&milton, 1000) && brush_resize_active(&milton, 6000);
    milton.brushes[BrushEnum_PEN].shape = BrushShape_RECTANGLE;
    milton.brushes[BrushEnum_PEN].shape_aspect = 0.25f;
    i32 shape = 0;
    f32 aspect = 1, angle = 0;
    get_outline_shape(&milton, &shape, &aspect, &angle);
    passed = passed && shape == BrushShape_RECTANGLE && aspect == 0.25f;
    milton.current_mode = MiltonMode::PEN;
    passed = passed && brush_resize_active(&milton, 6119) && !brush_resize_active(&milton, 6120);
    gui.flags |= MiltonGuiFlags_SHOWING_PREVIEW;
    passed = passed && brush_resize_active(&milton, 7000) && brush_resize_active(&milton, 12000);
    milton.working_stroke.num_points = 1;
    passed = passed && !brush_resize_active(&milton, 12001);
    milton.working_stroke.num_points = 0;
    gui.flags &= ~MiltonGuiFlags_SHOWING_PREVIEW;
    passed = passed && !brush_resize_active(&milton, 12002);
    fprintf(passed ? stdout : stderr, "Brush resizing: keyboard, held scrub, slider, shape, settling and drawing priority: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_blur_performance(Milton* milton)
{
    const int width = 1920, height = 1080;
    auto* r = milton->renderer;
    auto* view = milton->view;
    view->screen_size = {width, height};
    view->zoom_center = {width / 2, height / 2};
    gpu_resize(r, view);
    gpu_update_canvas(r, milton->canvas, view);
    glViewport(0, 0, width, height);
    Layer* layer = milton->canvas->working_layer;
    auto add = [&](int index, u32 flags) {
        Stroke stroke = {};
        stroke.id = milton->canvas->stroke_id_count++;
        stroke.layer_id = layer->id;
        stroke.num_points = 2;
        stroke.points = arena_alloc_array(&milton->canvas->arena, 2, v2l);
        stroke.pressures = arena_alloc_array(&milton->canvas->arena, 2, f32);
        int y = 180 + (index % 12) * 55;
        stroke.points[0] = raster_to_canvas(view, v2l{400, y});
        stroke.points[1] = raster_to_canvas(view, v2l{1450, y + 100});
        stroke.pressures[0] = stroke.pressures[1] = 1;
        stroke.flags = flags;
        stroke.brush = default_brush();
        stroke.brush.radius = 64 * view->scale;
        stroke.brush.alpha = 0.6f;
        stroke.brush.color = to_premultiplied(v3f{0.2f + 0.04f * index, 0.5f, 0.75f}, 0.6f);
        stroke.brush.pressure_size = 0;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        layer::layer_push_stroke(layer, stroke);
    };
    for ( int i = 0; i < 12; ++i ) { add(i, 0); }
    for ( int i = 0; i < 12; ++i ) { add(i, StrokeFlag_BLUR); }
    float background_alpha = 0.0f;
    auto draw = [&](bool uncached = false, bool preview = false) {
        if ( uncached ) { r->replay_valid = false; }
        gpu_clip_strokes_and_update(&milton->root_arena, r, view, view->scale, milton->canvas->root_layer,
                                    &milton->working_stroke, 0, 0, width, height,
                                    preview ? ClipFlags_NAVIGATION_PREVIEW : ClipFlags_JUST_CLIP);
        gpu_render_canvas(r, 0, 0, width, height, background_alpha, preview);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        u8 pixel[4];
        glReadPixels(width / 2, height / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    };
    auto measure = [&](bool uncached, bool preview = false) {
        draw(uncached, preview);
        u64 start = SDL_GetPerformanceCounter();
        for ( int i = 0; i < 8; ++i ) { draw(uncached, preview); }
        return 1000.0 * (SDL_GetPerformanceCounter() - start) / (8 * SDL_GetPerformanceFrequency());
    };
    double blur_ms = measure(true);
    double cached_blur_ms = measure(false);
    Stroke* working = &milton->working_stroke;
    working->layer_id = layer->id;
    working->num_points = 2;
    working->points[0] = raster_to_canvas(view, v2l{700, 500});
    working->points[1] = raster_to_canvas(view, v2l{1250, 570});
    working->pressures[0] = working->pressures[1] = 1;
    working->flags = 0;
    working->brush = default_brush();
    working->brush.radius = 32 * view->scale;
    working->brush.color = to_premultiplied(v3f{0.2f, 0.5f, 0.75f}, 0.6f);
    working->bounding_rect = bounding_box_for_stroke(working);
    double pen_ms = measure(true);
    double cached_pen_ms = measure(false);
    bool passed = r->replay_cache_hit && r->blur_filter_runs == 0;
    fprintf(stdout, "1080p blur replay uncached/cached: %.2f / %.2f ms; ordinary pen uncached/cached: %.2f / %.2f ms\n",
            blur_ms, cached_blur_ms, pen_ms, cached_pen_ms);

    size_t bytes = (size_t)width * height * 4;
    auto* reference = (u8*)mlt_calloc(bytes, 1, "Blur cache test");
    auto* cached = (u8*)mlt_calloc(bytes, 1, "Blur cache test");
    auto read = [&](u8* pixels) { glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels); };
    auto matches_reference = [&]() {
        read(cached);
        draw(true);
        read(reference);
        return memcmp(reference, cached, bytes) == 0;
    };
    passed = passed && matches_reference();
    double start_ms = 0, end_ms = 0;
    for ( int i = 0; i < 3; ++i ) {
        Stroke committed = {};
        copy_stroke(&milton->canvas->arena, view, working, &committed);
        committed.id = milton->canvas->stroke_id_count++;
        layer::layer_push_stroke(layer, committed);
        reset_working_stroke(milton);
        u64 start = SDL_GetPerformanceCounter();
        draw();
        end_ms += 1000.0 * (SDL_GetPerformanceCounter() - start) / SDL_GetPerformanceFrequency();
        passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0 && matches_reference();
        working->num_points = 2;
        working->bounding_rect = bounding_box_for_stroke(working);
        start = SDL_GetPerformanceCounter();
        draw();
        start_ms += 1000.0 * (SDL_GetPerformanceCounter() - start) / SDL_GetPerformanceFrequency();
        passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0 && matches_reference();
    }
    fprintf(stdout, "Stroke start / commit average: %.2f / %.2f ms (no old blur passes)\n", start_ms / 3, end_ms / 3);

    read(reference);
    Stroke* hidden_blur = get(&layer->strokes, 12);
    gpu_free_strokes(hidden_blur, 1, r);
    double preview_ms = measure(true, true);
    read(cached);
    passed = passed && r->blur_filter_runs == 0 && r->opacity_stroke_runs == 0
             && get_render_element(hidden_blur->render_handle)->vbo_stroke == 0
             && r->cook_pending == 0 && gpu_needs_navigation_preview(r)
             && memcmp(reference, cached, bytes) != 0;
    working->flags = StrokeFlag_BLUR;
    u64 working_revision = get_render_element(working->render_handle)->revision;
    draw(true, true);
    passed = passed && get_render_element(working->render_handle)->revision == working_revision
             && r->blur_filter_runs == 0 && r->opacity_stroke_runs == 0;
    working->flags = 0;
    r->flags |= RenderBackendFlags_NAVIGATION_PREVIEW;
    draw(true);
    read(cached);
    passed = passed && r->blur_filter_runs > 0 && r->opacity_stroke_runs > 0
             && get_render_element(hidden_blur->render_handle)->vbo_stroke != 0
             && memcmp(reference, cached, bytes) == 0;
    r->flags &= ~RenderBackendFlags_NAVIGATION_PREVIEW;
    fprintf(stdout, "Navigation preview: %.2f ms; no blur masks or hidden blur uploads; full quality restored pixel-for-pixel\n", preview_ms);
    working->num_points = 0;
    draw();
    draw();
    passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0 && matches_reference();
    working->num_points = 2;
    draw();
    passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0;
    working->points[1].y += view->scale * 8;
    working->bounding_rect = bounding_box_for_stroke(working);
    draw();
    passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0 && matches_reference();
    working->flags = StrokeFlag_BLUR;
    draw();
    passed = passed && r->replay_cache_hit && r->blur_filter_runs == 1 && matches_reference();
    working->flags = 0;
    working->brush.color = to_premultiplied(v3f{0.24f, 0.5f, 0.75f}, 0.6f);
    draw();
    passed = passed && r->replay_cache_hit && r->blur_filter_runs == 0 && matches_reference();

    Stroke removed = pop(&layer->strokes);
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    push(&layer->strokes, removed);
    draw();
    passed = passed && r->replay_cache_hit && matches_reference();
    Stroke* changed = get(&layer->strokes, 0);
    gpu_free_strokes(changed, 1, r);
    changed->brush.color = to_premultiplied(v3f{0.8f, 0.1f, 0.2f}, 0.6f);
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    view->pan_center.x += 8 * view->scale;
    view->angle = 0.1f;
    view->flipped = 1;
    gpu_update_canvas(r, milton->canvas, view);
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    gpu_update_background(r, v3f{0.5f, 0.4f, 0.3f});
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    layer->flags &= ~LayerFlags_VISIBLE;
    draw();
    passed = passed && !r->replay_cache_hit && !gpu_needs_navigation_preview(r) && matches_reference();
    layer->flags |= LayerFlags_VISIBLE;
    draw();
    passed = passed && gpu_needs_navigation_preview(r) && matches_reference();
    background_alpha = 1.0f;
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    gpu_resize(r, view);
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();

    Layer* lower = layer;
    milton_new_layer(milton);
    layer = milton->canvas->working_layer;
    add(2, 0);
    add(2, StrokeFlag_BLUR);
    working->layer_id = layer->id;
    working->flags = StrokeFlag_ERASER;
    working->brush.alpha = 0.5f;
    draw();
    draw();
    passed = passed && r->replay_cache_hit && matches_reference();
    lower->alpha = 0.4f;
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    LayerEffect effect = {};
    effect.type = LayerEffectType_BLUR;
    effect.enabled = true;
    effect.blur.original_scale = (i32)view->scale;
    effect.blur.kernel_size = 3;
    lower->effects = &effect;
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    effect.blur.kernel_size = 5;
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    // Effects belong to a layer: moving the same effect must invalidate the prefix.
    lower->effects = nullptr;
    layer->effects = &effect;
    draw();
    passed = passed && !r->replay_cache_hit && matches_reference();
    layer->effects = nullptr;

    view->screen_size = {3200, 900};
    view->zoom_center = view->screen_size / 2;
    gpu_resize(r, view);
    gpu_update_canvas(r, milton->canvas, view);
    glViewport(0, 0, 3200, 900);
    gpu_clip_strokes_and_update(&milton->root_arena, r, view, view->scale, milton->canvas->root_layer,
                                working, 0, 0, 3200, 900);
    gpu_render_canvas(r, 0, 0, 3200, 900, background_alpha);
    mlt_free(reference, "Blur cache test");
    mlt_free(cached, "Blur cache test");
    passed = passed && glGetError() == GL_NO_ERROR;
    fprintf(passed ? stdout : stderr, "Blur cache pixels, working pen/eraser, undo/redo, edits, view, background, layers and effects: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_blur(bool benchmark = false)
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) {
        fprintf(stderr, "Cannot initialize blur test video: %s\n", SDL_GetError());
        return false;
    }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 320;
    SDL_Window* window = SDL_CreateWindow("Blur test", 0, 0, size, size, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize blur test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    auto* r = milton.renderer;
    CanvasView* view = milton.view;
    view->screen_size = {size, size};
    gui_anchor_picker_top_right(milton.gui, size);
    if ( !gpu_init(r, view, &milton.gui->picker) ) {
        fprintf(stderr, "Cannot initialize blur test renderer\n");
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    gpu_resize(r, view);
    glViewport(0, 0, size, size);
    gpu_update_canvas(r, milton.canvas, view);
    if ( benchmark ) {
        bool passed = test_blur_performance(&milton);
        gpu_free_strokes(r, milton.canvas);
        gpu_release_data(r);
        arena_free(&milton.root_arena);
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return passed;
    }
    Layer* layer = milton.canvas->working_layer;
    v2l line[] = {raster_to_canvas(view, v2l{100, 160}), raster_to_canvas(view, v2l{220, 160})};
    f32 pressure[] = {1, 1};
    auto add = [&](u32 flags, f32 alpha, v2l* points, f32* pressures,
                   v3f color = v3f{0.25f, 0.5f, 0.75f}, f32 hardness = k_max_hardness,
                   i32 shape = BrushShape_ROUND) {
        Stroke stroke = {};
        stroke.id = milton.canvas->stroke_id_count++;
        stroke.layer_id = layer->id;
        stroke.flags = flags;
        stroke.points = points;
        stroke.pressures = pressures;
        stroke.num_points = 2;
        stroke.brush = default_brush();
        stroke.brush.radius = 16 * view->scale;
        stroke.brush.alpha = alpha;
        stroke.brush.pressure_opacity_min = 0.0f;
        stroke.brush.color = to_premultiplied(color, alpha);
        stroke.brush.hardness = hardness;
        stroke.brush.shape = shape;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        return layer::layer_push_stroke(layer, stroke);
    };
    u8 pixel[4] = {};
    auto alpha_at_center = [&](float background = 0.0f, int offset_y = 0) {
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                    &milton.working_stroke, 0, 0, size, size);
        gpu_render_canvas(r, 0, 0, size, size, background);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(size / 2, size / 2 - offset_y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        return (int)pixel[3];
    };
    {
        auto sample = [&](int offset_y) {
            return alpha_at_center(0.0f, offset_y);
        };
        auto add_blur = [&](float strength, u32 flags = 0, f32* pressures = nullptr) {
            Stroke* stroke = add(StrokeFlag_BLUR | flags, strength, line, pressures ? pressures : pressure);
            stroke->brush.radius = 64 * view->scale;
            stroke->brush.pressure_size = 0;
            stroke->bounding_rect = bounding_box_for_stroke(stroke);
        };
        add(0, 1.0f, line, pressure, v3f{1, 0, 0});
        int outside = sample(20);
        int center = sample(0);
        add_blur(0.0f);
        bool passed = sample(20) == outside && sample(0) == center;
        pop(&layer->strokes);
        f32 low_pressure[] = {0.5f, 0.5f};
        add_blur(1.0f, StrokeFlag_PRESSURE_TO_OPACITY, low_pressure);
        int weak = sample(20);
        pop(&layer->strokes);
        add_blur(1.0f);
        int full = sample(20);
        passed = passed && outside == 0 && weak > outside && full > weak
                 && abs(pixel[0] - pixel[3]) <= 1 && pixel[1] == 0 && pixel[2] == 0
                 && sample(0) < center && sample(80) == 0;
        Stroke undone = pop(&layer->strokes);
        passed = passed && sample(20) == outside;
        milton.current_mode = MiltonMode::BLUR;
        milton.brushes[BrushEnum_BLUR].alpha = 0.75f;
        Brush ramped = milton_get_brush(&milton);
        add_blur(ramped.alpha);
        int at_75_percent = sample(20);
        passed = passed && abs(at_75_percent - full) <= 2;
        pop(&layer->strokes);
        fprintf(passed ? stdout : stderr, "Blur strength: new 75%% / legacy 100%% edge alpha %d / %d\n",
                at_75_percent, full);
        push(&layer->strokes, undone);
        passed = passed && sample(20) == full;
        add_blur(1.0f);
        int repeated = sample(20);
        passed = passed && repeated > full;
        pop(&layer->strokes);
        i64 original_scale = view->scale;
        view->scale /= 2;
        gpu_update_canvas(r, milton.canvas, view);
        int zoomed = sample(40);
        passed = passed && abs(zoomed - full) <= 8;
        view->scale = (i32)original_scale;
        gpu_update_canvas(r, milton.canvas, view);

        milton.persist->mlt_file_path = TO_PATH_STR("TEST_blur.mlt");
        milton_save(&milton);
        milton_load(&milton);
        layer = milton.canvas->working_layer;
        gpu_update_canvas(r, milton.canvas, view);
        passed = passed && sample(20) == full
                 && (get(&layer->strokes, layer->strokes.count - 1)->flags & StrokeFlag_BLUR);

        // Preserve opacity caps layer alpha at max(existing, stroke); colors still mix normally.
        gpu_free_strokes(r, milton.canvas);
        gpu_release_data(r);
        reset(&layer->strokes);
        v2l left[] = {raster_to_canvas(view, v2l{40, 160}), raster_to_canvas(view, v2l{110, 160})};
        v2l right[] = {raster_to_canvas(view, v2l{210, 160}), raster_to_canvas(view, v2l{280, 160})};
        u8 rgba[4] = {};
        auto read = [&](int x, int y) {
            gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                        &milton.working_stroke, 0, 0, size, size);
            gpu_render_canvas(r, 0, 0, size, size, 0.0f);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            glReadPixels(x, size - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
            return (int)rgba[3];
        };
        auto close_to = [](int a, int b) { return abs(a - b) <= 2; };
        add(0, 0.5f, left, pressure);
        add(0, 0.5f, right, pressure);
        int half = read(80, 160);
        add(StrokeFlag_PRESERVE_OPACITY, 0.5f, line, pressure);
        bool preserved = close_to(read(80, 160), half) && close_to(read(105, 160), half)
                         && close_to(read(160, 160), half) && close_to(read(215, 160), half);
        pop(&layer->strokes);
        add(StrokeFlag_PRESERVE_OPACITY, 0.25f, line, pressure);
        preserved = preserved && close_to(read(105, 160), half) && close_to(read(160, 160), 64);
        pop(&layer->strokes);
        add(StrokeFlag_PRESERVE_OPACITY, 0.8f, line, pressure);
        preserved = preserved && close_to(read(105, 160), 204) && close_to(read(160, 160), 204);
        pop(&layer->strokes);
        add(0, 0.5f, line, pressure);
        preserved = preserved && read(105, 160) > half + 40;
        pop(&layer->strokes);
        // Red at 50% over the 50% blue-green stroke keeps 50% alpha with the normal over-blend color.
        add(StrokeFlag_PRESERVE_OPACITY, 0.5f, line, pressure, v3f{1, 0, 0});
        preserved = preserved && close_to(read(105, 160), half)
                    && rgba[0] >= 92 && rgba[0] <= 100 && rgba[1] >= 18 && rgba[1] <= 25 && rgba[2] >= 28 && rgba[2] <= 36;
        // A soft stroke retraced with the same settings keeps its feathered profile.
        reset(&layer->strokes);
        add(StrokeFlag_DISTANCE_TO_OPACITY, 0.5f, line, pressure, v3f{0.25f, 0.5f, 0.75f}, 3.0f);
        int soft_center = read(160, 160), soft_edge = read(160, 170);
        add(StrokeFlag_DISTANCE_TO_OPACITY | StrokeFlag_PRESERVE_OPACITY, 0.5f, line, pressure, v3f{0.25f, 0.5f, 0.75f}, 3.0f);
        preserved = preserved && soft_edge < soft_center && close_to(read(160, 160), soft_center) && close_to(read(160, 170), soft_edge);
        milton.persist->mlt_file_path = TO_PATH_STR("TEST_preserve_opacity.mlt");
        milton_save(&milton);
        milton_load(&milton);
        layer = milton.canvas->working_layer;
        gpu_update_canvas(r, milton.canvas, view);
        preserved = preserved && close_to(read(160, 170), soft_edge)
                    && (get(&layer->strokes, 1)->flags & StrokeFlag_PRESERVE_OPACITY);
        // Opacity smoothing uses the dominant local alpha and leaves the original strokes intact.
        reset(&layer->strokes);
        v2l overlap_left[] = {raster_to_canvas(view, v2l{40, 160}),
                              raster_to_canvas(view, v2l{190, 160})};
        v2l overlap_right[] = {raster_to_canvas(view, v2l{130, 160}),
                               raster_to_canvas(view, v2l{280, 160})};
        add(0, 0.25f, overlap_left, pressure);
        add(0, 0.25f, overlap_right, pressure);
        int single_alpha = read(100, 160);
        int overlap_alpha = read(160, 160);
        Stroke* smooth = add(StrokeFlag_OPACITY_SMOOTH, 1.0f, line, pressure);
        smooth->brush.radius = 64 * view->scale;
        smooth->bounding_rect = bounding_box_for_stroke(smooth);
        int smoothed_alpha = read(160, 160);
        preserved = preserved && overlap_alpha > single_alpha
                 && smoothed_alpha < overlap_alpha && smoothed_alpha >= single_alpha - 3
                 && layer->strokes.count == 3;
        milton.persist->mlt_file_path = TO_PATH_STR("TEST_opacity_smoothing.mlt");
        milton_save(&milton);
        milton_load(&milton);
        layer = milton.canvas->working_layer;
        gpu_update_canvas(r, milton.canvas, view);
        preserved = preserved && close_to(read(160, 160), smoothed_alpha)
                 && (get(&layer->strokes, 2)->flags & StrokeFlag_OPACITY_SMOOTH);
        if ( !preserved ) { fprintf(stderr, "Preserve opacity rendering failed\n"); }
        passed = passed && preserved;
        // A blur on an empty upper layer must not sample the paint below.
        int lower_edge = sample(20);
        milton_new_layer(&milton);
        layer = milton.canvas->working_layer;
        add_blur(1.0f);
        passed = passed && sample(20) == lower_edge;
        GLenum error = glGetError();
        passed = passed && error == GL_NO_ERROR;
        fprintf(passed ? stdout : stderr,
                "Blur: base/half/full/repeated edge alpha %d/%d/%d/%d; replay, pressure, transparent red, layers, preserve opacity: %s (GL 0x%x)\n",
                outside, weak, full, repeated, passed ? "passed" : "FAILED", error);
        gpu_free_strokes(r, milton.canvas);
        gpu_release_data(r);
        arena_free(&milton.root_arena);
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return passed;
    }
}

static bool
test_blur_continuous()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 320;
    SDL_Window* window = SDL_CreateWindow("Continuous blur test", 0, 0, size, size, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize continuous blur test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    CanvasView* view = milton.view;
    RenderBackend* r = milton.renderer;
    bool passed = gpu_init(r, view, &milton.gui->picker);
    if ( passed ) {
        gpu_resize(r, view);
        gpu_update_canvas(r, milton.canvas, view);
        gpu_update_brush_outline(r, -100, -100, -1);
        glViewport(0, 0, size, size);
        passed = gpu_start_canvas_worker(r, window);
        Layer* layer = milton.canvas->working_layer;
        // Continuous blur: lingering commits repeat dabs that undo and redo with their stroke.
        PlatformState platform = {};
        platform.window = window;
        platform.width = platform.height = size;
        platform.is_pointer_down = true;
        milton.platform = &platform;
        milton.flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
        milton.mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = false;
        milton.current_mode = MiltonMode::BLUR;
        milton.settings->blur_continuous = 1;
        milton.settings->blur_continuous_rate = 10.0f;
        milton_update_brushes(&milton);
        auto frame = [&](v2l point, int flags, bool sample_point) {
            MiltonInput input = {};
            input.mode_to_set = MiltonMode::MODE_COUNT;
            input.flags = flags | MiltonInputFlags_IMGUI_GRABBED_INPUT;
            input.input_count = sample_point ? 1 : 0;
            input.points[0] = point;
            input.pressures[0] = NO_PRESSURE_INFO;
            if ( sample_point ) { platform.pointer = {(i32)point.x, (i32)point.y}; }
            milton_update_and_render(&milton, &input);
        };
        i64 strokes_before = layer->strokes.count;
        i64 history_before = milton.canvas->history.count;
        frame({160, 160}, 0, true);
        frame({160, 160}, 0, true);
        u32 due = milton.blur_repeat_due_ms;
        bool held = milton.working_stroke.num_points > 0 && due != 0 && platform.wake_after_ms > 0;
        blur_continuous_tick(&milton, due);
        blur_continuous_tick(&milton, due + 100);
        held = held && layer->strokes.count == strokes_before + 2
               && milton.canvas->history[history_before].type == HistoryElement_STROKE_ADD
               && milton.canvas->history[history_before + 1].type == HistoryElement_STROKE_ADD_JOINED;
        Stroke* ws = &milton.working_stroke;
        ws->points[ws->num_points - 1] = raster_to_canvas(view, v2l{260, 160});
        blur_continuous_tick(&milton, due + 200);
        bool moving_skipped = layer->strokes.count == strokes_before + 2;
        platform.is_pointer_down = false;
        frame({}, MiltonInputFlags_END_STROKE, false);
        held = held && moving_skipped && layer->strokes.count == strokes_before + 3
               && peek(&milton.canvas->history)->type == HistoryElement_STROKE_ADD_JOINED
               && milton.blur_repeat_count == 0 && milton.working_stroke.num_points == 0;
        frame({}, MiltonInputFlags_UNDO, false);
        held = held && layer->strokes.count == strokes_before && milton.canvas->history.count == history_before;
        frame({}, MiltonInputFlags_REDO, false);
        held = held && layer->strokes.count == strokes_before + 3
               && milton.canvas->history.count == history_before + 3 && milton.canvas->redo_stack.count == 0;
        milton.settings->blur_continuous = 0;
        milton.platform = NULL;
        if ( !held ) { fprintf(stderr, "Continuous blur repeats/undo FAILED\n"); }
        passed = passed && held;
    }
    fprintf(passed ? stdout : stderr, "Continuous blur repeats and grouped undo: %s\n", passed ? "passed" : "FAILED");
    gpu_stop_canvas_worker(r);
    gpu_free_strokes(r, milton.canvas);
    canvas_worker_release_renderer(r);
    arena_free(&milton.root_arena);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

static bool
test_tilt_stroke()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 320;
    SDL_Window* window = SDL_CreateWindow("Tilt test", 0, 0, size, size, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize tilt test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    CanvasView* view = milton.view;
    RenderBackend* r = milton.renderer;
    if ( !gpu_init(r, view, &milton.gui->picker) ) {
        fprintf(stderr, "Cannot initialize tilt test renderer\n");
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    gpu_resize(r, view);
    glViewport(0, 0, size, size);
    gpu_update_canvas(r, milton.canvas, view);
    Brush* brush = &milton.brushes[BrushEnum_PEN];
    brush->shape = BrushShape_RECTANGLE;
    brush->shape_aspect = 0.2f;
    brush->tilt_angle = 1;
    brush->shape_angle = 0;
    brush->radius = 18 * view->scale;
    brush->pressure_size = 0;
    brush->alpha = 1;
    brush->color = to_premultiplied(v3f{1, 0, 0}, 1);
    milton.flags &= ~MiltonStateFlags_BRUSH_SMOOTHING;
    MiltonInput input = {};
    input.input_count = 3;
    for ( int i = 0; i < 3; ++i ) {
        input.points[i] = v2l{80 + 80 * i, 160};
        input.pressures[i] = 1;
        input.tilt_valid[i] = true;
        input.tilt_angles[i] = -90.0f + 45.0f * i;
    }
    milton_stroke_input(&milton, &input);
    Stroke* working = &milton.working_stroke;
    bool passed = working->num_points == 3 && working->angles
                  && fabsf(working->angles[0]) < 0.01f
                  && fabsf(working->angles[1] - 0.785398f) < 0.01f
                  && fabsf(working->angles[2] - 1.570796f) < 0.01f;
    CanvasSnapshotStroke* snapshot = canvas_snapshot_stroke(working, 0, NULL, true);
    working->angles[1] += 0.1f;
    passed = passed && !canvas_snapshot_stroke_matches(snapshot, working, 0, true)
             && fabsf(snapshot->data.angles[1] - 0.785398f) < 0.01f;
    working->angles[1] -= 0.1f;
    canvas_snapshot_stroke_release(snapshot);

    Stroke committed = {};
    copy_stroke(&milton.canvas->arena, view, working, &committed);
    committed.id = milton.canvas->stroke_id_count++;
    committed.bounding_rect = bounding_box_for_stroke(&committed);
    Layer* layer = milton.canvas->working_layer;
    layer::layer_push_stroke(layer, committed);
    reset_working_stroke(&milton);
    gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                working, 0, 0, size, size);
    gpu_render_canvas(r, 0, 0, size, size, 0.0f);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
    auto alpha = [&](int x, int y) {
        u8 pixel[4] = {};
        glReadPixels(x, size - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        return pixel[3];
    };
    int start = alpha(80, 172), middle = alpha(160, 169), end = alpha(240, 172);
    passed = passed && start < 20 && middle > 200 && end > 200 && glGetError() == GL_NO_ERROR;

    Stroke* drawn = get(&layer->strokes, 0);
    auto render = [&](float background = 0.0f) {
        gpu_free_strokes(drawn, 1, r);
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                    working, 0, 0, size, size);
        gpu_render_canvas(r, 0, 0, size, size, background);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
    };
    size_t bytes = size * size * 4;
    u8* reference = (u8*)malloc(bytes);
    u8* equivalent = (u8*)malloc(bytes);
    if ( !reference || !equivalent ) { milton_die_gracefully("Cannot allocate tilt test images."); }
    drawn->angles[0] = drawn->angles[1] = drawn->angles[2] = 0;
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, reference);
    drawn->angles[1] = 3.14159265f;
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, equivalent);
    for ( size_t i = 0; i < bytes; ++i ) {
        if ( abs((int)reference[i] - (int)equivalent[i]) > 2 ) { passed = false; break; }
    }
    free(reference);
    free(equivalent);
    drawn->angles[0] = 0;
    drawn->angles[1] = 0.785398f;
    drawn->angles[2] = 1.570796f;
    gpu_free_strokes(drawn, 1, r);
    Stroke original = *drawn;
    drawn->angles = NULL;
    drawn->brush.shape = BrushShape_ROUND;
    drawn->brush.radius = 36 * view->scale;
    drawn->bounding_rect = bounding_box_for_stroke(drawn);
    Stroke eraser = original;
    eraser.id = milton.canvas->stroke_id_count++;
    eraser.flags = StrokeFlag_ERASER;
    eraser.render_handle = 0;
    Stroke* erased = layer::layer_push_stroke(layer, eraser);
    render(0.0f);
    passed = passed && alpha(80, 172) > 200 && alpha(160, 169) < 20 && alpha(240, 172) < 20;
    gpu_free_strokes(erased, 1, r);
    erased->brush.alpha = 0.5f;
    render(0.0f);
    int partial_alpha = alpha(160, 169);
    passed = passed && partial_alpha >= 120 && partial_alpha <= 135;
    gpu_free_strokes(erased, 1, r);
    erased->brush.alpha = 1.0f;
    render(1.0f);
    auto green = [&](int x, int y) {
        u8 pixel[4] = {};
        glReadPixels(x, size - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        return pixel[1];
    };
    int erase_start = green(80, 172), erase_middle = green(160, 169), erase_end = green(240, 172);
    passed = passed && erase_start < 20 && erase_middle > 200 && erase_end > 200;
    gpu_free_strokes(erased, 1, r);
    pop(&layer->strokes);
    gpu_free_strokes(drawn, 1, r);
    *drawn = original;

    Selection* selection = milton.selection;
    selection->active = true;
    selection->layer_id = layer->id;
    selection->n = 1;
    selection->items = (SelItem*)calloc(1, sizeof(SelItem));
    sel_snapshot(&milton);
    selection->theta = 1.57079632679;
    sel_apply(&milton);
    sel_commit_xform(&milton);
    Stroke* transformed = get(&layer->strokes, 0);
    passed = passed && fabsf(transformed->angles[0] - 1.570796f) < 0.01f;
    passed = passed && selection_undo_op(&milton) && fabsf(transformed->angles[0]) < 0.01f;
    passed = passed && selection_redo_op(&milton) && fabsf(transformed->angles[0] - 1.570796f) < 0.01f;
    passed = passed && selection_undo_op(&milton);
    Stroke cutter = {};
    v2l cut_point = raster_to_canvas(view, v2l{160, 160});
    f32 cut_pressure = 1;
    cutter.points = &cut_point;
    cutter.pressures = &cut_pressure;
    cutter.num_points = 1;
    cutter.brush = default_brush();
    cutter.brush.radius = 5 * view->scale;
    cutter.brush.pressure_size = 0;
    selection_cut(&milton, &cutter);
    passed = passed && layer->strokes.count == 2;
    if ( layer->strokes.count == 2 ) {
        Stroke* first = get(&layer->strokes, 0);
        Stroke* last = get(&layer->strokes, 1);
        passed = passed && first->angles && last->angles
                 && fabsf(first->angles[0]) < 0.01f
                 && first->angles[first->num_points - 1] > 0
                 && last->angles[0] < 1.570796f
                 && fabsf(last->angles[last->num_points - 1] - 1.570796f) < 0.01f;
    }
    passed = passed && selection_undo_op(&milton) && layer->strokes.count == 1
             && selection_redo_op(&milton) && layer->strokes.count == 2;
    passed = passed && selection_undo_op(&milton);
    v2l a = raster_to_canvas(view, v2l{120, 120});
    v2l b = raster_to_canvas(view, v2l{200, 200});
    push(&selection->lasso, v2l{a.x, a.y});
    push(&selection->lasso, v2l{b.x, a.y});
    push(&selection->lasso, v2l{b.x, b.y});
    push(&selection->lasso, v2l{a.x, b.y});
    i32 picked_count = 0;
    LassoGeometry lasso_geometry = sel_lasso_geometry(&selection->lasso);
    i32* picked = sel_lasso_split(&milton, layer, &picked_count, lasso_geometry);
    passed = passed && layer->strokes.count == 3 && picked_count == 1;
    if ( layer->strokes.count == 3 ) {
        Stroke* first = get(&layer->strokes, 0);
        Stroke* last = get(&layer->strokes, 2);
        passed = passed && first->angles && last->angles
                 && fabsf(first->angles[first->num_points - 1] - 0.392699f) < 0.01f
                 && fabsf(last->angles[0] - 1.178097f) < 0.01f;
    }
    free(picked);
    passed = passed && selection_undo_op(&milton) && layer->strokes.count == 1
             && selection_redo_op(&milton) && layer->strokes.count == 3;
    fprintf(passed ? stdout : stderr, "Tilt samples, snapshots, render (%d/%d/%d), eraser (%d/%d/%d), edits and undo/redo: %s\n",
            start, middle, end, erase_start, erase_middle, erase_end, passed ? "passed" : "FAILED");
    selection_reset(&milton);
    release(&selection->lasso);
    gpu_free_strokes(r, milton.canvas);
    gpu_release_data(r);
    arena_free(&milton.root_arena);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

static bool
test_tool_pressure_persistence()
{
    Milton source = {}, restored = {};
    milton_init(&source, 320, 320, 1, NULL, MiltonInit_FOR_TEST);
    milton_init(&restored, 320, 320, 1, NULL, MiltonInit_FOR_TEST);
    bool passed = true;
    {
        Brush wide = default_brush();
        PersistBrushV13 encoded = {};
        wide.radius = INT32_MAX;
        passed = passed && persist_brush_v13(wide, &encoded) && encoded.radius == INT32_MAX;
        wide.radius = (i64)INT32_MAX + 1;
        passed = passed && !persist_brush_v13(wide, &encoded);
        FILE* file = tmpfile();
        if ( !file ) {
            fprintf(stderr, "Cannot create temporary legacy brush fixture\n");
            passed = false;
        } else {
            PersistBrushV13 saved = {};
            saved.radius = 123456;
            saved.color = {0.1f, 0.2f, 0.3f, 0.5f};
            saved.alpha = 0.5f;
            saved.pressure_opacity_min = 0.25f;
            saved.hardness = 3.0f;
            i32 size = offsetof(PersistBrushV13, shape);
            bool written = fwrite(&size, sizeof(size), 1, file) == 1
                           && fwrite(&saved, size, 1, file) == 1;
            rewind(file);
            Brush loaded = {};
            bool read = read_brushes(&loaded, 1, file);
            passed = passed && written && read && loaded.radius == 123456
                     && loaded.color.r == 0.1f && loaded.alpha == 0.5f
                     && loaded.pressure_opacity_min == 0.25f && loaded.hardness == 3.0f
                     && loaded.pressure_size == 1 && loaded.shape_aspect == 0.4f;
            fclose(file);
        }
    }
    for ( int pen = 0; pen <= 1; ++pen ) {
        for ( int eraser = 0; eraser <= 1; ++eraser ) {
            source.flags_in_eraser_mode = true;
            source.pen_pressure_opacity_stash = pen != 0;
            source.eraser_pressure_opacity = eraser != 0;
            source.working_stroke.flags = StrokeFlag_ERASER | (eraser ? StrokeFlag_PRESSURE_TO_OPACITY : 0);
            BrushPreset saved[2] = {};
            preset_capture(&source, &saved[0], BrushEnum_PEN);
            preset_capture(&source, &saved[1], BrushEnum_ERASER);
            passed = passed && saved[0].pressure_opacity == pen && saved[1].pressure_opacity == eraser;

            restored.flags_in_eraser_mode = false;
            restored.working_stroke.flags = 0;
            preset_apply(&restored, &saved[0]);
            preset_apply(&restored, &saved[1]);
            passed = passed && ((restored.working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY) != 0) == (pen != 0)
                     && restored.eraser_pressure_opacity == (eraser != 0);

            // Applying a pen preset while erasing must update the pen stash, not the eraser flag.
            restored.flags_in_eraser_mode = true;
            restored.pen_pressure_opacity_stash = pen == 0;
            restored.working_stroke.flags = StrokeFlag_ERASER | (eraser ? StrokeFlag_PRESSURE_TO_OPACITY : 0);
            preset_apply(&restored, &saved[0]);
            passed = passed && restored.pen_pressure_opacity_stash == (pen != 0)
                     && ((restored.working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY) != 0) == (eraser != 0);
        }
    }
    source.flags_in_eraser_mode = false;
    source.flags_in_blur_mode = true;
    source.pen_pressure_opacity_stash = true;
    source.blur_pressure_opacity = false;
    source.working_stroke.flags = StrokeFlag_BLUR;
    source.brush_sizes[BrushEnum_BLUR] = 73;
    source.brushes[BrushEnum_BLUR].alpha = 0.37f;
    BrushPreset pen_options = {}, blur_options = {};
    preset_capture(&source, &pen_options, BrushEnum_PEN);
    preset_capture(&source, &blur_options, BrushEnum_BLUR);
    restored.flags_in_eraser_mode = false;
    restored.flags_in_blur_mode = false;
    preset_apply(&restored, &pen_options);
    preset_apply(&restored, &blur_options);
    passed = passed && pen_options.pressure_opacity && !blur_options.pressure_opacity
             && !restored.blur_pressure_opacity && restored.brush_sizes[BrushEnum_BLUR] == 73
             && restored.brushes[BrushEnum_BLUR].alpha == 0.37f
             && (restored.working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY);
    BrushPreset records[3] = {pen_options, {}, blur_options};
    preset_capture(&source, &records[1], BrushEnum_ERASER);
    for ( int count = 2; count <= 3; ++count ) {
        FILE* file = tmpfile();
        if ( !file ) { passed = false; break; }
        u32 size = sizeof(BrushPreset);
        bool written = fwrite(&size, sizeof(size), 1, file) == 1
                       && fwrite(records, sizeof(BrushPreset), count, file) == count;
        rewind(file);
        restored.brush_sizes[BrushEnum_BLUR] = 19;
        passed = passed && written && read_tool_state(&restored, file)
                 && restored.brush_sizes[BrushEnum_BLUR] == (count == 3 ? 73 : 19)
                 && (restored.working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY);
        fclose(file);
    }

    milton_reset_canvas_and_set_default(&source);
    source.canvas->perspective = {
        true,
        true,
        PerspectiveMode_2_POINT,
        true,
        {{-543210, 987654}, {765432, -123456}, {-111222, 333444}},
        PerspectiveMode_2_POINT,
        true,
        true,
        true,
        0.5f,
        2,
        0.0f,
        0.0f,
        {123456, -654321},
    };
    source.canvas->perspective_mode_states[PerspectiveMode_2_POINT] =
        source.canvas->perspective;
    PerspectiveGuide saved_guide = {};
    snprintf(saved_guide.name, sizeof(saved_guide.name), "Architectural");
    saved_guide.state = source.canvas->perspective;
    saved_guide.state.points[2] = {-222333, 444555};
    push(&source.canvas->perspective_guides, saved_guide);
    source.persist->mlt_file_path = TO_PATH_STR("TEST_tool_pressure.mlt");
    restored.persist->mlt_file_path = source.persist->mlt_file_path;
    Stroke stroke = {};
    stroke.brush = default_brush();
    stroke.brush.radius = source.view->scale * 10;
    stroke.brush.shape = BrushShape_RECTANGLE;
    stroke.brush.shape_aspect = 0.27f;
    stroke.brush.hardness = 3.5f;
    stroke.brush.pressure_size_min = 0.35f;
    stroke.brush.tilt_angle = 1;
    stroke.num_points = 2;
    stroke.points = arena_alloc_array(&source.canvas->arena, 2, v2l);
    stroke.pressures = arena_alloc_array(&source.canvas->arena, 2, f32);
    stroke.angles = arena_alloc_array(&source.canvas->arena, 2, f32);
    stroke.points[0] = {0, 0};
    stroke.points[1] = {1000, 1000};
    stroke.pressures[0] = stroke.pressures[1] = 1.0f;
    stroke.angles[0] = -0.5f;
    stroke.angles[1] = 1.2f;
    stroke.layer_id = source.canvas->working_layer->id;
    stroke.id = source.canvas->stroke_id_count++;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    Stroke* saved_stroke = layer::layer_push_stroke(source.canvas->working_layer, stroke);
    for ( int enabled = 0; enabled <= 1; ++enabled ) {
        saved_stroke->flags = enabled ? StrokeFlag_ERASER : StrokeFlag_PRESSURE_TO_OPACITY;
        milton_save(&source);
        restored.flags_in_eraser_mode = false;
        restored.working_stroke.flags = enabled ? StrokeFlag_PRESSURE_TO_OPACITY : 0;
        milton_load(&restored);
        passed = passed && ((restored.working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY) != 0) == (enabled != 0);
        passed = passed && restored.canvas->perspective.enabled
                 && restored.canvas->perspective.snap
                 && restored.canvas->perspective.mode == PerspectiveMode_2_POINT
                 && restored.canvas->perspective.initialized
                 && restored.canvas->perspective.initialized_mode == PerspectiveMode_2_POINT
                 && restored.canvas->perspective.axis_horizon_lock
                 && restored.canvas->perspective.snap_all_tools
                 && restored.canvas->perspective.snap_vertical
                 && restored.canvas->perspective.upward_bias == 0.5f
                 && restored.canvas->perspective.snap_sample_index == 2
                 && restored.canvas->perspective.horizontal_scalar == 0.0f
                 && restored.canvas->perspective.vertical_scalar == 0.0f
                 && restored.canvas->perspective.five_point_radius
                    == v2l{123456, -654321}
                 && restored.canvas->perspective_mode_states[PerspectiveMode_2_POINT].initialized
                 && restored.canvas->perspective_guides.count == 1
                 && strcmp(restored.canvas->perspective_guides[0].name, "Architectural") == 0
                 && restored.canvas->perspective_guides[0].state.points[2]
                    == v2l{-222333, 444555}
                 && restored.canvas->perspective.points[0] == v2l{-543210, 987654}
                 && restored.canvas->perspective.points[1] == v2l{765432, -123456}
                 && restored.canvas->perspective.points[2] == v2l{-111222, 333444};
        Stroke* loaded = get(&restored.canvas->working_layer->strokes, 0);
        passed = passed && loaded->angles && loaded->angles[0] == -0.5f && loaded->angles[1] == 1.2f
                 && loaded->brush.radius == stroke.brush.radius && loaded->brush.shape == BrushShape_RECTANGLE
                 && loaded->brush.shape_aspect == 0.27f && loaded->brush.hardness == 3.5f
                 && loaded->brush.pressure_size_min == 0.35f && loaded->brush.tilt_angle == 1;
    }
    source.persist->mlt_binary_version = MLT_VERSION_WIDE_BRUSH;
    saved_stroke->brush.radius = (i64)INT32_MAX + 12345;
    source.brushes[BrushEnum_PEN].radius = (i64)INT32_MAX + 300;
    source.brushes[BrushEnum_BLUR].radius = (i64)INT32_MAX + 500;
    source.brushes[BrushEnum_BLUR].hardness = 3.25f;
    source.brush_sizes[BrushEnum_BLUR] = 73;
    push(&source.canvas->history, HistoryElement{HistoryElement_STROKE_ADD, saved_stroke->layer_id});
    milton_save(&source);
    FILE* wide_file = platform_fopen(source.persist->mlt_file_path, TO_PATH_STR("rb"));
    u32 wide_header[3] = {};
    bool wide_header_ok = wide_file && fread(wide_header, sizeof(wide_header), 1, wide_file) == 1;
    if ( wide_file ) { fclose(wide_file); }
    passed = passed && !(source.flags & MiltonStateFlags_LAST_SAVE_FAILED) && wide_header_ok
             && wide_header[0] == MILTON_MAGIC_NUMBER && wide_header[1] == MLT_VERSION_WIDE_BRUSH
             && wide_header[2] == MLT_RESOLUTION_DEEP;
    milton_load(&restored, false);
    Stroke* wide_stroke = get(&restored.canvas->working_layer->strokes, 0);
    passed = passed && restored.persist->mlt_binary_version == MLT_VERSION_WIDE_BRUSH
             && restored.persist->coordinate_resolution == MLT_RESOLUTION_DEEP
             && wide_stroke->brush.radius == saved_stroke->brush.radius
             && wide_stroke->angles && wide_stroke->angles[0] == -0.5f && wide_stroke->angles[1] == 1.2f
             && restored.canvas->history.count == 1
             && restored.canvas->history[0].type == HistoryElement_STROKE_ADD;
    for ( int i = 0; i < BrushEnum_COUNT; ++i ) {
        passed = passed && brush_equal(source.brushes[i], restored.brushes[i])
                 && source.brush_sizes[i] == restored.brush_sizes[i];
    }
    milton_save(&restored);
    milton_load(&restored, false);
    passed = passed && restored.persist->mlt_binary_version == MLT_VERSION_WIDE_BRUSH
             && get(&restored.canvas->working_layer->strokes, 0)->brush.radius == saved_stroke->brush.radius
             && brush_equal(source.brushes[BrushEnum_BLUR], restored.brushes[BrushEnum_BLUR]);

    {
        FILE* file = tmpfile();
        if ( !file ) {
            passed = false;
        } else {
            i32 size = sizeof(PersistBrushV14);
            PersistBrushV14 invalid = persist_brush_v14(default_brush());
            invalid.radius = -1;
            bool written = fwrite(&size, sizeof(size), 1, file) == 1
                           && fwrite(&invalid, sizeof(invalid), 1, file) == 1;
            rewind(file);
            Brush loaded = {};
            passed = passed && written && !read_brushes(&loaded, 1, file, MLT_VERSION_WIDE_BRUSH);
            fclose(file);
        }
        file = tmpfile();
        if ( !file ) {
            passed = false;
        } else {
            i32 size = sizeof(PersistBrushV14);
            bool written = fwrite(&size, sizeof(size), 1, file) == 1;
            rewind(file);
            Brush loaded = {};
            passed = passed && written && !read_brushes(&loaded, 1, file, MLT_VERSION_WIDE_BRUSH);
            fclose(file);
        }
        file = tmpfile();
        if ( !file ) {
            passed = false;
        } else {
            i32 size = sizeof(PersistBrushV14) - 1;
            bool written = fwrite(&size, sizeof(size), 1, file) == 1;
            rewind(file);
            Brush loaded = {};
            passed = passed && written && !read_brushes(&loaded, 1, file, MLT_VERSION_WIDE_BRUSH);
            fclose(file);
        }
    }
    saved_stroke->angles = NULL;
    saved_stroke->brush.radius = stroke.brush.radius;
    source.brushes[BrushEnum_PEN].radius = 100;
    source.brushes[BrushEnum_BLUR].radius = 100;
    source.persist->mlt_binary_version = 12;
    source.persist->coordinate_resolution = MLT_RESOLUTION_LEGACY;
    milton_save(&source);
    milton_load(&restored, false, false);
    passed = passed && !(source.flags & MiltonStateFlags_LAST_SAVE_FAILED)
             && restored.canvas->working_layer->strokes.count == 1
             && get(&restored.canvas->working_layer->strokes, 0)->angles == NULL;
    arena_free(&source.root_arena);
    arena_free(&restored.root_arena);
    fprintf(passed ? stdout : stderr, "Pen/eraser/blur pressure options, legacy/current tool files, and canvas loading: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_preserve_opacity_settings()
{
    MiltonSettings saved = {};
    settings_init(&saved);
    set_default_bindings(&saved.bindings);
    const bool default_a_is_contextual =
        saved.bindings.bindings[Action_TOGGLE_PRESERVE_OPACITY].bound_key == 'a'
        && saved.bindings.bindings[Action_TOGGLE_BLUR_OPACITY_SMOOTHING].bound_key == 'a';
    saved.preserve_opacity = 1;
    saved.position_smoothing = 0.73f;
    saved.pressure_smoothing = 0.61f;
    saved.navigation_cache_mb = 768;
    binding_with_release(&saved.bindings, Modifier_ALT, 'p', Action_PEEK_OUT, ActionRelease_PEEK_OUT);
    binding(&saved.bindings, Modifier_CTRL, 'k', Action_TOGGLE_PRESERVE_OPACITY);
    binding(&saved.bindings, Modifier_NONE, 'g', Action_MODE_BLUR);

    // missing: how many of the previously newest press actions (PRESERVE_OPACITY, BLUR, FILL)
    // the file predates. Every legacy fixture also predates the contextual blur toggle.
    // pre_nav: a fill-era-minus-one file written before navigation_cache_mb existed.
    auto round_trip = [](const MiltonSettings& source, int missing, MiltonSettings* loaded, bool pre_nav = false) {
        FILE* file = tmpfile();
        if ( !file ) { return false; }
        bool ok = false;
        if ( missing ) {
            const int binding_missing = missing + 1;
            MiltonSettings fixture = source;
            for ( int i = ActionRelease_PEEK_OUT; i < Action_COUNT_WITH_RELEASE; ++i ) {
                fixture.bindings.bindings[i].action = (BindableAction)(i - binding_missing);
            }
            const int first = Action_COUNT - binding_missing;
            const size_t offset = offsetof(MiltonSettings, bindings) + first * sizeof(Binding);
            const size_t end = missing == 1 ? (pre_nav ? offsetof(MiltonSettings, navigation_cache_mb)
                                                       : offsetof(MiltonSettings, fill_opacity))
                                            : offsetof(MiltonSettings, navigation_cache_mb);
            const u16 size = (u16)(end - binding_missing * sizeof(Binding));
            const auto* bytes = reinterpret_cast<const u8*>(&fixture);
            ok = fwrite(&size, sizeof(size), 1, file) == 1
                 && fwrite(bytes, 1, offset, file) == offset
                 && fwrite(bytes + offset + binding_missing * sizeof(Binding), 1, size - offset, file) == size - offset;
        } else {
            const u16 size = sizeof(source);
            ok = fwrite(&size, sizeof(size), 1, file) == 1 && fwrite(&source, size, 1, file) == 1;
        }
        rewind(file);
        ok = ok && read_milton_settings(loaded, file);
        fclose(file);
        return ok;
    };

    MiltonSettings loaded = {};
    bool passed = round_trip(saved, 3, &loaded);
    passed = passed && default_a_is_contextual;
    const Binding& preserve = loaded.bindings.bindings[Action_TOGGLE_PRESERVE_OPACITY];
    const Binding& release = loaded.bindings.bindings[ActionRelease_PEEK_OUT];
    const Binding& fill = loaded.bindings.bindings[Action_MODE_FILL];
    const Binding& blur_smoothing =
        loaded.bindings.bindings[Action_TOGGLE_BLUR_OPACITY_SMOOTHING];
    // Files predating the action gain the default A.
    passed = passed && preserve.bound_key == 'a' && preserve.modifiers == Modifier_NONE
             && preserve.action == Action_TOGGLE_PRESERVE_OPACITY
             && blur_smoothing.bound_key == 'a'
             && blur_smoothing.action == Action_TOGGLE_BLUR_OPACITY_SMOOTHING
             && release.action == ActionRelease_PEEK_OUT && release.modifiers == Modifier_ALT
             && release.bound_key == 'p' && release.on_release
             && loaded.position_smoothing == saved.position_smoothing
             && loaded.pressure_smoothing == saved.pressure_smoothing
             && fill.bound_key == 'f' && fill.modifiers == Modifier_SHIFT && fill.action == Action_MODE_FILL;
    binding(&saved.bindings, Modifier_NONE, 'a', Action_MODE_PEN);
    passed = passed && round_trip(saved, 3, &loaded) && preserve.bound_key == Binding::UNBOUND
             && loaded.bindings.bindings[Action_MODE_PEN].bound_key == 'a';
    passed = passed && round_trip(saved, 0, &loaded) && preserve.bound_key == 'k' && preserve.modifiers == Modifier_CTRL
             && loaded.preserve_opacity == 1
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == 'g';
    // Settings saved while the action was retired have a cleared slot; A returns only when free.
    saved.bindings.bindings[Action_TOGGLE_PRESERVE_OPACITY] = {};
    passed = passed && round_trip(saved, 0, &loaded) && preserve.bound_key == Binding::UNBOUND
             && preserve.action == Action_TOGGLE_PRESERVE_OPACITY;
    binding(&saved.bindings, Modifier_NONE, 'b', Action_MODE_PEN);
    passed = passed && round_trip(saved, 0, &loaded) && preserve.bound_key == 'a' && preserve.modifiers == Modifier_NONE;
    // An F shortcut on Preserve opacity in a pre-blur file keeps the key; blur starts unbound.
    binding(&saved.bindings, Modifier_NONE, 'f', Action_TOGGLE_PRESERVE_OPACITY);
    passed = passed && round_trip(saved, 2, &loaded)
             && preserve.bound_key == 'f'
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == Binding::UNBOUND
             && release.action == ActionRelease_PEEK_OUT
             && loaded.preserve_opacity == 1
             && loaded.position_smoothing == saved.position_smoothing;
    binding(&saved.bindings, Modifier_NONE, 'p', Action_TOGGLE_PRESERVE_OPACITY);
    binding(&saved.bindings, Modifier_NONE, 'f', Action_MODE_PEN);
    passed = passed && round_trip(saved, 2, &loaded)
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == Binding::UNBOUND
             && fill.bound_key == 'f' && fill.modifiers == Modifier_SHIFT;
    passed = passed && round_trip(saved, 0, &loaded)
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == 'g';
    // Files from before the fill tool keep their settings and gain Shift+F, taking it from any older action.
    saved.default_zoom_level = 3.5f;
    settings_init(&loaded);
    loaded.fill_opacity = 0.25f;
    passed = passed && round_trip(saved, 1, &loaded)
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == 'g'
             && fill.bound_key == 'f' && fill.modifiers == Modifier_SHIFT
             && release.action == ActionRelease_PEEK_OUT && release.bound_key == 'p'
             && loaded.navigation_cache_mb == 768 && loaded.default_zoom_level == 3.5f
             && loaded.fill_opacity == 0.25f;
    binding(&saved.bindings, Modifier_SHIFT, 'f', Action_MODE_ERASER);
    passed = passed && round_trip(saved, 1, &loaded)
             && fill.bound_key == 'f' && fill.modifiers == Modifier_SHIFT
             && loaded.bindings.bindings[Action_MODE_ERASER].bound_key == Binding::UNBOUND;
    binding(&saved.bindings, Modifier_NONE, 'e', Action_MODE_ERASER);
    settings_init(&loaded);
    passed = passed && round_trip(saved, 1, &loaded, true)
             && loaded.navigation_cache_mb == 512
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == 'g'
             && fill.bound_key == 'f' && fill.modifiers == Modifier_SHIFT
             && preserve.bound_key == 'p' && loaded.preserve_opacity == 1;
    saved.navigation_cache_mb = 1536;
    saved.fill_opacity = 0.4f;
    passed = passed && round_trip(saved, 0, &loaded) && loaded.navigation_cache_mb == 1536
             && loaded.fill_opacity == 0.4f;
    {
        FILE* legacy_file = tmpfile();
        MiltonSettings legacy_defaults = {};
        settings_init(&legacy_defaults);
        MiltonSettings legacy_loaded = legacy_defaults;
        const u16 legacy_size =
            (u16)offsetof(MiltonSettings, perspective_gradient_transparency);
        bool legacy_ok = legacy_file
                      && fwrite(&legacy_size, sizeof(legacy_size), 1, legacy_file) == 1
                      && fwrite(&saved, legacy_size, 1, legacy_file) == 1;
        if ( legacy_file ) {
            rewind(legacy_file);
            legacy_ok = legacy_ok && read_milton_settings(&legacy_loaded, legacy_file);
            fclose(legacy_file);
        }
        passed = passed && legacy_ok
              && legacy_loaded.perspective_gradient_transparency
                 == legacy_defaults.perspective_gradient_transparency;
    }
    MiltonSettings corrupt = saved;
    memset(corrupt.bindings.bindings, 0, sizeof(corrupt.bindings.bindings));
    FILE* corrupt_file = tmpfile();
    if ( corrupt_file ) {
        u16 size = sizeof(corrupt);
        fwrite(&size, sizeof(size), 1, corrupt_file);
        fwrite(&corrupt, sizeof(corrupt), 1, corrupt_file);
        rewind(corrupt_file);
        passed = passed && !read_milton_settings(&loaded, corrupt_file);
        fclose(corrupt_file);
    }
    MiltonInput input = {};
    input.flags = MiltonInputFlags_SAVE_FILE;
    input.mode_to_set = MiltonMode::PEN;

    binding_dispatch_action(Action_MODE_BLUR, &input, nullptr, {});
    passed = passed && input.mode_to_set == MiltonMode::BLUR && mode_is_for_drawing(input.mode_to_set);
    MiltonSettings contextual = {};
    Milton contextual_milton = {};
    contextual_milton.settings = &contextual;
    contextual_milton.current_mode = MiltonMode::PEN;
    binding_dispatch_action(Action_TOGGLE_PRESERVE_OPACITY, &input, &contextual_milton, {});
    binding_dispatch_action(Action_TOGGLE_BLUR_OPACITY_SMOOTHING, &input, &contextual_milton, {});
    passed = passed && contextual.preserve_opacity && !contextual.blur_opacity_smoothing;
    contextual_milton.current_mode = MiltonMode::BLUR;
    binding_dispatch_action(Action_TOGGLE_PRESERVE_OPACITY, &input, &contextual_milton, {});
    binding_dispatch_action(Action_TOGGLE_BLUR_OPACITY_SMOOTHING, &input, &contextual_milton, {});
    passed = passed && contextual.preserve_opacity && contextual.blur_opacity_smoothing;
    if ( !passed ) { fprintf(stderr, "Preserve opacity settings compatibility or neighboring blur/fill binding failed\n"); }
    return passed;
}

#if defined(_WIN32)
static bool
test_vram_stats()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) {
        fprintf(stderr, "Cannot initialize VRAM test video: %s\n", SDL_GetError());
        return false;
    }
    SDL_Window* window = SDL_CreateWindow("VRAM stats test", 0, 0, 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize VRAM test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    GLuint texture = gl::new_color_texture(2048, 2048);
    GLuint framebuffer = gl::new_fbo(texture, 0, GL_TEXTURE_2D);
    glBindFramebufferEXT(GL_FRAMEBUFFER, framebuffer);
    glClearColor(0.25f, 0.5f, 0.75f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    u8 pixel[4];
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    SystemStats stats = {};
    platform_system_stats(&stats);
    SDL_Delay(1100);
    platform_system_stats(&stats);
    bool passed = stats.vram_total_mb > 0 && stats.vram_system_used_mb >= 0
                  && stats.vram_system_used_mb <= stats.vram_total_mb && stats.vram_used_mb > 0
                  && glGetError() == GL_NO_ERROR;
    fprintf(passed ? stdout : stderr, "VRAM system %.0f / %.0f MB, Milton %.0f MB: %s\n",
            stats.vram_system_used_mb, stats.vram_total_mb, stats.vram_used_mb, passed ? "passed" : "FAILED");
    glDeleteTextures(1, &texture);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}
#endif

#include "tile_tests.cc"
#include "canvas_profile_tests.cc"

#if MILTON_HARDWARE_BRUSH_CURSOR
static bool
test_brush_cursor()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) {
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
        SDL_GetRGBA(pixel, surface->format, &r, &g, &b, &a);
        return a;
    };
    SDL_Surface* circle = brush_cursor_surface(12, 0, 1, 0);
    check(circle != NULL, "round outline must allocate");
    if ( circle ) {
        check(alpha(circle, 12, 0) == 255 && alpha(circle, 0, 12) == 255
              && alpha(circle, 0, 0) == 0 && alpha(circle, 14, 0) == 0,
              "round outline must surround a transparent center at the brush radius");
        SDL_FreeSurface(circle);
    }
    for ( int angle = 0; angle <= 90; angle += 90 ) {
        SDL_Surface* rectangle = brush_cursor_surface(12, 1, 0.25f, (float)angle);
        check(rectangle != NULL, "rectangular outline must allocate");
        if ( rectangle ) {
            check((angle == 0
                       ? alpha(rectangle, 0, 3) == 255 && alpha(rectangle, 0, 8) == 0
                       : alpha(rectangle, 3, 0) == 255 && alpha(rectangle, 8, 0) == 0),
                  "rectangular outline must retain aspect and rotation");
            SDL_FreeSurface(rectangle);
        }
    }
    PlatformState platform = {};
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
        if ( platform.cursor_brush_outline ) { SDL_FreeCursor(platform.cursor_brush_outline); }
        SDL_FreeCursor(platform.cursor_brush);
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
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 128;
    SDL_Window* window = SDL_CreateWindow("Long segment precision", 0, 0, size, size,
                                           SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize long segment OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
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
        SDL_GL_DeleteContext(context);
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
        SDL_AtomicSet(&r->canvas_worker->disable_peripheral, 1);
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                    &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
        gpu_render(r, 0, 0, size, size);
        int generation = r->canvas_worker->requested_generation;
        u32 started = SDL_GetTicks();
        while ( SDL_AtomicGet(&r->canvas_worker->completed) != generation
                && (u32)(SDL_GetTicks() - started) < 10000 ) {
            SDL_PumpEvents();
            SDL_Delay(1);
        }
        worker_ok = SDL_AtomicGet(&r->canvas_worker->completed) == generation;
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
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

static bool
test_long_segment_tools()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 128;
    SDL_Window* window = SDL_CreateWindow("Long segment tools", 0, 0, size, size,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize long segment tools OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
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
        fprintf(stderr, "Cannot initialize long segment tools renderer\n");
        arena_free(&milton.root_arena);
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    gpu_resize(r, view);
    glViewport(0, 0, size, size);
    Layer* layer = milton.canvas->working_layer;
    v2l background_points[5][2] = {};
    f32 background_pressures[5][2] = {};
    for ( int i = 0; i < 5; ++i ) {
        background_points[i][0] = {(i - 2) * 80, -1000};
        background_points[i][1] = {(i - 2) * 80, 1000};
        background_pressures[i][0] = background_pressures[i][1] = 1;
        Stroke background = {};
        background.id = milton.canvas->stroke_id_count++;
        background.layer_id = layer->id;
        background.points = background_points[i];
        background.pressures = background_pressures[i];
        background.num_points = 2;
        background.brush = default_brush();
        background.brush.radius = 24;
        background.brush.pressure_size = 0;
        background.brush.color = to_premultiplied(v3f{0.15f, 0.6f, 0.8f}, 1);
        background.bounding_rect = bounding_box_for_stroke(&background);
        layer::layer_push_stroke(layer, background);
    }
    v2l points[] = {{-4096, -4093}, {4096, 4099}, {}};
    f32 pressures[] = {0.65f, 0.65f, 0.65f};
    Stroke stroke = {};
    stroke.id = milton.canvas->stroke_id_count++;
    stroke.layer_id = layer->id;
    stroke.points = points;
    stroke.pressures = pressures;
    stroke.num_points = 2;
    stroke.brush = default_brush();
    stroke.brush.radius = 28;
    stroke.brush.pressure_size = 1;
    stroke.brush.pressure_size_min = 0.3f;
    stroke.brush.hardness = 3;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    Stroke* saved = layer::layer_push_stroke(layer, stroke);
    u8 baseline[size * size * 4] = {}, reference[size * size * 4] = {}, actual[size * size * 4] = {};
    auto render = [&](u8* pixels) {
        saved->bounding_rect = bounding_box_for_stroke(saved);
        list_refresh_bounds(layer);
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                    &milton.working_stroke, 0, 0, size, size);
        r->replay_valid = false;
        gpu_render_canvas(r, 0, 0, size, size, 0);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    auto draw_tiles = [&](u8* pixels) {
        saved->bounding_rect = bounding_box_for_stroke(saved);
        list_refresh_bounds(layer);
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
    struct ToolCase { const char* name; u32 flags; f32 alpha, pressure_a, pressure_b; };
    const ToolCase cases[] = {
        {"hard eraser", StrokeFlag_ERASER, 1, 0.65f, 0.65f},
        {"soft eraser", StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, 0.65f, 0.65f, 0.65f},
        {"pressure eraser", StrokeFlag_ERASER | StrokeFlag_PRESSURE_TO_OPACITY, 0.8f, 0.65f, 0.65f},
        {"soft paint", StrokeFlag_DISTANCE_TO_OPACITY, 0.65f, 0.65f, 0.65f},
        {"pressure paint", StrokeFlag_PRESSURE_TO_OPACITY, 0.8f, 0.65f, 0.65f},
        {"soft blur", StrokeFlag_BLUR | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.65f, 0.65f},
        {"pressure blur", StrokeFlag_BLUR | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.65f, 0.65f, 0.65f},
        {"gradient paint", StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
        {"gradient eraser", StrokeFlag_ERASER | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.9f, 0.2f},
        {"gradient blur", StrokeFlag_BLUR | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
    };
    auto set_pressures = [&](const ToolCase& tool, int cap, bool long_segment) {
        double long_a = cap == 3 ? -28.0 : -5000000000.0;
        double long_b = cap == 4 ? 28.0 : 5000000000.0;
        double x_a = long_segment ? long_a : (cap == 3 ? -28.0 : -4096.0);
        double x_b = long_segment ? long_b : (cap == 4 ? 28.0 : 4096.0);
        pressures[0] = (f32)(tool.pressure_a + (tool.pressure_b - tool.pressure_a) * ((x_a - long_a) / (long_b - long_a)));
        pressures[1] = (f32)(tool.pressure_a + (tool.pressure_b - tool.pressure_a) * ((x_b - long_a) / (long_b - long_a)));
    };
    int total_worst = 0;
    r->tile_cache_unlimited = true;
    for ( const ToolCase& tool : cases ) {
        saved->flags = tool.flags;
        saved->brush.alpha = tool.alpha;
        saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
        int tool_worst = 0;
        for ( int test = 0; test < 5; ++test ) {
            view->angle = test == 1 || test == 2 ? 0.31f : 0;
            view->flipped = test == 2;
            view->pan_center = test == 1 || test == 2 ? v2l{64, -32} : v2l{0, 0};
            gpu_update_canvas(r, milton.canvas, view);
            gpu_free_strokes(saved, 1, r);
            points[0] = {4096, 4099}; points[1] = {8192, 8195};
            render(baseline);
            gpu_free_strokes(saved, 1, r);
            points[0] = {-4096, -4093}; points[1] = {4096, 4099};
            if ( test == 3 ) { points[0] = {-28, -25}; }
            if ( test == 4 ) { points[1] = {28, 31}; }
            set_pressures(tool, test, false);
            render(reference);
            gpu_free_strokes(saved, 1, r);
            points[0] = {-5000000000LL, -4999999997LL};
            points[1] = {5000000000LL, 5000000003LL};
            if ( test == 3 ) { points[0] = {-28, -25}; }
            if ( test == 4 ) { points[1] = {28, 31}; }
            set_pressures(tool, test, true);
            render(actual);
            int changed = 0;
            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                tool_worst = max(tool_worst, abs((int)actual[i] - (int)reference[i]));
                if ( abs((int)baseline[i] - (int)reference[i]) > 2 ) { ++changed; }
            }
            if ( changed < 10 ) {
                fprintf(stderr, "Long segment %s test %d did not visibly affect the background\n", tool.name, test);
                passed = false;
            }
        }
        view->angle = 0;
        view->flipped = 0;
        view->pan_center = {};
        gpu_update_canvas(r, milton.canvas, view);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-4096, -4093}; points[1] = {4096, 4099};
        set_pressures(tool, 0, false);
        bool tile_ok = draw_tiles(reference);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-5000000000LL, -4999999997LL};
        points[1] = {5000000000LL, 5000000003LL};
        set_pressures(tool, 0, true);
        tile_ok = draw_tiles(actual) && tile_ok;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            tool_worst = max(tool_worst, abs((int)actual[i] - (int)reference[i]));
        }
        if ( !tile_ok ) {
            fprintf(stderr, "Long segment %s tile render failed\n", tool.name);
            passed = false;
        }
        total_worst = max(total_worst, tool_worst);
        if ( tool_worst > 2 ) {
            fprintf(stderr, "Long segment %s mismatch: %d LSB\n", tool.name, tool_worst);
            passed = false;
        }
    }
    saved->flags = StrokeFlag_DISTANCE_TO_OPACITY;
    saved->brush.alpha = 0.65f;
    saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, 0.65f);
    pressures[0] = pressures[1] = 0.65f;
    for ( int slope = 1; slope <= 4; ++slope ) {
        view->angle = 0;
        view->flipped = 0;
        view->pan_center = {};
        view->scale = 65536;
        gpu_update_canvas(r, milton.canvas, view);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-5000000000LL, -5000000000LL / (slope + 1) + 3};
        points[1] = {5000000000LL, 5000000000LL / (slope + 1) + 3};
        render(actual);
        RenderElement* element = get_render_element(saved->render_handle);
        u64 revision = element->revision;
        bool clipped = element->precision_clip_extent > 0;
        view->scale = 32768;
        gpu_update_canvas(r, milton.canvas, view);
        render(actual);
        element = get_render_element(saved->render_handle);
        bool reused = element->revision == revision;
        view->scale = 4;
        gpu_update_canvas(r, milton.canvas, view);
        render(actual);
        element = get_render_element(saved->render_handle);
        bool recooked = element->revision != revision;
        gpu_free_strokes(saved, 1, r);
        render(reference);
        int zoom_worst = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            zoom_worst = max(zoom_worst, abs((int)actual[i] - (int)reference[i]));
        }
        total_worst = max(total_worst, zoom_worst);
        if ( !clipped || !reused || !recooked || zoom_worst > 2 ) {
            fprintf(stderr, "Long segment zoom reuse failed for slope %d: clipped %d, reused %d, recooked %d, %d LSB\n",
                    slope, clipped, reused, recooked, zoom_worst);
            passed = false;
        }
    }
    r->disable_display_transitions = true;
    bool worker_ok = gpu_start_canvas_worker(r, window);
    if ( worker_ok ) {
        SDL_AtomicSet(&r->canvas_worker->disable_peripheral, 1);
        for ( const ToolCase& tool : cases ) {
            saved->flags = tool.flags;
            saved->brush.alpha = tool.alpha;
            saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
            gpu_free_strokes(saved, 1, r);
            points[0] = {-4096, -4093}; points[1] = {4096, 4099};
            set_pressures(tool, 0, false);
            bool tile_ok = draw_tiles(reference);
            gpu_free_strokes(saved, 1, r);
            points[0] = {-5000000000LL, -4999999997LL};
            points[1] = {5000000000LL, 5000000003LL};
            set_pressures(tool, 0, true);
            saved->bounding_rect = bounding_box_for_stroke(saved);
            list_refresh_bounds(layer);
            gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                        &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
            gpu_render(r, 0, 0, size, size);
            int generation = r->canvas_worker->requested_generation;
            u32 started = SDL_GetTicks();
            while ( SDL_AtomicGet(&r->canvas_worker->completed) != generation
                    && (u32)(SDL_GetTicks() - started) < 10000 ) {
                SDL_PumpEvents();
                SDL_Delay(1);
            }
            if ( !tile_ok || SDL_AtomicGet(&r->canvas_worker->completed) != generation ) {
                fprintf(stderr, "Long segment %s worker did not finish\n", tool.name);
                worker_ok = false;
                break;
            }
            gpu_render(r, 0, 0, size, size);
            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, actual);
            int worker_worst = 0;
            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                worker_worst = max(worker_worst, abs((int)actual[i] - (int)reference[i]));
            }
            total_worst = max(total_worst, worker_worst);
            if ( worker_worst > 2 ) {
                fprintf(stderr, "Long segment %s worker mismatch: %d LSB\n", tool.name, worker_worst);
                worker_ok = false;
            }
        }
        gpu_stop_canvas_worker(r);
    }
    passed = passed && worker_ok;
    saved->num_points = 3;
    const ToolCase multi_cases[] = {
        {"multi paint", StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
        {"multi eraser", StrokeFlag_ERASER | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
        {"multi blur", StrokeFlag_BLUR | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
    };
    bool multi_worker_ok = gpu_start_canvas_worker(r, window);
    if ( multi_worker_ok ) { SDL_AtomicSet(&r->canvas_worker->disable_peripheral, 1); }
    for ( const ToolCase& tool : multi_cases ) {
        saved->flags = tool.flags;
        saved->brush.alpha = tool.alpha;
        saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
        gpu_free_strokes(saved, 1, r);
        points[0] = {4096, 4099}; points[1] = {8192, 8195}; points[2] = {12288, 12291};
        bool tile_ok = draw_tiles(actual);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-4096, -4093}; points[1] = {0, 3}; points[2] = {4096, 4099};
        pressures[0] = (f32)(0.5 + (tool.pressure_a - 0.5) * 4096.0 / 5000000000.0);
        pressures[1] = 0.5f;
        pressures[2] = (f32)(0.5 + (tool.pressure_b - 0.5) * 4096.0 / 5000000000.0);
        render(reference);
        tile_ok = draw_tiles(baseline) && tile_ok;
        int tile_changed = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            if ( abs((int)actual[i] - (int)baseline[i]) > 2 ) { ++tile_changed; }
        }
        gpu_free_strokes(saved, 1, r);
        points[0] = {-5000000000LL, -4999999997LL};
        points[2] = {5000000000LL, 5000000003LL};
        pressures[0] = tool.pressure_a;
        pressures[2] = tool.pressure_b;
        render(actual);
        int multi_worst = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            multi_worst = max(multi_worst, abs((int)actual[i] - (int)reference[i]));
        }
        int direct_worst = multi_worst;
        tile_ok = draw_tiles(actual) && tile_ok;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            multi_worst = max(multi_worst, abs((int)actual[i] - (int)baseline[i]));
        }
        int tile_worst = multi_worst;
        if ( multi_worker_ok ) {
            gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                        &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
            gpu_render(r, 0, 0, size, size);
            int generation = r->canvas_worker->requested_generation;
            u32 started = SDL_GetTicks();
            while ( SDL_AtomicGet(&r->canvas_worker->completed) != generation
                    && (u32)(SDL_GetTicks() - started) < 10000 ) {
                SDL_PumpEvents();
                SDL_Delay(1);
            }
            if ( SDL_AtomicGet(&r->canvas_worker->completed) != generation ) {
                multi_worker_ok = false;
            } else {
                gpu_render(r, 0, 0, size, size);
                glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
                glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, actual);
                for ( size_t i = 0; i < sizeof(actual); ++i ) {
                    multi_worst = max(multi_worst, abs((int)actual[i] - (int)baseline[i]));
                }
            }
        }
        total_worst = max(total_worst, multi_worst);
        if ( !tile_ok || tile_changed < 10 || !multi_worker_ok || multi_worst > 2 ) {
            fprintf(stderr, "Long segment %s failed: tile %d, changed %d, worker %d, direct %d, tile %d, overall %d LSB\n",
                    tool.name, tile_ok, tile_changed, multi_worker_ok, direct_worst, tile_worst, multi_worst);
            passed = false;
        }
    }
    if ( r->canvas_worker ) { gpu_stop_canvas_worker(r); }

    for ( int orientation = 0; orientation < 2; ++orientation ) {
        view->angle = 0.31f;
        view->flipped = orientation != 0;
        view->pan_center = {64, -32};
        gpu_update_canvas(r, milton.canvas, view);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-4096, -4093}; points[1] = {0, 3}; points[2] = {4096, 4099};
        pressures[0] = pressures[1] = pressures[2] = 0.5f;
        render(reference);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-5000000000LL, -4999999997LL};
        points[2] = {5000000000LL, 5000000003LL};
        pressures[0] = 0.2f; pressures[2] = 0.9f;
        render(actual);
        int orientation_worst = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            orientation_worst = max(orientation_worst, abs((int)actual[i] - (int)reference[i]));
        }
        total_worst = max(total_worst, orientation_worst);
        if ( orientation_worst > 2 ) {
            fprintf(stderr, "Multi-segment rotated/flip %d mismatch: %d LSB\n", orientation, orientation_worst);
            passed = false;
        }
    }
    view->angle = 0;
    view->flipped = 0;
    view->pan_center = {};
    view->scale = 1024;
    gpu_update_canvas(r, milton.canvas, view);
    gpu_free_strokes(saved, 1, r);
    points[0] = {-5000000000LL, -4999999997LL};
    points[1] = {0, 3};
    points[2] = {3000000, 3000003};
    pressures[0] = pressures[1] = pressures[2] = 0.65f;
    render(actual);
    RenderElement* mixed_element = get_render_element(saved->render_handle);
    u64 mixed_revision = mixed_element->revision;
    ClippedSegment mixed_clip;
    bool mixed_initial = gpu_clip_segment(r, saved, 0, &mixed_clip)
                         && !gpu_clip_segment(r, saved, 1, &mixed_clip)
                         && mixed_element->precision_clip_extent > 0;
    view->scale = 900;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    bool mixed_reused = get_render_element(saved->render_handle)->revision == mixed_revision;
    view->scale = 700;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    mixed_element = get_render_element(saved->render_handle);
    bool mixed_recooked = mixed_element->revision != mixed_revision
                          && gpu_clip_segment(r, saved, 1, &mixed_clip);
    mixed_revision = mixed_element->revision;
    render(actual);
    bool mixed_stable = get_render_element(saved->render_handle)->revision == mixed_revision;
    gpu_free_strokes(saved, 1, r);
    render(reference);
    int mixed_worst = 0;
    for ( size_t i = 0; i < sizeof(actual); ++i ) {
        mixed_worst = max(mixed_worst, abs((int)actual[i] - (int)reference[i]));
    }
    if ( !mixed_initial || !mixed_reused || !mixed_recooked || !mixed_stable || mixed_worst > 2 ) {
        fprintf(stderr, "Mixed segment cache failed: initial %d, reused %d, recooked %d, stable %d, %d LSB\n",
                mixed_initial, mixed_reused, mixed_recooked, mixed_stable, mixed_worst);
        passed = false;
    }
    saved->num_points = 2;
    points[0] = {3000000, 3000000};
    points[1] = {5000000, 5000000};
    RenderElement probe = {};
    probe.vbo_stroke = 1;
    probe.padding_scale = 1024;
    probe.precision_tested_scale = 1024;
    probe.precision_uncut_max_distance = 5000000;
    bool offscreen_reused = !gpu_stroke_needs_cook(&probe, r, saved)
                            && probe.precision_tested_scale == view->scale
                            && probe.precision_tested_extent == r->precision_view_extent
                            && !gpu_stroke_needs_cook(&probe, r, saved);
    if ( !offscreen_reused ) {
        fprintf(stderr, "Unclipped offscreen segment was not cached after testing\n");
        passed = false;
    }
    view->scale = 4;
    view->angle = 0;
    view->flipped = 0;
    view->pan_center = {};
    gpu_update_canvas(r, milton.canvas, view);
    saved->brush.shape = BrushShape_RECTANGLE;
    f32 rect_angles[3] = {};
    const ToolCase rect_cases[] = {
        {"hard paint", 0, 1, 0.65f, 0.65f},
        {"soft paint", StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
        {"soft eraser", StrokeFlag_ERASER | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.9f, 0.2f},
        {"soft blur", StrokeFlag_BLUR | StrokeFlag_PRESSURE_TO_OPACITY | StrokeFlag_DISTANCE_TO_OPACITY, 0.8f, 0.2f, 0.9f},
    };
    bool rect_worker_ok = gpu_start_canvas_worker(r, window);
    if ( rect_worker_ok ) { SDL_AtomicSet(&r->canvas_worker->disable_peripheral, 1); }
    for ( const ToolCase& tool : rect_cases ) {
        saved->flags = tool.flags;
        saved->brush.alpha = tool.alpha;
        saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
        for ( int axis = 0; axis < 3; ++axis ) {
            f32 angle = axis * 0.37f;
            saved->brush.shape_aspect = axis == 0 ? 0.05f : (axis == 1 ? 0.2f : 1.0f);
            saved->brush.shape_axis_x = cosf(angle);
            saved->brush.shape_axis_y = sinf(angle);
            rect_angles[0] = rect_angles[1] = angle;
            saved->angles = axis == 1 ? rect_angles : NULL;
            for ( int cap = 0; cap <= 4; cap += 4 ) {
                bool tile_ok = true;
                if ( axis == 1 && cap == 0 ) {
                    gpu_free_strokes(saved, 1, r);
                    points[0] = {4096, 4099}; points[1] = {8192, 8195};
                    set_pressures(tool, cap, false);
                    tile_ok = draw_tiles(actual);
                }
                gpu_free_strokes(saved, 1, r);
                points[0] = {-4096, -4093}; points[1] = {4096, 4099};
                if ( cap == 4 ) { points[1] = {28, 31}; }
                set_pressures(tool, cap, false);
                render(reference);
                int tile_changed = 10;
                if ( axis == 1 && cap == 0 ) {
                    tile_ok = draw_tiles(baseline) && tile_ok;
                    tile_changed = 0;
                    for ( size_t i = 0; i < sizeof(actual); ++i ) {
                        if ( abs((int)actual[i] - (int)baseline[i]) > 2 ) { ++tile_changed; }
                    }
                }
                gpu_free_strokes(saved, 1, r);
                points[0] = {-5000000000LL, -4999999997LL};
                points[1] = {5000000000LL, 5000000003LL};
                if ( cap == 4 ) { points[1] = {28, 31}; }
                set_pressures(tool, cap, true);
                render(actual);
                int rect_worst = 0;
                for ( size_t i = 0; i < sizeof(actual); ++i ) {
                    rect_worst = max(rect_worst, abs((int)actual[i] - (int)reference[i]));
                }
                if ( axis == 1 && cap == 0 ) {
                    tile_ok = draw_tiles(actual) && tile_ok;
                    for ( size_t i = 0; i < sizeof(actual); ++i ) {
                        rect_worst = max(rect_worst, abs((int)actual[i] - (int)baseline[i]));
                    }
                    if ( rect_worker_ok ) {
                        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                                    &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
                        gpu_render(r, 0, 0, size, size);
                        int generation = r->canvas_worker->requested_generation;
                        u32 started = SDL_GetTicks();
                        while ( SDL_AtomicGet(&r->canvas_worker->completed) != generation
                                && (u32)(SDL_GetTicks() - started) < 10000 ) {
                            SDL_PumpEvents();
                            SDL_Delay(1);
                        }
                        if ( SDL_AtomicGet(&r->canvas_worker->completed) != generation ) {
                            rect_worker_ok = false;
                        } else {
                            gpu_render(r, 0, 0, size, size);
                            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
                            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
                            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, actual);
                            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                                rect_worst = max(rect_worst, abs((int)actual[i] - (int)baseline[i]));
                            }
                        }
                    }
                }
                total_worst = max(total_worst, rect_worst);
                if ( !tile_ok || tile_changed < 10 || !rect_worker_ok || rect_worst > 2 ) {
                    fprintf(stderr, "Long rectangular %s axis %d cap %d: tile %d, changed %d, worker %d, %d LSB\n",
                            tool.name, axis, cap, tile_ok, tile_changed, rect_worker_ok, rect_worst);
                    passed = false;
                }
            }
        }
    }
    if ( r->canvas_worker ) { gpu_stop_canvas_worker(r); }

    saved->angles = NULL;
    saved->brush.shape_aspect = 0.05f;
    saved->brush.shape_axis_x = cosf(0.37f);
    saved->brush.shape_axis_y = sinf(0.37f);
    for ( int direction = 0; direction < 4; ++direction ) {
        v2l short_delta = direction == 0 ? v2l{4096, 0} :
                          direction == 1 ? v2l{0, 4096} :
                          direction == 2 ? v2l{4096, 1024} : v2l{4096, -2048};
        v2l long_delta = direction == 0 ? v2l{5000000000LL, 0} :
                         direction == 1 ? v2l{0, 5000000000LL} :
                         direction == 2 ? v2l{5000000000LL, 1250000000LL} :
                                          v2l{5000000000LL, -2500000000LL};
        gpu_free_strokes(saved, 1, r);
        points[0] = {-short_delta.x, 3 - short_delta.y};
        points[1] = {short_delta.x, 3 + short_delta.y};
        pressures[0] = pressures[1] = 0.5f;
        render(reference);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-long_delta.x, 3 - long_delta.y};
        points[1] = {long_delta.x, 3 + long_delta.y};
        pressures[0] = 0.2f; pressures[1] = 0.8f;
        render(actual);
        int direction_worst = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            direction_worst = max(direction_worst, abs((int)actual[i] - (int)reference[i]));
        }
        total_worst = max(total_worst, direction_worst);
        if ( direction_worst > 2 ) {
            fprintf(stderr, "Long rectangular direction %d: %d LSB\n", direction, direction_worst);
            passed = false;
        }
    }

    saved->num_points = 3;
    saved->angles = NULL;
    saved->brush.shape_aspect = 0.2f;
    saved->brush.shape_axis_x = cosf(0.37f);
    saved->brush.shape_axis_y = sinf(0.37f);
    for ( int orientation = 0; orientation < 2; ++orientation ) {
        view->angle = 0.31f;
        view->flipped = orientation != 0;
        view->pan_center = {64, -32};
        gpu_update_canvas(r, milton.canvas, view);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-4096, -4093}; points[1] = {0, 3}; points[2] = {4096, 4099};
        pressures[0] = pressures[1] = pressures[2] = 0.5f;
        render(reference);
        gpu_free_strokes(saved, 1, r);
        points[0] = {-5000000000LL, -4999999997LL};
        points[2] = {5000000000LL, 5000000003LL};
        pressures[0] = 0.2f; pressures[2] = 0.9f;
        render(actual);
        int rect_worst = 0;
        for ( size_t i = 0; i < sizeof(actual); ++i ) {
            rect_worst = max(rect_worst, abs((int)actual[i] - (int)reference[i]));
        }
        total_worst = max(total_worst, rect_worst);
        if ( rect_worst > 2 ) {
            fprintf(stderr, "Multi-segment rectangular rotated/flip %d: %d LSB\n", orientation, rect_worst);
            passed = false;
        }
    }
    view->angle = 0;
    view->flipped = 0;
    view->pan_center = {};
    view->scale = 1024;
    gpu_update_canvas(r, milton.canvas, view);
    gpu_free_strokes(saved, 1, r);
    points[0] = {-5000000000LL, -4999999997LL};
    points[1] = {0, 3};
    points[2] = {3000000, 3000003};
    pressures[0] = pressures[1] = pressures[2] = 0.65f;
    render(actual);
    mixed_element = get_render_element(saved->render_handle);
    mixed_revision = mixed_element->revision;
    mixed_initial = gpu_clip_segment(r, saved, 0, &mixed_clip)
                    && !gpu_clip_segment(r, saved, 1, &mixed_clip)
                    && mixed_element->precision_clip_extent > 0;
    view->scale = 700;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    mixed_element = get_render_element(saved->render_handle);
    mixed_recooked = mixed_element->revision != mixed_revision
                     && gpu_clip_segment(r, saved, 1, &mixed_clip);
    gpu_free_strokes(saved, 1, r);
    render(reference);
    mixed_worst = 0;
    for ( size_t i = 0; i < sizeof(actual); ++i ) {
        mixed_worst = max(mixed_worst, abs((int)actual[i] - (int)reference[i]));
    }
    if ( !mixed_initial || !mixed_recooked || mixed_worst > 2 ) {
        fprintf(stderr, "Mixed rectangular segment cache failed: initial %d, recooked %d, %d LSB\n",
                mixed_initial, mixed_recooked, mixed_worst);
        passed = false;
    }
    saved->num_points = 2;
    saved->angles = rect_angles;
    view->scale = 4;
    gpu_update_canvas(r, milton.canvas, view);
    struct TiltCase { i64 a, b; f32 angle_a, angle_b, reference_angle; };
    const TiltCase tilt_cases[] = {
        {-5000000000LL, 5000000000LL, 0.0f, 0.1f, 0.05f},
        {-1000000000LL, 9000000000LL, 0.0f, 1.2f, 1.2f / 14.0f},
        {-3000000000LL, 7000000000LL, 0.0f, 1.2f, 5.0f * 1.2f / 14.0f},
        {-3000000000LL, 7000000000LL, 1.4f, -1.4f, 1.4f + (3.141592654f - 2.8f) / 4.0f},
    };
    bool tilt_worker_ok = gpu_start_canvas_worker(r, window);
    if ( tilt_worker_ok ) { SDL_AtomicSet(&r->canvas_worker->disable_peripheral, 1); }
    for ( const ToolCase& tool : rect_cases ) {
        saved->flags = tool.flags;
        saved->brush.alpha = tool.alpha;
        saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
        for ( size_t ti = 0; ti < array_count(tilt_cases); ++ti ) {
            const TiltCase& tilt = tilt_cases[ti];
            view->angle = ti == 1 || ti == 2 ? 0.31f : 0.0f;
            view->flipped = ti == 2;
            view->pan_center = ti == 1 || ti == 2 ? v2l{64, -32} : v2l{0, 0};
            gpu_update_canvas(r, milton.canvas, view);
            bool tile_ok = true;
            if ( ti == 1 ) {
                gpu_free_strokes(saved, 1, r);
                points[0] = {4096, 4099}; points[1] = {8192, 8195};
                pressures[0] = pressures[1] = 0.5f;
                rect_angles[0] = rect_angles[1] = tilt.reference_angle;
                tile_ok = draw_tiles(actual);
            }
            gpu_free_strokes(saved, 1, r);
            points[0] = {-4096, -4093}; points[1] = {4096, 4099};
            double span = (double)tilt.b - tilt.a;
            pressures[0] = (f32)(tool.pressure_a + (tool.pressure_b - tool.pressure_a) * (-4096.0 - tilt.a) / span);
            pressures[1] = (f32)(tool.pressure_a + (tool.pressure_b - tool.pressure_a) * (4096.0 - tilt.a) / span);
            rect_angles[0] = rect_angles[1] = tilt.reference_angle;
            render(reference);
            int tile_changed = 10;
            if ( ti == 1 ) {
                tile_ok = draw_tiles(baseline) && tile_ok;
                tile_changed = 0;
                for ( size_t i = 0; i < sizeof(actual); ++i ) {
                    if ( abs((int)actual[i] - (int)baseline[i]) > 2 ) { ++tile_changed; }
                }
            }
            gpu_free_strokes(saved, 1, r);
            points[0] = {tilt.a, tilt.a + 3}; points[1] = {tilt.b, tilt.b + 3};
            pressures[0] = tool.pressure_a; pressures[1] = tool.pressure_b;
            rect_angles[0] = tilt.angle_a; rect_angles[1] = tilt.angle_b;
            render(actual);
            int tilt_worst = 0;
            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                tilt_worst = max(tilt_worst, abs((int)actual[i] - (int)reference[i]));
            }
            if ( ti == 1 ) {
                tile_ok = draw_tiles(actual) && tile_ok;
                for ( size_t i = 0; i < sizeof(actual); ++i ) {
                    tilt_worst = max(tilt_worst, abs((int)actual[i] - (int)baseline[i]));
                }
                if ( tilt_worker_ok ) {
                    gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                                &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
                    gpu_render(r, 0, 0, size, size);
                    int generation = r->canvas_worker->requested_generation;
                    u32 started = SDL_GetTicks();
                    while ( SDL_AtomicGet(&r->canvas_worker->completed) != generation
                            && (u32)(SDL_GetTicks() - started) < 10000 ) {
                        SDL_PumpEvents();
                        SDL_Delay(1);
                    }
                    if ( SDL_AtomicGet(&r->canvas_worker->completed) != generation ) {
                        tilt_worker_ok = false;
                    } else {
                        gpu_render(r, 0, 0, size, size);
                        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
                        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
                        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, actual);
                        for ( size_t i = 0; i < sizeof(actual); ++i ) {
                            tilt_worst = max(tilt_worst, abs((int)actual[i] - (int)baseline[i]));
                        }
                    }
                }
            }
            total_worst = max(total_worst, tilt_worst);
            if ( !tile_ok || tile_changed < 10 || !tilt_worker_ok || tilt_worst > 2 ) {
                fprintf(stderr, "Long rectangular varying tilt %s (%.2f to %.2f): tile %d, changed %d, worker %d, %d LSB\n",
                        tool.name, tilt.angle_a, tilt.angle_b, tile_ok, tile_changed, tilt_worker_ok, tilt_worst);
                passed = false;
            }
        }
    }
    if ( r->canvas_worker ) { gpu_stop_canvas_worker(r); }
    view->angle = 0;
    view->flipped = 0;
    view->pan_center = {};
    gpu_update_canvas(r, milton.canvas, view);
    for ( const ToolCase& tool : rect_cases ) {
        saved->flags = tool.flags;
        saved->brush.alpha = tool.alpha;
        saved->brush.color = to_premultiplied(v3f{0.85f, 0.2f, 0.1f}, tool.alpha);
        const i64 starts[] = {-60000, -8571, -42857, -30000};
        for ( size_t ti = 0; ti < array_count(tilt_cases); ++ti ) {
            const TiltCase& tilt = tilt_cases[ti];
            i64 a = starts[ti], b = a + 120000;
            points[0] = {a, a + 3}; points[1] = {b, b + 3};
            pressures[0] = tool.pressure_a; pressures[1] = tool.pressure_b;
            rect_angles[0] = tilt.angle_a; rect_angles[1] = tilt.angle_b;
            i64 extent = r->precision_view_extent;
            r->precision_view_extent = 0;
            gpu_free_strokes(saved, 1, r);
            render(reference);
            r->precision_view_extent = extent;
            gpu_free_strokes(saved, 1, r);
            render(actual);
            bool clipped_tilt = get_render_element(saved->render_handle)->precision_clip_extent != 0;
            int original_worst = 0;
            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                original_worst = max(original_worst, abs((int)actual[i] - (int)reference[i]));
            }
            total_worst = max(total_worst, original_worst);
            if ( !clipped_tilt || original_worst > 2 ) {
                fprintf(stderr, "Varying tilt %s differs from original shader: clipped %d, %d LSB\n",
                        tool.name, clipped_tilt, original_worst);
                passed = false;
            }
        }
    }
    gpu_free_strokes(saved, 1, r);
    points[0] = {-8571, -8568}; points[1] = {111429, 111432};
    pressures[0] = 0.2f; pressures[1] = 0.9f;
    rect_angles[0] = 0.0f; rect_angles[1] = 1.2f;
    render(actual);
    mixed_element = get_render_element(saved->render_handle);
    mixed_revision = mixed_element->revision;
    bool tilt_clipped = mixed_element->precision_clip_extent != 0;
    view->scale = 64;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    mixed_element = get_render_element(saved->render_handle);
    bool tilt_recooked = mixed_element->revision != mixed_revision
                         && mixed_element->precision_clip_extent == 0;
    gpu_free_strokes(saved, 1, r);
    render(reference);
    int tilt_zoom_worst = 0;
    for ( size_t i = 0; i < sizeof(actual); ++i ) {
        tilt_zoom_worst = max(tilt_zoom_worst, abs((int)actual[i] - (int)reference[i]));
    }
    if ( !tilt_clipped || !tilt_recooked || tilt_zoom_worst > 2 ) {
        fprintf(stderr, "Varying tilt zoom recook failed: clipped %d, recooked %d, %d LSB\n",
                tilt_clipped, tilt_recooked, tilt_zoom_worst);
        passed = false;
    }
    view->scale = 4;
    gpu_update_canvas(r, milton.canvas, view);
    points[0] = {-5000000000LL, -4999999997LL};
    points[1] = {5000000000LL, 5000000003LL};
    rect_angles[0] = 0.0f; rect_angles[1] = 0.3f;
    bool tilt_guards = !gpu_clip_segment(r, saved, 0, &mixed_clip);
    rect_angles[1] = 0.1f;
    points[0] = {-28, -25};
    tilt_guards &= !gpu_clip_segment(r, saved, 0, &mixed_clip);
    points[0] = {-5000000000LL, -4999999997LL};
    points[1] = {28, 31};
    tilt_guards &= !gpu_clip_segment(r, saved, 0, &mixed_clip);
    points[1] = {5000000000LL, 5000000003LL};
    rect_angles[1] = 0.196349541f;
    tilt_guards &= !gpu_clip_segment(r, saved, 0, &mixed_clip);
    if ( !tilt_guards ) {
        fprintf(stderr, "Varying-tilt clipping accepted a cap, band boundary or ambiguous subdivision\n");
        passed = false;
    }
    saved->angles = NULL;
    passed = passed && glGetError() == GL_NO_ERROR;
    fprintf(passed ? stdout : stderr, "Long segment eraser, soft paint and blur: %s (%d LSB)\n",
            passed ? "passed" : "FAILED", total_worst);
    gpu_free_strokes(r, milton.canvas);
    gpu_release_data(r);
    arena_free(&milton.root_arena);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

static bool
test_large_layer_blur()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int width = 48, height = 32;
    SDL_Window* window = SDL_CreateWindow("Large layer blur test", 0, 0, width, height,
                                           SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize large layer blur OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, width, height, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    RenderBackend* r = milton.renderer;
    CanvasView* view = milton.view;
    bool passed = gpu_init(r, view, &milton.gui->picker);
    if ( !passed ) {
        fprintf(stderr, "Cannot initialize large layer blur renderer\n");
        arena_free(&milton.root_arena);
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return false;
    }
    gpu_resize(r, view);
    gpu_update_canvas(r, milton.canvas, view);
    u8 source[width * height * 4] = {};
    u8 legacy[width * height * 4] = {};
    u8 actual[width * height * 4] = {};
    for ( int y = 0; y < height; ++y ) {
        for ( int x = 0; x < width; ++x ) {
            size_t i = ((size_t)y * width + x) * 4;
            source[i] = (u8)((x * 53 + y * 17) % 256);
            source[i + 1] = (u8)((x * 7 + y * 89) % 256);
            source[i + 2] = (u8)((x * 31 + y * 37) % 256);
            source[i + 3] = (u8)((x * 11 + y * 23) % 256);
        }
    }
    GLuint input = gl::new_color_texture(width, height);
    GLuint output = gl::new_color_texture(width, height);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, input);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, source);
    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, output, 0);
    glViewport(0, 0, width, height);
    glScissor(0, 0, width, height);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    auto run = [&](i64 kernel, int direction, bool large, u8* pixels) {
        glBindTexture(GL_TEXTURE_2D, input);
        box_filter_pass(r, kernel, direction, large);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Large layer blur FAILED: %s\n", message); passed = false; }
    };
    int worst = 0;
    const i64 kernels[] = {99, 100, 149, 150, 999, 1000, 9999, 10000};
    for ( int direction = 0; direction < 2; ++direction ) {
        for ( i64 kernel : kernels ) {
            run(kernel, direction, false, legacy);
            run(kernel, direction, true, actual);
            for ( size_t i = 0; i < sizeof(actual); ++i ) {
                worst = max(worst, abs((int)actual[i] - (int)legacy[i]));
            }
        }
    }
    check(worst <= 2, "large-kernel path must match legacy edge-clamped pixels");
    LayerEffect effect = {};
    effect.blur.kernel_size = 8;
    effect.blur.original_scale = 536870912;
    check(layer_blur_kernel_size(&effect, 536870912) == 8,
          "multiplication must not overflow before scaling");
    effect.blur.kernel_size = INT32_MAX;
    effect.blur.original_scale = INT32_MAX;
    i64 huge = layer_blur_kernel_size(&effect, 4);
    check(huge == 1152921503533105152LL, "large kernel size must remain 64-bit");
    bool huge_matches = true;
    for ( int direction = 0; direction < 2; ++direction ) {
        run(huge, direction, true, actual);
        for ( int y = 0; y < height; ++y ) {
            for ( int x = 0; x < width; ++x ) {
                for ( int c = 0; c < 4; ++c ) {
                    size_t pixel = ((size_t)y * width + x) * 4 + c;
                    size_t low = direction == 0 ? (size_t)x * 4 + c : (size_t)y * width * 4 + c;
                    size_t high = direction == 0 ? ((size_t)(height - 1) * width + x) * 4 + c
                                                 : ((size_t)y * width + width - 1) * 4 + c;
                    int expected = (int)floor(sqrt((source[low] * source[low] + source[high] * source[high]) * 0.5) + 0.5);
                    if ( abs((int)actual[pixel] - expected) > 1 ) { huge_matches = false; }
                }
            }
            check(huge_matches, "huge kernels must retain the correct clamped-edge weights");
        }
    }
    Layer* layer = milton.canvas->working_layer;
    effect = {};
    effect.type = LayerEffectType_BLUR;
    effect.enabled = true;
    effect.blur.kernel_size = 8;
    view->scale = MILTON_DEFAULT_SCALE;  // Leaves room for the 2^20 rescale below within the renderer's i32 scale.
    effect.blur.original_scale = (i32)view->scale;
    layer->effects = &effect;
    v2l line[] = {raster_to_canvas(view, {12, 16}), raster_to_canvas(view, {36, 16})};
    f32 pressure[] = {1, 1};
    Stroke stroke = {};
    stroke.points = line;
    stroke.pressures = pressure;
    stroke.num_points = 2;
    stroke.layer_id = layer->id;
    stroke.brush = default_brush();
    stroke.brush.radius = 4 * view->scale;
    stroke.brush.pressure_size = 0;
    stroke.brush.color = to_premultiplied(v3f{0.8f, 0.3f, 0.2f}, 1);
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    Stroke* saved = layer::layer_push_stroke(layer, stroke);
    auto render = [&](u8* pixels) {
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, layer,
                                    &milton.working_stroke, 0, 0, width, height);
        gpu_render_canvas(r, 0, 0, width, height, 0);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    gpu_update_canvas(r, milton.canvas, view);
    render(legacy);
    gpu_free_strokes(saved, 1, r);
    const i64 factor = 1048576;
    for ( int i = 0; i < 2; ++i ) { line[i].x *= factor; line[i].y *= factor; }
    saved->brush.radius *= factor;
    saved->bounding_rect = bounding_box_for_stroke(saved);
    view->pan_center.x *= factor;
    view->pan_center.y *= factor;
    view->scale *= factor;
    effect.blur.original_scale *= (i32)factor;
    gpu_update_canvas(r, milton.canvas, view);
    render(actual);
    int scale_worst = 0;
    for ( size_t i = 0; i < sizeof(actual); ++i ) {
        scale_worst = max(scale_worst, abs((int)actual[i] - (int)legacy[i]));
    }
    check(scale_worst <= 2, "rescaled layer effects must preserve rendered pixels");
    effect.blur.kernel_size = INT32_MAX;
    render(actual);
    bool huge_pipeline_clear = true;
    for ( size_t i = 3; i < sizeof(actual); i += 4 ) {
        if ( actual[i] != 0 ) { huge_pipeline_clear = false; break; }
    }
    check(huge_pipeline_clear, "large effect must run through the layer compositor with edge-clamped output");
    layer->effects = NULL;
    check(glGetError() == GL_NO_ERROR, "OpenGL must report no errors");
    fprintf(passed ? stdout : stderr, "Wide layer blur kernels and edge-clamped pixels: %s (legacy %d, rescaled %d LSB)\n",
            passed ? "passed" : "FAILED", worst, scale_worst);
    glDeleteTextures(1, &input);
    glDeleteTextures(1, &output);
    gpu_free_strokes(r, milton.canvas);
    gpu_release_data(r);
    arena_free(&milton.root_arena);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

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
    ImDrawList* dl = ImGui::GetOverlayDrawList();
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
    dl->AddPolyline(reference, 3, color, false, 1.5f);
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
    dl = ImGui::GetOverlayDrawList();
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
    check(ImGui::GetOverlayDrawList()->VtxBuffer.Size > 0,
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
    check(!selection.overlay_precision_limited && ImGui::GetOverlayDrawList()->VtxBuffer.Size > 0,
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
        tick(false, NULL, 0, MiltonInputFlags_END_STROKE);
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
            tick(false, NULL, MiltonInputFlags_END_STROKE);
            SDL_SetModState(KMOD_NONE);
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
        drag(v2l{10, 10}, v2l{30, 30}, KMOD_NONE);
        check(selection.armed && raster_contains(20, 20) && !raster_contains(35, 35),
              "the lasso stays armed after an outline");
        drag(v2l{20, 20}, v2l{40, 40}, KMOD_LSHIFT);
        check(selection.armed && raster_contains(15, 15) && raster_contains(35, 35), "Shift+drag adds");
        drag(v2l{22, 22}, v2l{28, 28}, KMOD_LALT);
        check(selection.armed && !raster_contains(25, 25) && raster_contains(15, 15) && raster_contains(35, 35),
              "Alt+drag removes");
        drag(v2l{50, 50}, v2l{70, 70}, KMOD_NONE);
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
        SDL_SetModState(KMOD_LSHIFT);
        v2l grab = {60, 60}, moved_to = {64, 60};
        tick(true, &grab);
        check(selection.state == SelState_XFORM_DRAG, "Shift+drag during Ctrl+T transforms instead of adding");
        tick(true, &moved_to);
        tick(false, NULL, MiltonInputFlags_END_STROKE);
        SDL_SetModState(KMOD_NONE);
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
            tick(false, NULL, MiltonInputFlags_END_STROKE);
            milton.flags = saved_flags;
            settings.position_smoothing = saved_smoothing;
        }
        selection_command(&milton, SelCmd_CANCEL);
        tick(false, NULL);
        check(!selection.armed, "Esc leaves the lasso");

        // Ctrl+drag on an area behaves like Ctrl+T followed by a gizmo drag.
        selection_command(&milton, SelCmd_ARM_LASSO);
        tick(false, NULL);
        drag(v2l{50, 50}, v2l{70, 70}, KMOD_NONE);
        before = selection.region;
        SDL_SetModState(KMOD_LCTRL);
        tick(true, &grab);
        check(selection.xform_mode && selection.state == SelState_XFORM_DRAG && !selection.armed,
              "Ctrl+drag starts a transform drag");
        tick(true, &moved_to);
        tick(false, NULL, MiltonInputFlags_END_STROKE);
        SDL_SetModState(KMOD_NONE);
        check(selection.xform_mode && selection.region != before, "Ctrl+drag moved the area");
        selection_command(&milton, SelCmd_COMMIT);
        tick(false, NULL);
        check(!selection.xform_mode && selection.armed, "the lasso resumes after a Ctrl+drag transform");
        drag(v2l{100, 100}, v2l{120, 120}, KMOD_NONE);
        SDL_SetModState(KMOD_LCTRL);
        v2l empty_grab = {110, 110};
        b32 consumed = tick(true, &empty_grab);
        consumed = consumed && tick(true, &empty_grab);
        check(consumed && !selection.xform_mode && selection.state == SelState_IDLE,
              "Ctrl+drag on an empty area does not paint or lasso");
        tick(false, NULL, MiltonInputFlags_END_STROKE);
        SDL_SetModState(KMOD_NONE);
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
        drag(v2l{10, 10}, v2l{70, 25}, KMOD_NONE);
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
test_legacy_resolution_migration()
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Legacy resolution migration FAILED: %s\n", message); passed = false; }
    };
    Layer* layer = (Layer*)calloc(1, sizeof(Layer));
    if ( !layer ) {
        fprintf(stderr, "Legacy resolution migration FAILED: cannot allocate layer\n");
        return false;
    }
    CanvasState canvas = {};
    canvas.root_layer = layer;
    strokelist_init_bucket(&layer->strokes.root);
    CanvasView view = {};
    view.scale = 4;
    view.pan_center = {150, -250};
    view.angle = 0.25f;
    Brush brushes[2] = {};
    brushes[0].radius = 10;
    brushes[1].radius = 20;
    LayerEffect effect = {}, group_effect = {};
    effect.type = group_effect.type = LayerEffectType_BLUR;
    effect.blur.original_scale = 512;
    group_effect.blur.original_scale = 1024;
    layer->effects = &effect;
    LayerGroup parent = {}, child = {};
    parent.children = &child;
    child.effects = &group_effect;
    layer->groups = &parent;
    v2l points[] = {{-100, 200}, {500, -600}};
    f32 pressures[] = {0.25f, 0.75f};
    f32 angles[] = {0.3f, 0.8f};
    Stroke stroke = {};
    stroke.points = points;
    stroke.pressures = pressures;
    stroke.angles = angles;
    stroke.num_points = 2;
    stroke.brush = default_brush();
    stroke.brush.radius = 30;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);
    Stroke* saved = get(&layer->strokes, 0);

    auto expect_unchanged_failure = [&](LegacyResolutionResult expected, const char* message) {
        CanvasView before_view = view;
        Brush before_brushes[2] = {brushes[0], brushes[1]};
        Stroke before_stroke = *saved;
        v2l before_points[] = {points[0], points[1]};
        Rect before_bucket = layer->strokes.root.bounding_rect;
        i32 before_effect = effect.blur.original_scale;
        i32 before_group_effect = group_effect.blur.original_scale;
        LegacyResolutionResult result = rescale_loaded_legacy_canvas(&canvas, &view, brushes, 2);
        check(result == expected && memcmp(&view, &before_view, sizeof(view)) == 0
              && brush_equal(brushes[0], before_brushes[0])
              && brush_equal(brushes[1], before_brushes[1])
              && memcmp(saved, &before_stroke, sizeof(*saved)) == 0
              && memcmp(points, before_points, sizeof(points)) == 0
              && memcmp(&layer->strokes.root.bounding_rect, &before_bucket, sizeof(Rect)) == 0
              && effect.blur.original_scale == before_effect
              && group_effect.blur.original_scale == before_group_effect, message);
    };

    points[1].x = INT64_MAX / LEGACY_RESOLUTION_FACTOR + 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "point overflow must not partially migrate");
    points[1].x = INT64_MAX / LEGACY_RESOLUTION_FACTOR;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "expanded stroke bounds must fit");
    points[1].x = 500;
    points[1].y = INT64_MIN / LEGACY_RESOLUTION_FACTOR - 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "negative point overflow must not partially migrate");
    points[1].y = -600;
    StrokeBucket* second = (StrokeBucket*)calloc(1, sizeof(StrokeBucket));
    if ( second ) {
        for ( int i = 1; i < STROKELIST_BUCKET_COUNT; ++i ) { layer->strokes.root.data[i] = *saved; }
        v2l distant = {INT64_MAX / LEGACY_RESOLUTION_FACTOR + 1, 0};
        second->data[0] = *saved;
        second->data[0].points = &distant;
        second->data[0].num_points = 1;
        layer->strokes.root.next = second;
        layer->strokes.count = STROKELIST_BUCKET_COUNT + 1;
        expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "later bucket overflow must not partially migrate");
        layer->strokes.root.next = NULL;
        layer->strokes.count = 1;
        free(second);
    } else {
        check(false, "cannot allocate second test bucket");
    }
    view.pan_center.y = INT64_MIN / LEGACY_RESOLUTION_FACTOR - 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "camera overflow must not partially migrate");
    view.pan_center.y = -250;
    view.scale = INT32_MAX / LEGACY_RESOLUTION_FACTOR + 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "renderer scale overflow must not partially migrate");
    view.scale = 4;
    brushes[1].radius = INT64_MAX / LEGACY_RESOLUTION_FACTOR + 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "tool radius overflow must not partially migrate");
    brushes[1].radius = 20;
    saved->brush.radius = INT64_MAX / LEGACY_RESOLUTION_FACTOR + 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "stroke radius overflow must not partially migrate");
    saved->brush.radius = 30;
    group_effect.blur.original_scale = INT32_MAX / (i32)LEGACY_RESOLUTION_FACTOR + 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "nested blur overflow must not partially migrate");
    group_effect.blur.original_scale = 1024;
    canvas.redo_stack.count = 1;
    expect_unchanged_failure(LegacyResolution_NOT_FRESHLY_LOADED, "redo state must prevent migration");
    canvas.redo_stack.count = 0;
    saved->render_handle = 1;
    expect_unchanged_failure(LegacyResolution_NOT_FRESHLY_LOADED, "cooked geometry must prevent migration");
    saved->render_handle = 0;

    check(rescale_loaded_legacy_canvas(&canvas, &view, brushes, 2) == LegacyResolution_OK,
          "representable drawing must migrate");
    check(view.scale == 1024 && view.pan_center.x == 38400 && view.pan_center.y == -64000
          && view.angle == 0.25f && brushes[0].radius == 2560 && brushes[1].radius == 5120,
          "camera and tool brush conversion");
    check(points[0].x == -25600 && points[0].y == 51200
          && points[1].x == 128000 && points[1].y == -153600
          && saved->brush.radius == 7680 && pressures[0] == 0.25f && angles[1] == 0.8f,
          "stroke geometry must scale without changing pressure or tilt");
    Rect bounds = bounding_box_for_stroke(saved);
    check(memcmp(&saved->bounding_rect, &bounds, sizeof(Rect)) == 0
          && memcmp(&layer->strokes.root.bounding_rect, &bounds, sizeof(Rect)) == 0,
          "stroke and bucket bounds must be rebuilt");
    check(effect.blur.original_scale == 131072 && group_effect.blur.original_scale == 262144,
          "layer and nested group blur scales must be converted");

    view.scale = 4;
    view.pan_center = {};
    points[0] = {INT64_MIN / LEGACY_RESOLUTION_FACTOR + 30, 0};
    points[1] = {INT64_MAX / LEGACY_RESOLUTION_FACTOR - 30, 0};
    saved->brush.radius = 30;
    effect.blur.original_scale = 512;
    group_effect.blur.original_scale = 1024;
    check(rescale_loaded_legacy_canvas(&canvas, &view, brushes, 2) == LegacyResolution_OK
          && saved->bounding_rect.left == INT64_MIN
          && saved->bounding_rect.right == INT64_MAX - 255,
          "representable bounds at both signed limits must migrate exactly");
    free(layer);
    fprintf(passed ? stdout : stderr, "Atomic legacy coordinate migration: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_deep_zoom_documents()
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Deep zoom documents FAILED: %s\n", message); passed = false; }
    };
    Milton source = {}, restored = {};
    milton_init(&source, 320, 320, 1, NULL, MiltonInit_FOR_TEST);
    milton_init(&restored, 320, 320, 1, NULL, MiltonInit_FOR_TEST);
    check(source.persist->coordinate_resolution == MLT_RESOLUTION_DEEP
          && source.persist->mlt_binary_version == MLT_VERSION_WIDE_BRUSH
          && source.view->scale == milton_initial_scale(&source)
          && fabs(milton_zoom_level(&source, source.view->scale) - 2.0) < 0.001
          && milton_min_scale(&source) == MINIMUM_SCALE
          && milton_max_scale(&source) == (i64)VIEW_SCALE_LIMIT * MLT_RESOLUTION_DEEP,
          "new documents must use deep coordinates, limits and the default zoom level setting");
    source.settings->default_zoom_level = 5.0f;
    milton_reset_canvas_and_set_default(&source);
    check(fabs(milton_zoom_level(&source, source.view->scale) - 5.0) < 0.001,
          "new documents must follow a changed default zoom level setting");
    source.settings->default_zoom_level = 1000.0f;
    check(milton_initial_scale(&source) == milton_max_scale(&source),
          "default zoom levels beyond the limit must clamp to the farthest zoom");
    source.settings->default_zoom_level = 2.0f;

    PATH_CHAR* path = TO_PATH_STR("TEST_deep_zoom_legacy.mlt");
    PATH_CHAR* backup = TO_PATH_STR("TEST_deep_zoom_legacy.pre-deep-zoom.mlt");
    persist_remove_file(backup);
    source.persist->mlt_file_path = path;
    restored.persist->mlt_file_path = path;
    v2l saved_points[2] = {{-100, 200}, {500, -600}};
    auto write_legacy = [&](v2l second) {
        milton_reset_canvas_and_set_default(&source);
        source.persist->mlt_file_path = path;
        source.persist->coordinate_resolution = MLT_RESOLUTION_LEGACY;
        source.persist->mlt_binary_version = MLT_VERSION_WIDE_BRUSH - 1;
        source.view->scale = MILTON_DEFAULT_SCALE;
        for ( int i = 0; i < BrushEnum_COUNT; ++i ) {
            source.brushes[i].radius = source.brush_sizes[i] * MILTON_DEFAULT_SCALE;
        }
        Stroke stroke = {};
        stroke.brush = default_brush();
        stroke.brush.radius = 10 * MILTON_DEFAULT_SCALE;
        stroke.num_points = 2;
        stroke.points = arena_alloc_array(&source.canvas->arena, 2, v2l);
        stroke.pressures = arena_alloc_array(&source.canvas->arena, 2, f32);
        saved_points[1] = second;
        stroke.points[0] = saved_points[0];
        stroke.points[1] = saved_points[1];
        stroke.pressures[0] = stroke.pressures[1] = 1.0f;
        stroke.layer_id = source.canvas->working_layer->id;
        stroke.id = source.canvas->stroke_id_count++;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        v2l mask_points[] = {{-50, -50}, {50, -50}, {0, 50}};
        v2l outer_points[] = {{-60, -60}, {60, -60}, {60, 60}, {-60, 60}};
        StrokeMask* outer = stroke_mask_create(outer_points, 4);
        push(&source.canvas->masks, outer);
        StrokeMask* triangle = stroke_mask_create(mask_points, 3);
        stroke.mask = stroke_mask_chain(triangle, true, outer);
        stroke_mask_free(triangle);
        push(&source.canvas->masks, stroke.mask);
        layer::layer_push_stroke(source.canvas->working_layer, stroke);
        ViewBookmark bookmark = {};
        strcpy(bookmark.name, "Legacy spot");
        bookmark.center = {30, -40};
        bookmark.scale = 7;
        bookmark.angle = 0.5f;
        bookmark.flipped = 1;
        push(&source.canvas->bookmarks, bookmark);
        push(&source.canvas->flight_path, FlightPathKeyframe{0.0, {30, -40}, 7, 0.5f, 1, 1});
        source.flight_path->duration = 5.0;
        source.flight_path->loop = true;
        source.flags &= ~MiltonStateFlags_LAST_SAVE_FAILED;
        milton_save(&source);
        return !(source.flags & MiltonStateFlags_LAST_SAVE_FAILED);
    };
    auto header_version = [&]() {
        u32 header[3] = {};
        FILE* file = platform_fopen(path, TO_PATH_STR("rb"));
        bool ok = file && fread(header, sizeof(u32), 2, file) == 2;
        if ( file ) { fclose(file); }
        return ok ? header[1] : 0u;
    };

    // Representable legacy drawings upgrade in place after a byte-identical backup.
    check(write_legacy({500, -600}) && header_version() == MLT_VERSION_WIDE_BRUSH - 1, "write legacy drawing");
    milton_load(&restored, false);
    Stroke* loaded = restored.canvas->working_layer->strokes.count
                     ? get(&restored.canvas->working_layer->strokes, 0) : NULL;
    const i64 deep = MLT_RESOLUTION_DEEP;
    check(restored.persist->coordinate_resolution == MLT_RESOLUTION_DEEP
          && restored.persist->mlt_binary_version == MLT_VERSION_WIDE_BRUSH
          && restored.view->scale == (i64)MILTON_DEFAULT_SCALE * deep
          && loaded && loaded->points[1].x == 500 * deep
          && loaded->points[1].y == -600 * deep
          && loaded->brush.radius == 10 * MILTON_DEFAULT_SCALE * deep
          && milton_max_scale(&restored) == (i64)VIEW_SCALE_LIMIT * MLT_RESOLUTION_DEEP,
          "legacy drawing must upgrade to deep coordinates");
    check(restored.canvas->bookmarks.count == 1
          && strcmp(restored.canvas->bookmarks[0].name, "Legacy spot") == 0
          && restored.canvas->bookmarks[0].center == v2l{30 * deep, -40 * deep}
          && restored.canvas->bookmarks[0].scale == 7 * deep
          && restored.canvas->bookmarks[0].angle == 0.5f && restored.canvas->bookmarks[0].flipped == 1,
          "view bookmarks must load and upgrade with the drawing");
    check(restored.canvas->flight_path.count == 1
          && restored.canvas->flight_path[0].center == v2l{30 * deep, -40 * deep}
          && restored.canvas->flight_path[0].scale == 7 * deep
          && restored.canvas->flight_path[0].angle == 0.5f
          && restored.canvas->flight_path[0].flipped == 1
          && restored.canvas->flight_path[0].flythrough == 1
          && restored.flight_path->duration == 5.0 && restored.flight_path->loop,
          "flight path keyframes must load and upgrade with the drawing");
    check(loaded && loaded->mask && loaded->mask->count == 3
          && loaded->mask->points[2] == v2l{0, 50 * deep} && loaded->mask->bounds.left == -50 * deep
          && loaded->mask->inverted && loaded->mask->depth == 2 && loaded->mask->parent
          && !loaded->mask->parent->inverted && loaded->mask->parent->points[0] == v2l{-60 * deep, -60 * deep}
          && restored.canvas->masks.count == 2,
          "stroke selection mask chains must load and upgrade with the drawing");
    check(persist_path_exists(backup), "upgrade must back up the legacy file");
    milton_load(&restored, false);
    check(restored.persist->coordinate_resolution == MLT_RESOLUTION_DEEP && persist_files_equal(path, backup)
          && !persist_path_exists(TO_PATH_STR("TEST_deep_zoom_legacy.pre-deep-zoom-2.mlt")),
          "reopening an unsaved upgrade must reuse its identical backup");
    milton_save(&restored);
    check(header_version() == MLT_VERSION_WIDE_BRUSH, "upgraded drawing must save as version 14");
    milton_load(&restored, false);
    loaded = get(&restored.canvas->working_layer->strokes, 0);
    check(restored.persist->coordinate_resolution == MLT_RESOLUTION_DEEP
          && loaded->points[1].x == 500 * deep
          && restored.canvas->bookmarks.count == 1
          && restored.canvas->flight_path.count == 1
          && restored.canvas->flight_path[0].center == v2l{30 * deep, -40 * deep}
          && restored.canvas->flight_path[0].flythrough == 1
          && restored.canvas->bookmarks[0].center == v2l{30 * deep, -40 * deep}
          && loaded->mask && loaded->mask->points[0] == v2l{-50 * deep, -50 * deep}
          && loaded->mask->inverted && loaded->mask->parent
          && loaded->mask->parent->points[2] == v2l{60 * deep, 60 * deep},
          "saved deep drawing must reload without another upgrade");
    persist_remove_file(backup);

    // Geometry that cannot be multiplied stays legacy, untouched and without a backup.
    v2l distant = {INT64_MAX / deep + 1, 0};
    check(write_legacy(distant), "write out-of-range legacy drawing");
    milton_load(&restored, false);
    loaded = restored.canvas->working_layer->strokes.count
             ? get(&restored.canvas->working_layer->strokes, 0) : NULL;
    check(restored.persist->coordinate_resolution == MLT_RESOLUTION_LEGACY
          && restored.view->scale == MILTON_DEFAULT_SCALE
          && loaded && loaded->points[1].x == distant.x && loaded->points[0].x == -100
          && milton_max_scale(&restored) == VIEW_SCALE_LIMIT
          && milton_default_scale(&restored) == MILTON_DEFAULT_SCALE
          && !persist_path_exists(backup),
          "out-of-range drawing must open unchanged in legacy mode");
    milton_save(&restored);
    check(header_version() == MLT_VERSION_WIDE_BRUSH - 1, "legacy fallback must keep its legacy file format");

    persist_remove_file(path);
    persist_remove_file(backup);
    arena_free(&source.root_arena);
    arena_free(&restored.root_arena);
    fprintf(passed ? stdout : stderr, "Deep zoom defaults, upgrade backup and legacy fallback: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_five_point_strokes()
{
    bool passed = true;
    for ( i32 transform = 0; transform < 3; ++transform ) {
        CanvasView view = {};
        view.scale = transform == 0 ? 1 : 1024;
        view.angle = transform == 0 ? 0.0f : 300.0f * kPi / 180.0f;
        view.flipped = transform == 2;
        view.pan_center = {(i64)1 << 55, -((i64)1 << 55)};
        view.zoom_center = {400, 300};
        for ( i32 sample_index = 0; sample_index < 4; ++sample_index ) {
            for ( i32 guide = 0; guide < 3; ++guide ) {
                for ( i32 direction = -1; direction <= 1; direction += 2 ) {
                    Milton milton = {};
                    CanvasState canvas = {};
                    MiltonGui gui = {};
                    MiltonSettings settings = {};
                    v2l points[65] = {};
                    f32 pressures[65] = {};
                    milton.view = &view;
                    milton.canvas = &canvas;
                    milton.gui = &gui;
                    milton.settings = &settings;
                    milton.current_mode = MiltonMode::PEN;
                    milton.working_stroke.points = points;
                    milton.working_stroke.pressures = pressures;
                    gui.scale = 1.0f;
                    PerspectiveState* perspective = &canvas.perspective;
                    perspective->enabled = perspective->snap = perspective->initialized = true;
                    perspective->mode = PerspectiveMode_5_POINT;
                    perspective->snap_sample_index = sample_index;
                    perspective->points[0] = raster_to_canvas(&view, {400, 300});
                    perspective->five_point_radius = raster_to_canvas(&view, {1000, 300});
                    const v2l origin = raster_to_canvas(&view, {560, 460});
                    PerspectiveFisheyeCurve curve = {};
                    if ( guide > 0 && !perspective_fisheye_curve(
                             &view, perspective->points[0], perspective->five_point_radius,
                             origin, guide - 1, 0.0f, 0.0f, &curve) ) {
                        return false;
                    }
                    double start_parameter = 0.0;
                    double best_distance = DBL_MAX;
                    for ( i32 i = 0; guide > 0 && i <= 4096; ++i ) {
                        const double t = (double)i / 4096;
                        const v2f p = perspective_fisheye_curve_point(curve, t);
                        const double distance = magnitude(p - v2f{560, 460});
                        if ( distance < best_distance ) {
                            best_distance = distance;
                            start_parameter = t;
                        }
                    }
                    v2l expected[65] = {};
                    for ( i32 i = 0; i <= 64; ++i ) {
                        v2f p = {};
                        v2f noise_axis = {};
                        if ( guide == 0 ) {
                            p = v2f{560, 460} + v2f{1, 1} * (direction * i * 6.0f);
                            noise_axis = normalized(v2f{-1, 1});
                        } else {
                            const double end = direction > 0 ? 0.98 : 0.02;
                            const double t = start_parameter + (end - start_parameter) * i / 64;
                            p = perspective_fisheye_curve_point(curve, t);
                            noise_axis = normalized(p - curve.center);
                        }
                        expected[i] = {(i64)llround(p.x), (i64)llround(p.y)};
                        const v2f noisy = p + noise_axis * (i > 0 ? 3.0f : 0.0f);
                        MiltonInput input = {};
                        input.input_count = 1;
                        input.points[0] = i == 0 ? v2l{560, 460}
                            : v2l{(i64)llround(noisy.x), (i64)llround(noisy.y)};
                        input.pressures[0] = NO_PRESSURE_INFO;
                        milton_stroke_input(&milton, &input);
                    }
                    bool ok = gui.perspective_snap_active
                              && gui.perspective_snap_point == guide
                              && milton.working_stroke.num_points == 65;
                    for ( i32 i = 0; ok && i <= 64; ++i ) {
                        const v2l raster = canvas_to_raster(&view, points[i]);
                        const double dx = canvas_coordinate_difference(raster.x, expected[i].x);
                        const double dy = canvas_coordinate_difference(raster.y, expected[i].y);
                        ok &= dx*dx + dy*dy <= 9.0;
                    }
                    if ( !ok ) {
                        fprintf(stderr, "Five-point stroke FAILED: transform %d, sample %d, guide %d, direction %d, selected %d\n",
                                transform, sample_index, guide, direction, gui.perspective_snap_point);
                    }
                    passed &= ok;
                }
            }
        }
    }
    fprintf(passed ? stdout : stderr, "Five-point arc and center-ray stroke snapping: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_canvas_precision()
{
    v2l projected = {};
    bool perspective_ok = perspective_project_to_line({0, 0}, {10, 10}, {20, 0}, &projected)
                          && projected == v2l{10, 10};
    perspective_ok &= perspective_project_to_line({0, 0}, {10, 10}, {-10, -10}, &projected)
                       && projected == v2l{-10, -10};
    perspective_ok &= !perspective_project_to_line({5, 5}, {5, 5}, {10, 10}, &projected)
                       && projected == v2l{-10, -10};
    perspective_ok &= perspective_motion_snaps({0, 0}, {100, 100}, {110, 110}, 2.0)
                      && perspective_motion_snaps({0, 0}, {100, 100}, {90, 90}, 2.0)
                      && perspective_motion_snaps({0, 0}, {100, 100}, {92, 88}, 2.0)
                      && !perspective_motion_snaps({0, 0}, {100, 100}, {80, 120}, 2.0)
                      && !perspective_motion_snaps({0, 0}, {100, 100}, {100, 101}, 2.0);
    const v2l controls[2] = {{0, 0}, {200, 0}};
    perspective_ok &= perspective_select_snap_point(controls, 2, {100, 100}, {150, 50}, 2.0) == 1
                      && perspective_select_snap_point(controls, 2, {100, 100}, {50, 50}, 2.0) == 0
                      && perspective_select_snap_point(controls, 2, {100, 100}, {100, 110}, 2.0) == 0
                      && perspective_select_snap_point(controls, 2, {100, 100}, {102, 101}, 2.0) == 0
                      && perspective_select_snap_point(controls, 2, {100, 100}, {102, 99}, 2.0) == 1
                      && perspective_select_snap_point(controls, 2, {100, 100}, {110, 102},
                                                       2.0, 0.5f) == 0
                      && perspective_select_snap_point(controls, 2, {100, 100}, {110, 102},
                                                       2.0, 1.0f) == 1;
    CanvasView rotated = {};
    rotated.scale = 1024;
    rotated.zoom_center = {400, 300};
    rotated.angle = 300.0f * 3.14159265358979323846f / 180.0f;
    rotated.pan_center = {10000, -10000};
    v2l rotated_controls[2], rotated_origin, rotated_point;
    perspective_ok &= try_raster_to_canvas_with_scale(&rotated, {100, 100}, rotated.scale,
                                                      &rotated_controls[0])
                      && try_raster_to_canvas_with_scale(&rotated, {700, 100}, rotated.scale,
                                                         &rotated_controls[1])
                      && try_raster_to_canvas_with_scale(&rotated, {400, 350}, rotated.scale,
                                                         &rotated_origin)
                      && try_raster_to_canvas_with_scale(&rotated, {410, 352}, rotated.scale,
                                                         &rotated_point)
                      && perspective_select_snap_point(rotated_controls, 2, rotated_origin,
                                                       rotated_point, 2.0, 1.0f, &rotated) == 1;
    v2l scaled_controls[2] = {{10000, 20000}, {600000, 20000}};
    perspective_ok &= perspective_select_snap_point(scaled_controls, 2, {310000, 420000},
                                                    {315000, 400000}, 16000.0, 0.5f) >= 0;
    CanvasView fisheye_view = {};
    fisheye_view.size = sizeof(fisheye_view);
    fisheye_view.scale = 1;
    v2l horizontal_target = {}, curved_horizontal = {}, vertical_target = {};
    perspective_ok &= perspective_project_to_fisheye(&fisheye_view, {400, 300}, {500, 300}, {450, 350},
                                                     {500, 300}, 0, 0.0f, 0.0f, &horizontal_target)
                      && perspective_project_to_fisheye(&fisheye_view, {400, 300}, {500, 300},
                                                        {450, 350}, {600, 370},
                                                        0, 0.0f, 0.0f, &curved_horizontal)
                      && perspective_project_to_fisheye(&fisheye_view, {400, 300}, {500, 300},
                                                        {450, 350}, {400, 400},
                                                        1, 0.0f, 0.0f, &vertical_target)
                      && horizontal_target == v2l{500, 300}
                      && vertical_target == v2l{400, 400}
                      && curved_horizontal.y != 350;
    PerspectiveFisheyeCurve frozen_curve = {};
    v2l frozen_projection = {};
    perspective_ok &= perspective_fisheye_curve(&fisheye_view, {400, 300}, {500, 300},
                                                {450, 350}, 0, 0.0f, 0.0f, &frozen_curve)
                      && perspective_project_to_fisheye_curve(&fisheye_view, frozen_curve,
                                                              {470, 370}, 0.5, &frozen_projection)
                      && perspective_project_to_fisheye_curve(&fisheye_view, frozen_curve,
                                                              frozen_projection, 0.5,
                                                              &frozen_projection);
    PerspectiveFisheyeCurve boundary_curve = {};
    if ( perspective_fisheye_curve(&fisheye_view, {400, 300}, {500, 300},
                                   {450, 350}, 0, 0.0f, 0.0f, &boundary_curve) ) {
        for ( i32 sample = 0; sample <= 32; ++sample ) {
            const v2f p = perspective_fisheye_curve_point(boundary_curve, (double)sample / 32.0);
            perspective_ok &= magnitude(p - v2f{400, 300}) <= 100.001f;
        }
    } else {
        perspective_ok = false;
    }
    v2f vertical = {};
    v2l vertical_projected = {};
    perspective_ok &= perspective_horizon_normal(controls[0], controls[1], &vertical)
                      && perspective_motion_axis_alignment(vertical, {100, 100}, {100, 110}) > 0.99
                      && perspective_project_to_axis({100, 100}, vertical,
                                                     {103, 110}, &vertical_projected)
                      && vertical_projected == v2l{100, 110};
    v2l fixture_center = {};
    perspective_ok &= perspective_fixture_center({100, 200}, {500, 400}, &fixture_center)
                      && fixture_center == v2l{300, 300};
    {
        Milton fixture_milton = {};
        CanvasState fixture_canvas = {};
        CanvasView fixture_view = {};
        MiltonGui fixture_gui = {};
        PlatformState fixture_platform = {};
        fixture_view.scale = 1;
        fixture_gui.scale = 1.0f;
        fixture_gui.perspective_dragging = -1;
        fixture_platform.is_pointer_down = true;
        fixture_platform.pointer = {300, 300};
        fixture_canvas.perspective.enabled = true;
        fixture_canvas.perspective.initialized = true;
        fixture_canvas.perspective.mode = PerspectiveMode_3_POINT;
        fixture_canvas.perspective.points[0] = {100, 200};
        fixture_canvas.perspective.points[1] = {500, 400};
        fixture_canvas.perspective.points[2] = {300, 700};
        fixture_milton.canvas = &fixture_canvas;
        fixture_milton.view = &fixture_view;
        fixture_milton.gui = &fixture_gui;
        fixture_milton.platform = &fixture_platform;
        MiltonInput fixture_input = {};
        fixture_input.input_count = 1;
        fixture_input.ctrl_down = true;
        fixture_input.points[0] = {300, 300};
        bool fixture_changed = true;
        perspective_ok &= milton_perspective_control_input(
                              &fixture_milton, &fixture_input, &fixture_changed)
                          && fixture_gui.perspective_dragging_fixture;
        fixture_platform.pointer = {345, 270};
        fixture_input.points[0] = VEC2L(fixture_platform.pointer);
        perspective_ok &= milton_perspective_control_input(
                              &fixture_milton, &fixture_input, &fixture_changed)
                          && fixture_changed
                          && fixture_canvas.perspective.points[0] == v2l{145, 170}
                          && fixture_canvas.perspective.points[1] == v2l{545, 370}
                          && fixture_canvas.perspective.points[2] == v2l{345, 670}
                          && milton_perspective_control_hovered(
                                 &fixture_milton, {345, 270});
    }
    if ( !perspective_ok ) {
        fprintf(stderr, "Perspective line projection FAILED\n");
        return false;
    }

    CanvasView view = {};
    view.pan_center = {17823855, -41081297};
    view.zoom_center = {1132, 503};
    view.angle = 0.17288072407245636f;
    struct Case { i64 scale; v2l raster; i32 flipped; v2l canvas; };
    const Case cases[] = {
        {4, {1201, 547}, 0, {17824097, -41081076}},
        {1024, {1201, 547}, 0, {17885707, -41024758}},
        {4, {1201, 547}, 1, {17823553, -41081171}},
        {4, {500, 1300}, 0, {17820816, -41078591}},
    };
    bool passed = true;
    for ( const Case& c : cases ) {
        view.scale = c.scale;
        view.flipped = c.flipped;
        v2l p = raster_to_canvas(&view, c.raster);
        if ( p.x != c.canvas.x || p.y != c.canvas.y ) {
            fprintf(stderr, "Canvas transform precision FAILED: got (%lld, %lld), expected (%lld, %lld)\n",
                    (long long)p.x, (long long)p.y, (long long)c.canvas.x, (long long)c.canvas.y);
            passed = false;
        }
        v2l checked = {};
        if ( !try_raster_to_canvas_with_scale(&view, c.raster, c.scale, &checked)
             || checked != c.canvas ) {
            fprintf(stderr, "Checked raster-to-canvas transform disagrees with existing behavior\n");
            passed = false;
        }
        v2l reverse = {};
        if ( !try_canvas_to_raster_with_scale(&view, c.canvas, c.scale, &reverse)
             || reverse != canvas_to_raster_with_scale(&view, c.canvas, c.scale) ) {
            fprintf(stderr, "Checked canvas-to-raster transform disagrees with existing behavior\n");
            passed = false;
        }
    }
    view.pan_center = {INT64_MAX - 8, INT64_MIN + 8};
    view.zoom_center = {};
    view.angle = 0;
    view.flipped = 0;
    v2l checked = {};
    if ( !try_raster_to_canvas_with_scale(&view, {2, -2}, 4, &checked)
         || checked.x != INT64_MAX || checked.y != INT64_MIN ) {
        fprintf(stderr, "Checked raster transform failed at representable signed limits\n");
        passed = false;
    }
    checked = {123, 456};
    bool rejected = !try_raster_to_canvas_with_scale(&view, {3, 0}, 4, &checked)
                    && checked == v2l{123, 456};
    rejected &= !try_raster_to_canvas_with_scale(&view, {0, -3}, 4, &checked)
                && checked == v2l{123, 456};
    rejected &= !try_raster_to_canvas_with_scale(&view, {0, 0}, 0, &checked);
    rejected &= !try_raster_to_canvas_with_scale(&view, {INT64_MIN, 0}, 4, &checked);
    rejected &= !try_canvas_to_raster_with_scale(&view, {INT64_MIN, 0}, 4, &checked)
                && checked == v2l{123, 456};
    rejected &= !try_canvas_to_raster_with_scale(&view, view.pan_center, 0, &checked)
                && checked == v2l{123, 456};
    view.angle = NAN;
    rejected &= !try_raster_to_canvas_with_scale(&view, {0, 0}, 4, &checked);
    rejected &= !try_canvas_to_raster_with_scale(&view, view.pan_center, 4, &checked)
                && checked == v2l{123, 456};
    if ( !rejected ) {
        fprintf(stderr, "Checked raster transform failed to reject invalid coordinates atomically\n");
        passed = false;
    }
    view.pan_center = {INT64_MAX - 4, INT64_MIN + 4};
    view.scale = 4;
    view.angle = 0;
    view.zoom_center = {INT32_MAX, INT32_MIN};
    checked = {123, 456};
    bool inverse_ok = try_canvas_to_raster_with_scale(&view, view.pan_center, 4, &checked)
                      && checked == v2l{INT32_MAX, INT32_MIN};
    inverse_ok &= try_canvas_to_raster_with_scale(&view, {INT64_MAX, INT64_MIN}, 4, &checked)
                  && checked == v2l{(i64)INT32_MAX + 1, (i64)INT32_MIN - 1};
    if ( !inverse_ok ) {
        fprintf(stderr, "Checked canvas-to-raster signed boundaries FAILED\n");
        passed = false;
    }
    view.zoom_center = {};
    checked = {};
    bool smooth_ok = try_raster_to_canvas_f(&view, {1.0f, -1.0f}, &checked)
                     && checked.x == INT64_MAX && checked.y == INT64_MIN;
    smooth_ok &= try_raster_to_canvas_f(&view, {-0.375f, 0}, &checked)
                 && checked.x == INT64_MAX - 5 && checked.y == INT64_MIN + 4;
    checked = {123, 456};
    smooth_ok &= !try_raster_to_canvas_f(&view, {2.0f, 0}, &checked) && checked == v2l{123, 456};
    smooth_ok &= !try_raster_to_canvas_f(&view, {0, NAN}, &checked) && checked == v2l{123, 456};
    if ( !smooth_ok ) {
        fprintf(stderr, "Checked smoothed raster transform FAILED\n");
        passed = false;
    }
    view.pan_center = {};
    view.zoom_center = {1132, 503};
    view.angle = 0.17288072407245636f;
    view.flipped = 1;
    v2l local = {}, rebased = {};
    bool rebased_ok = try_raster_to_canvas_with_scale(&view, {1201, 547}, 16777216, &local);
    view.pan_center = {(i64)1 << 61, -((i64)1 << 61)};
    rebased_ok &= try_raster_to_canvas_with_scale(&view, {1201, 547}, 16777216, &rebased)
                  && rebased.x == view.pan_center.x + local.x
                  && rebased.y == view.pan_center.y + local.y;
    if ( !rebased_ok ) {
        fprintf(stderr, "Checked raster transform lost local precision at large positions\n");
        passed = false;
    }
    Rect checked_bounds = {};
    Rect ordinary_bounds = raster_to_canvas_bounding_rect(&view, 100, 200, 300, 400, 16777216);
    bool bounds_ok = try_raster_to_canvas_bounding_rect(&view, 100, 200, 300, 400, 16777216, &checked_bounds)
                     && checked_bounds.left == ordinary_bounds.left && checked_bounds.right == ordinary_bounds.right
                     && checked_bounds.top == ordinary_bounds.top && checked_bounds.bottom == ordinary_bounds.bottom;
    view.pan_center = {INT64_MAX - 8, INT64_MIN + 8};
    view.zoom_center = {};
    view.angle = 0;
    view.flipped = 0;
    bounds_ok &= try_raster_to_canvas_bounding_rect(&view, 0, 0, 2, 2, 4, &checked_bounds)
                 && checked_bounds.left == INT64_MAX - 8 && checked_bounds.right == INT64_MAX
                 && checked_bounds.top == INT64_MIN + 8 && checked_bounds.bottom == INT64_MIN + 16;
    Rect before = checked_bounds;
    bounds_ok &= !try_raster_to_canvas_bounding_rect(&view, 0, 0, 3, 2, 4, &checked_bounds)
                 && checked_bounds.left == before.left && checked_bounds.right == before.right
                 && checked_bounds.top == before.top && checked_bounds.bottom == before.bottom;
    view.pan_center = {};
    bounds_ok &= try_raster_to_canvas_bounding_rect(&view, INT32_MAX, 0, INT32_MAX, 1, 1, &checked_bounds)
                 && checked_bounds.left == INT32_MAX && checked_bounds.right == (i64)INT32_MAX * 2;
    if ( !bounds_ok ) {
        fprintf(stderr, "Checked raster bounds FAILED\n");
        passed = false;
    }
    view.pan_center = {(i64)1 << 61, -((i64)1 << 61)};
    view.zoom_center = {100, 100};
    view.angle = 0.31f;
    view.flipped = true;
    view.scale = 4;
    Rect canvas_bounds = {};
    canvas_bounds.top_left = {view.pan_center.x - 100, view.pan_center.y - 100};
    canvas_bounds.bot_right = {view.pan_center.x + 100, view.pan_center.y + 100};
    Rect expected_raster_bounds = canvas_to_raster_bounding_rect(&view, canvas_bounds);
    Rect raster_bounds = {};
    bool inverse_bounds_ok = try_canvas_to_raster_bounding_rect(&view, canvas_bounds, &raster_bounds)
                             && raster_bounds.left == expected_raster_bounds.left
                             && raster_bounds.top == expected_raster_bounds.top
                             && raster_bounds.right == expected_raster_bounds.right
                             && raster_bounds.bottom == expected_raster_bounds.bottom;
    before = raster_bounds;
    canvas_bounds.left = INT64_MIN;
    inverse_bounds_ok &= !try_canvas_to_raster_bounding_rect(&view, canvas_bounds, &raster_bounds)
                         && raster_bounds.left == before.left && raster_bounds.top == before.top
                         && raster_bounds.right == before.right && raster_bounds.bottom == before.bottom;
    if ( !inverse_bounds_ok ) {
        fprintf(stderr, "Checked canvas-to-raster bounds FAILED\n");
        passed = false;
    }
    Rect screen = {};
    screen.top_left = {INT64_MAX - 1000, INT64_MIN + 100};
    screen.bot_right = {INT64_MAX - 900, INT64_MIN + 200};
    Rect nearby = {};
    nearby.top_left = {INT64_MAX - 899, INT64_MIN + 100};
    nearby.bot_right = {INT64_MAX - 800, INT64_MIN + 200};
    Rect distant_bounds = {};
    distant_bounds.top_left = {INT64_MIN, INT64_MIN + 100};
    distant_bounds.bot_right = {INT64_MIN + 100, INT64_MIN + 200};
    if ( gpu_stroke_far_from_view(nearby, screen) || !gpu_stroke_far_from_view(distant_bounds, screen) ) {
        fprintf(stderr, "Stroke cache distance at signed boundaries FAILED\n");
        passed = false;
    }
    const f32 indicator_angles[] = {0.0f, 0.31f, -1.2f, 3.14159265f};
    for ( int flipped = 0; flipped < 2; ++flipped ) {
        for ( f32 angle : indicator_angles ) {
            view.pan_center = {};
            view.angle = angle;
            view.flipped = flipped;
            v2l center = raster_to_canvas(&view, {100, 100});
            v2l old_up = canvas_to_raster(&view, {center.x, center.y - 1000 * view.scale});
            double old_x = (double)old_up.x - 100, old_y = (double)old_up.y - 100;
            double length = sqrt(old_x * old_x + old_y * old_y);
            v2f direction = {};
            bool direction_ok = gui_canvas_up_direction(&view, &direction)
                                && fabs(direction.x - old_x / length) < 0.002
                                && fabs(direction.y - old_y / length) < 0.002;
            view.pan_center = {INT64_MAX, INT64_MIN};
            v2f boundary = {};
            direction_ok &= gui_canvas_up_direction(&view, &boundary)
                            && boundary.x == direction.x && boundary.y == direction.y;
            if ( !direction_ok ) {
                fprintf(stderr, "Rotation indicator direction FAILED for angle %.2f and flip %d\n",
                        angle, flipped);
                passed = false;
            }
        }
    }
    view.angle = NAN;
    v2f unchanged_direction = {1, 2};
    if ( gui_canvas_up_direction(&view, &unchanged_direction)
         || unchanged_direction.x != 1 || unchanged_direction.y != 2 ) {
        fprintf(stderr, "Rotation indicator accepted an invalid angle\n");
        passed = false;
    }
    i64 sum = 123;
    bool addition_ok = canvas_add_integral_offset(INT64_MIN, 9223372036854775808.0, &sum) && sum == 0;
    addition_ok &= canvas_add_integral_offset(INT64_MAX, -9223372036854775808.0, &sum) && sum == -1;
    addition_ok &= canvas_add_integral_offset(INT64_MIN, 18446744073709549568.0, &sum)
                   && sum == INT64_MAX - 2047;
    sum = 123;
    addition_ok &= !canvas_add_integral_offset(INT64_MAX, 1.0, &sum) && sum == 123;
    addition_ok &= !canvas_add_integral_offset(INT64_MIN, -1.0, &sum) && sum == 123;
    addition_ok &= !canvas_add_integral_offset(0, 0.5, &sum) && sum == 123;
    addition_ok &= !canvas_add_integral_offset(0, 18446744073709551616.0, &sum) && sum == 123;
    addition_ok &= !canvas_add_integral_offset(0, NAN, &sum) && sum == 123;
    if ( !addition_ok ) {
        fprintf(stderr, "Checked canvas offset addition FAILED\n");
        passed = false;
    }
    view.pan_center = {};
    view.zoom_center = {};
    view.angle = 0;
    view.flipped = 0;
    view.scale = 4;
    v2l raster = canvas_to_raster(&view, {16777219, 0});
    if ( raster.x != 4194304 || raster.y != 0 ) {
        fprintf(stderr, "Canvas-to-raster precision FAILED: got (%lld, %lld)\n",
                (long long)raster.x, (long long)raster.y);
        passed = false;
    }
    view.pan_center = {(i64)1 << 60, -((i64)1 << 60)};
    raster = canvas_to_raster(&view, {view.pan_center.x + 7, view.pan_center.y - 7});
    if ( raster.x != 1 || raster.y != -1 ) {
        fprintf(stderr, "Nearby 64-bit canvas coordinate precision FAILED\n");
        passed = false;
    }
    view.pan_center = {INT64_MAX - 100, INT64_MIN + 100};
    view.scale = 65536;
    raster = canvas_to_raster(&view, {INT64_MIN + 100, INT64_MAX - 100});
    if ( raster.x > -281474976710655LL || raster.x < -281474976710656LL
         || raster.y < 281474976710655LL || raster.y > 281474976710656LL ) {
        fprintf(stderr, "Opposite-end canvas coordinate difference FAILED: (%lld, %lld)\n",
                (long long)raster.x, (long long)raster.y);
        passed = false;
    }
    Rect bounds = {};
    bounds.left = INT64_MIN + 4;
    bounds.top = INT64_MIN + 7;
    bounds.right = INT64_MAX - 4;
    bounds.bottom = INT64_MAX - 7;
    Rect expanded = rect_enlarge(bounds, 5);
    if ( expanded.left != INT64_MIN || expanded.top != INT64_MIN + 2
         || expanded.right != INT64_MAX || expanded.bottom != INT64_MAX - 2 ) {
        fprintf(stderr, "64-bit stroke bounds saturation FAILED\n");
        passed = false;
    }
    fprintf(passed ? stdout : stderr, "Rotated canvas transform precision: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_optimize()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int size = 320;
    SDL_Window* window = SDL_CreateWindow("Optimize test", 0, 0, size, size, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize optimize test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    Milton milton = {};
    milton_init(&milton, size, size, 1, NULL, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    CanvasView* view = milton.view;
    RenderBackend* renderer = milton.renderer;
    bool passed = gpu_init(renderer, view, &milton.gui->picker);
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Optimize FAILED: %s\n", message); passed = false; }
    };
    auto setup_view = [&]() {
        // Fixtures are sized for the legacy zoom-out limit; the proofs scale with the document resolution.
        milton.persist->coordinate_resolution = MLT_RESOLUTION_LEGACY;
        view->screen_size = {size, size};
        view->zoom_center = {0, 0};
        view->pan_center = {0, 0};
        view->scale = 16001;
        view->angle = 0;
        view->flipped = 0;
        gpu_resize(renderer, view);
        gpu_update_canvas(renderer, milton.canvas, view);
        glViewport(0, 0, size, size);
    };
    setup_view();
    auto reset_canvas = [&]() {
        milton_reset_canvas_and_set_default(&milton);
        setup_view();
    };
    auto add = [&](Layer* layer, u32 flags, v3f color, float alpha, int radius,
                   v2l a, v2l b, bool tilted = false) {
        Stroke s = {};
        s.id = milton.canvas->stroke_id_count++;
        s.layer_id = layer->id;
        s.flags = flags;
        s.brush = default_brush();
        s.brush.radius = radius * view->scale;
        s.brush.pressure_size = 0;
        s.brush.alpha = alpha;
        s.brush.color = to_premultiplied(color, alpha);
        s.num_points = 2;
        s.points = arena_alloc_array(&milton.canvas->arena, 2, v2l);
        s.pressures = arena_alloc_array(&milton.canvas->arena, 2, f32);
        s.points[0] = raster_to_canvas(view, a);
        s.points[1] = raster_to_canvas(view, b);
        s.pressures[0] = 0.25f; s.pressures[1] = 0.75f;
        if ( tilted ) {
            s.brush.shape = BrushShape_RECTANGLE;
            s.brush.shape_aspect = 0.4f;
            s.angles = arena_alloc_array(&milton.canvas->arena, 2, f32);
            s.angles[0] = 0; s.angles[1] = 1;
        }
        s.bounding_rect = bounding_box_for_stroke(&s);
        layer::layer_push_stroke(layer, s);
    };
    auto render = [&]() {
        gpu_update_canvas(renderer, milton.canvas, view);
        gpu_clip_strokes_and_update(&milton.root_arena, renderer, view, view->scale, milton.canvas->root_layer,
                                    &milton.working_stroke, 0, 0, size, size, ClipFlags_JUST_CLIP);
        renderer->replay_valid = false;
        gpu_render_canvas(renderer, 0, 0, size, size, 0.0f);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, renderer->canvas_texture, 0);
    };
    auto pixel = [&](int x, int y, u8* out) {
        glReadPixels(x, size - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, out);
    };
    auto begin = [&](int scope) {
        optimize_request(&milton);
        g_opt.scope = scope;
        g_opt.min_pct = 5;
        g_opt.phase = 2;
        g_opt.stage = 0;
    };
    auto finish = [&]() {
        int steps = 0;
        while ( g_opt.phase == 2 && steps++ < 10000 ) { opt_step(&milton); }
        check(g_opt.phase == 3, "optimization completes");
    };

    Layer* large_layer = milton.canvas->working_layer;
    view->scale = 256;
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {32768, 0};
    add(large_layer, 0, {1, 0, 0}, 1, 1, {0, 0}, {1, 0});
    Stroke* large = get(&large_layer->strokes, 0);
    large->brush.radius = 32768;
    large->points[0] = {0, 0};
    large->points[1] = {65536, 0};
    large->bounding_rect = bounding_box_for_stroke(large);
    render();
    u8 large_pixel[4] = {};
    pixel(size / 2, size / 2, large_pixel);
    check(large_pixel[0] > 240 && large_pixel[3] > 240,
          "large visible strokes are not culled by bounding-box area overflow");
    reset_canvas();

    view->scale = 256;
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {0, 0};
    add(milton.canvas->working_layer, 0, {1, 0, 0}, 1, 4, {10, size / 2}, {size - 10, size / 2});
    add(milton.canvas->working_layer, 0, {1, 0, 0}, 1, 4, {size * 3 / 4, size / 4}, {size - 10, size / 4});
    v2l mask_corners[] = {raster_to_canvas(view, {0, size / 2 - 20}), raster_to_canvas(view, {size / 2, size / 2 - 20}),
                          raster_to_canvas(view, {size / 2, size / 2 + 20}), raster_to_canvas(view, {0, size / 2 + 20})};
    StrokeMask* clip = stroke_mask_create(mask_corners, 4);
    push(&milton.canvas->masks, clip);
    get(&milton.canvas->working_layer->strokes, 0)->mask = clip;
    get(&milton.canvas->working_layer->strokes, 1)->mask = clip;
    render();
    u8 masked_in[4] = {}, masked_out[4] = {}, masked_away[4] = {};
    pixel(size / 4, size / 2, masked_in);
    pixel(size * 3 / 4, size / 2, masked_out);
    pixel(size * 7 / 8, size / 4, masked_away);
    check(masked_in[0] > 240 && masked_in[3] > 240 && masked_out[3] == 0 && masked_away[3] == 0,
          "selection masks clip strokes at their edge and hide strokes drawn outside them");
    // Inverted and nested clips, as produced when slicing at a selection edge.
    v2l band_corners[] = {raster_to_canvas(view, {size * 3 / 16, 0}), raster_to_canvas(view, {size * 5 / 16, 0}),
                          raster_to_canvas(view, {size * 5 / 16, size}), raster_to_canvas(view, {size * 3 / 16, size})};
    StrokeMask* band = stroke_mask_create(band_corners, 4);
    push(&milton.canvas->masks, band);
    StrokeMask* outside_band = stroke_mask_chain(band, true, NULL);
    push(&milton.canvas->masks, outside_band);
    StrokeMask* chains[3] = {stroke_mask_chain(clip, true, NULL), stroke_mask_chain(clip, false, band),
                             stroke_mask_chain(clip, false, outside_band)};
    // Expected visibility at x = size/16 (in clip, off band), size/4 (in clip and band), 3/4 (off clip).
    const b32 expected[3][3] = {{false, false, true}, {false, true, false}, {true, false, false}};
    const int sample_x[3] = {size / 16, size / 4, size * 3 / 4};
    for ( int c = 0; c < 3; ++c ) {
        push(&milton.canvas->masks, chains[c]);
        Stroke* line = get(&milton.canvas->working_layer->strokes, 0);
        line->mask = chains[c];
        gpu_free_strokes(line, 1, renderer);
        render();
        for ( int p = 0; p < 3; ++p ) {
            u8 sample[4] = {};
            pixel(sample_x[p], size / 2, sample);
            check(expected[c][p] ? (sample[0] > 240 && sample[3] > 240) : sample[3] == 0,
                  "inverted and chained selection masks clip strokes to the intersection of their levels");
        }
    }
    reset_canvas();

    view->scale = 65536;
    view->zoom_center = {size / 2, size / 2};
    add(milton.canvas->working_layer, 0, {1, 0, 0}, 1, 1, {size / 2 - 1, size / 2}, {size / 2 + 1, size / 2});
    Stroke* wide = get(&milton.canvas->working_layer->strokes, 0);
    wide->brush.radius = (i64)INT32_MAX + 65537;
    wide->bounding_rect = bounding_box_for_stroke(wide);
    for ( int shape = BrushShape_ROUND; shape <= BrushShape_RECTANGLE; ++shape ) {
        for ( int soft = 0; soft <= 1; ++soft ) {
            wide->brush.shape = shape;
            wide->flags = soft ? StrokeFlag_DISTANCE_TO_OPACITY : 0;
            gpu_free_strokes(wide, 1, renderer);
            render();
            u8 result[4] = {};
            pixel(size / 2, size / 2, result);
            check(result[0] > 240 && result[3] > 240,
                  "64-bit brush radii render without signed 32-bit truncation");
        }
    }
    wide->points[1] = wide->points[0];
    wide->brush.shape = BrushShape_RECTANGLE;
    wide->flags = 0;
    wide->bounding_rect = bounding_box_for_stroke(wide);
    gpu_free_strokes(wide, 1, renderer);
    render();
    u8 wide_dot[4] = {};
    pixel(size / 2, size / 2, wide_dot);
    check(wide_dot[0] > 240 && wide_dot[3] > 240, "wide single-point rectangle renders");
    add(milton.canvas->working_layer, StrokeFlag_ERASER, {0, 0, 0}, 1, 1,
        {size / 2 - 1, size / 2}, {size / 2 + 1, size / 2});
    Stroke* wide_eraser = get(&milton.canvas->working_layer->strokes, 1);
    wide_eraser->brush.radius = wide->brush.radius;
    wide_eraser->bounding_rect = bounding_box_for_stroke(wide_eraser);
    render();
    u8 erased[4] = {};
    pixel(size / 2, size / 2, erased);
    check(erased[3] == 0, "64-bit eraser radii remove paint");
    reset_canvas();

    u8* radius_reference = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Wide radius reference");
    u8* radius_result = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Wide radius result");
    auto render_radius_edge = [&](i64 scale, u8* image) {
        reset_canvas();
        view->scale = scale;
        view->zoom_center = {size / 2, size / 2};
        view->pan_center = {32689 * scale, 0};
        Stroke s = {};
        s.id = milton.canvas->stroke_id_count++;
        s.layer_id = milton.canvas->working_layer->id;
        s.brush = default_brush();
        s.brush.radius = 32769 * scale;
        s.brush.pressure_size = 0;
        s.brush.color = {1, 0, 0, 1};
        s.num_points = 2;
        s.points = arena_alloc_array(&milton.canvas->arena, 2, v2l);
        s.pressures = arena_alloc_array(&milton.canvas->arena, 2, f32);
        s.points[0] = {-scale, 0};
        s.points[1] = {scale, 0};
        s.pressures[0] = s.pressures[1] = 1;
        s.bounding_rect = bounding_box_for_stroke(&s);
        layer::layer_push_stroke(milton.canvas->working_layer, s);
        render();
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, image);
    };
    render_radius_edge(32768, radius_reference);
    render_radius_edge(65536, radius_result);
    check(radius_reference[((size_t)(size / 2) * size + size / 2) * 4 + 3] > 240
          && radius_reference[((size_t)(size / 2) * size + size - 1) * 4 + 3] == 0,
          "wide radius edge reference contains paint and empty space");
    int radius_worst = 0;
    for ( size_t i = 0; i < (size_t)size * size * 4; ++i ) {
        radius_worst = max(radius_worst, abs((int)radius_reference[i] - (int)radius_result[i]));
    }
    if ( radius_worst > 2 ) { fprintf(stderr, "Wide radius edge worst difference: %d LSB\n", radius_worst); }
    check(radius_worst <= 2, "64-bit radius preserves the equivalent 32-bit brush edge");
    free(radius_reference);
    free(radius_result);
    reset_canvas();

    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    add(milton.canvas->working_layer, 0, {1, 0, 0}, 1, 1, {-96, size / 2}, {416, size / 2});
    Stroke* zoomed_stroke = get(&milton.canvas->working_layer->strokes, 0);
    render();
    view->scale = 64;
    render();
    u8* zoom_warm_image = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Cached zoom image");
    u8* zoom_cold_image = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Fresh zoom image");
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, zoom_warm_image);
    gpu_free_strokes(zoomed_stroke, 1, renderer, false);
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, zoom_cold_image);
    u8 cold_zoom[4] = {};
    pixel(size / 2, size / 2, cold_zoom);
    int zoom_worst = 0;
    for ( size_t i = 0; i < (size_t)size * size * 4; ++i ) {
        zoom_worst = max(zoom_worst, abs((int)zoom_warm_image[i] - (int)zoom_cold_image[i]));
    }
    check(cold_zoom[3] > 0, "zoomed-out thin stroke contributes antialiasing");
    check(zoom_worst <= 1, "zoomed-out cached geometry retains its antialiasing");
    free(zoom_warm_image);
    free(zoom_cold_image);
    u64 revision = get_render_element(zoomed_stroke->render_handle)->revision;
    u64 content_revision = zoomed_stroke->content_revision;
    view->scale = 65;
    render();
    u64 larger_revision = get_render_element(zoomed_stroke->render_handle)->revision;
    check(larger_revision != revision, "crossing the padding scale rebuilds geometry");
    check(zoomed_stroke->content_revision == content_revision,
          "zoom-dependent geometry rebuilding does not change stroke content");
    view->scale = 96;
    render();
    check(get_render_element(zoomed_stroke->render_handle)->revision == larger_revision,
          "zoom changes within the padding scale reuse geometry");
    view->scale = 32;
    render();
    check(get_render_element(zoomed_stroke->render_handle)->revision == larger_revision,
          "zooming in reuses sufficiently padded geometry");
    reset_canvas();

    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    Stroke distant = {};
    distant.id = milton.canvas->stroke_id_count++;
    distant.layer_id = milton.canvas->working_layer->id;
    distant.brush = default_brush();
    distant.brush.radius = 24;
    distant.brush.pressure_size = 0;
    distant.brush.color = {1, 0, 0, 1};
    distant.num_points = 4;
    distant.points = arena_alloc_array(&milton.canvas->arena, 4, v2l);
    distant.pressures = arena_alloc_array(&milton.canvas->arena, 4, f32);
    distant.points[0] = {-5000000000LL, -5000000000LL};
    distant.points[1] = {4294967296LL, 0};
    distant.points[2] = {4294967696LL, 0};
    distant.points[3] = {5000000000LL, -5000000000LL};
    for ( int i = 0; i < distant.num_points; ++i ) { distant.pressures[i] = 1; }
    distant.bounding_rect = bounding_box_for_stroke(&distant);
    layer::layer_push_stroke(milton.canvas->working_layer, distant);
    render();
    u8* phantom = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Distant stroke image");
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, phantom);
    bool phantom_visible = false;
    for ( size_t i = 3; i < (size_t)size * size * 4; i += 4 ) { phantom_visible |= phantom[i] != 0; }
    check(!phantom_visible, "distant stroke endpoints do not wrap into the visible viewport");
    free(phantom);
    reset_canvas();

    u8* origin_image = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Render origin reference");
    u8* translated_image = (u8*)mlt_calloc((size_t)size * size * 4, 1, "Render origin result");
    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    view->angle = 0.17288072407245636f;
    add(milton.canvas->working_layer, StrokeFlag_DISTANCE_TO_OPACITY, {1, 0, 0}, 1, 6, {80, 160}, {240, 160});
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, origin_image);
    check(origin_image[((size_t)(size / 2) * size + size / 2) * 4 + 3] > 100,
          "render-origin reference contains visible paint");
    reset_canvas();
    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {17823855, -41081297};
    view->angle = 0.17288072407245636f;
    add(milton.canvas->working_layer, StrokeFlag_DISTANCE_TO_OPACITY, {1, 0, 0}, 1, 6, {80, 160}, {240, 160});
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, translated_image);
    int origin_worst = 0;
    for ( size_t i = 0; i < (size_t)size * size * 4; ++i ) {
        origin_worst = max(origin_worst, abs((int)origin_image[i] - (int)translated_image[i]));
    }
    if ( origin_worst > 2 ) { fprintf(stderr, "Translated render worst difference: %d LSB\n", origin_worst); }
    check(origin_worst <= 2, "render precision is preserved away from the canvas origin");
    reset_canvas();
    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {6000000012345LL, -5000000067890LL};
    view->angle = 0.17288072407245636f;
    add(milton.canvas->working_layer, StrokeFlag_DISTANCE_TO_OPACITY, {1, 0, 0}, 1, 6, {80, 160}, {240, 160});
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, translated_image);
    origin_worst = 0;
    for ( size_t i = 0; i < (size_t)size * size * 4; ++i ) {
        origin_worst = max(origin_worst, abs((int)origin_image[i] - (int)translated_image[i]));
    }
    if ( origin_worst > 2 ) { fprintf(stderr, "Distant render worst difference: %d LSB\n", origin_worst); }
    check(origin_worst <= 2, "render origins support large 64-bit canvas positions");
    reset_canvas();
    view->scale = 4;
    view->zoom_center = {size / 2, size / 2};
    view->pan_center = {16380, 0};
    add(milton.canvas->working_layer, StrokeFlag_DISTANCE_TO_OPACITY, {1, 0, 0}, 1, 6, {80, 160}, {240, 160});
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, origin_image);
    view->pan_center.x += 8;
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, translated_image);
    origin_worst = 0;
    for ( int y = 0; y < size; ++y ) {
        for ( int x = 0; x < size - 2; ++x ) {
            for ( int c = 0; c < 4; ++c ) {
                size_t at = ((size_t)y * size + x) * 4 + c;
                origin_worst = max(origin_worst, abs((int)origin_image[at + 8] - (int)translated_image[at]));
            }
        }
    }
    if ( origin_worst > 2 ) { fprintf(stderr, "Rebased pan worst difference: %d LSB\n", origin_worst); }
    check(origin_worst <= 2, "crossing a render-origin boundary recooks cached geometry");
    free(origin_image);
    free(translated_image);
    reset_canvas();

    Layer* lower = milton.canvas->working_layer;
    add(lower, 0, {0, 0, 1}, 1, 12, {40, 100}, {280, 100});
    milton_new_layer(&milton);
    Layer* upper = milton.canvas->working_layer;
    add(upper, 0, {1, 0, 0}, 1, 12, {40, 100}, {280, 100});
    add(upper, StrokeFlag_ERASER, {}, 1, 20, {80, 100}, {240, 100});
    render();
    u8 p[4] = {};
    pixel(160, 100, p);
    if ( !(p[2] > 240 && p[0] < 15 && p[3] > 240) ) { fprintf(stderr, "Hard eraser pixel: %u %u %u %u\n", p[0], p[1], p[2], p[3]); }
    check(p[2] > 240 && p[0] < 15 && p[3] > 240, "opaque eraser reveals the lower layer on transparent output");
    Stroke* eraser = get(&upper->strokes, 1);
    gpu_free_strokes(eraser, 1, renderer);
    eraser->brush.alpha = 0.5f;
    render();
    pixel(160, 100, p);
    if ( !(p[0] >= 120 && p[0] <= 135 && p[2] >= 120 && p[2] <= 135 && p[3] > 240) ) {
        fprintf(stderr, "Partial eraser pixel: %u %u %u %u\n", p[0], p[1], p[2], p[3]);
    }
    check(p[0] >= 120 && p[0] <= 135 && p[2] >= 120 && p[2] <= 135 && p[3] > 240,
          "partial eraser composites the lower layer correctly");

    reset_canvas();
    Layer* layer = milton.canvas->working_layer;
    add(layer, 0, {1, 0, 0}, 0.02f, 4, {30, 45}, {90, 45});
    add(layer, 0, {1, 0, 0}, 1, 4, {40, 90}, {120, 90});
    add(layer, StrokeFlag_ERASER, {}, 1, 20, {30, 90}, {130, 90});
    add(layer, 0, {1, 0, 0}, 0.02f, 4, {30, 200}, {290, 200}, true);
    add(layer, 0, {0, 1, 0}, 1, 4, {180, 200}, {290, 200});
    add(layer, 0, {1, 0, 0}, 1, 4, {40, 260}, {120, 260});
    add(layer, 0, {0, 0, 1}, 1, 20, {30, 260}, {130, 260});
    const size_t image_bytes = (size_t)size * size * 4;
    u8* before = (u8*)mlt_calloc(image_bytes, 1, "Optimize test image");
    u8* after = (u8*)mlt_calloc(image_bytes, 1, "Optimize test image");
    u8* zoomed = (u8*)mlt_calloc(image_bytes * 2, 1, "Optimize zoomed test images");
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, before);
    for ( int z = 0; z < 2; ++z ) {
        view->scale = z == 0 ? 32002 : 65536;
        render();
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, zoomed + z * image_bytes);
    }
    view->scale = 16001;
    render();
    push(&milton.canvas->history, HistoryElement{});
    begin(OptScope_LAYER);
    opt_step(&milton);
    opt_step(&milton);
    check(layer->strokes.count == 7 && milton.canvas->history.count == 1, "staging does not change canvas or history");
    opt_free(&g_opt);
    check(layer->strokes.count == 7 && !(milton.flags & MiltonStateFlags_AUTOSAVE_BLOCKED), "cancellation leaves canvas unchanged");
    i32 next_id = milton.canvas->stroke_id_count;
    milton.canvas->stroke_id_count = INT_MAX;
    begin(OptScope_LAYER);
    finish();
    check(g_opt.too_many_strokes && layer->strokes.count == 7 && milton.canvas->history.count == 1
          && !(milton.flags & MiltonStateFlags_AUTOSAVE_BLOCKED), "identifier overflow rejects the complete operation");
    opt_free(&g_opt);
    milton.canvas->stroke_id_count = next_id;
    begin(OptScope_LAYER);
    finish();
    check(g_opt.removed_strokes == 3 && g_opt.removed_erasers == 1 && g_opt.cut_strokes == 1,
          "removes faint, erased and covered paint, prunes eraser, and trims partially obscured paint");
    check(layer->strokes.count == 3 && milton.canvas->history.count == 0
          && (milton.flags & MiltonStateFlags_AUTOSAVE_BLOCKED), "apply clears history and pauses autosave");
    Stroke* piece = get(&layer->strokes, 0);
    check(piece->angles && piece->num_points >= 2 && piece->pressures[0] > 0.25f && piece->angles[0] > 0.0f
          && piece->pressures[piece->num_points - 1] == 0.75f && fabsf(piece->angles[piece->num_points - 1] - 1.0f) < 0.001f,
          "trimmed vector piece preserves interpolated pressure and tilt");
    opt_free(&g_opt);
    render();
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, after);
    int worst = 0;
    for ( size_t i = 0; i < image_bytes; ++i ) { worst = max(worst, abs((int)before[i] - (int)after[i])); }
    check(worst <= 13, "transparent image changes by no more than the chosen 5% threshold");
    for ( int z = 0; z < 2; ++z ) {
        view->scale = z == 0 ? 32002 : 65536;
        render();
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, before);
        int zoom_worst = 0;
        for ( size_t i = 0; i < image_bytes; ++i ) { zoom_worst = max(zoom_worst, abs((int)zoomed[z * image_bytes + i] - (int)before[i])); }
        fprintf(stdout, "Optimizer zoom scale %lld: worst difference %d LSB\n", (long long)view->scale, zoom_worst);
        check(zoom_worst <= 13, "optimized canvas remains within threshold when zoomed out");
    }
    view->scale = 16001;
    render();
    free(zoomed);
#if defined(_WIN32)
    PATH_CHAR temp_dir[MAX_PATH] = {}, temp_file[MAX_PATH] = {};
    bool have_temp = GetTempPathW(MAX_PATH, temp_dir) > 0 && GetTempFileNameW(temp_dir, L"mlo", 0, temp_file) != 0;
    check(have_temp, "create a unique temporary file for save/load");
    if ( have_temp ) {
        PATH_CHAR* saved_path = milton.persist->mlt_file_path;
        milton.persist->mlt_file_path = temp_file;
        bool saved = milton_save(&milton) > 0 && !(milton.flags & MiltonStateFlags_LAST_SAVE_FAILED);
        check(saved, "save optimized strokes");
        if ( saved ) {
            milton_load(&milton, false, false);
            layer = milton.canvas->working_layer;
            Stroke* loaded = layer->strokes.count ? get(&layer->strokes, 0) : NULL;
            check(loaded && loaded->angles && loaded->num_points >= 2 && loaded->pressures[0] > 0.25f
                  && loaded->angles[0] > 0.0f, "reload trimmed pressure and tilt samples");
            render();
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, before);
            check(memcmp(before, after, image_bytes) == 0, "save/load preserves optimized pixels");
        }
        milton.persist->mlt_file_path = saved_path;
        check(DeleteFileW(temp_file) != 0, "remove temporary save/load fixture");
    }
#endif
    free(before);
    free(after);
    pixel(50, 45, p);
    check(p[3] == 0, "faint region removed from transparent output");
    pixel(250, 200, p);
    if ( !(p[1] > 240 && p[3] > 240) ) { fprintf(stderr, "Overlapping paint pixel: %u %u %u %u\n", p[0], p[1], p[2], p[3]); }
    check(p[1] > 240 && p[3] > 240, "visible overlapping paint remains");

    reset_canvas();
    layer = milton.canvas->working_layer;
    add(layer, 0, {1, 0, 0}, 0.2f, 4, {40, 100}, {120, 100});
    add(layer, StrokeFlag_ERASER, {}, 0.8f, 20, {30, 100}, {130, 100});
    add(layer, StrokeFlag_ERASER, {}, 0.8f, 20, {30, 100}, {130, 100});
    begin(OptScope_LAYER);
    finish();
    check(layer->strokes.count == 0 && g_opt.removed_strokes == 1 && g_opt.removed_erasers == 2,
          "repeated soft erasers can reduce opacity below the threshold");
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    add(layer, 0, {1, 0, 0}, 0.0f, 4, {40, 100}, {120, 100});
    add(layer, 0, {1, 0, 0}, 0.01f, 4, {40, 220}, {120, 220});
    begin(OptScope_LAYER);
    g_opt.min_pct = 0.0f;
    finish();
    check(layer->strokes.count == 1 && get(&layer->strokes, 0)->brush.color.a > 0.0f,
          "zero threshold removes only proved-invisible paint");
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    view->scale = 1024;
    add(layer, 0, {1, 0, 0}, 1, 4, {30, 55}, {130, 55});
    add(layer, StrokeFlag_ERASER, {}, 1, 20, {30, 55}, {130, 55});
    view->scale = 65536;
    render();
    u8 coarse_before[4] = {};
    pixel(0, 0, coarse_before);
    check(coarse_before[3] > 13, "zoomed-out fixture actually exposes erased paint");
    view->scale = 1024;
    begin(OptScope_LAYER);
    finish();
    opt_free(&g_opt);
    view->scale = 65536;
    render();
    u8 coarse_after[4] = {};
    pixel(0, 0, coarse_after);
    check(abs((int)coarse_before[3] - (int)coarse_after[3]) <= 13,
          "an apparently erased stroke that reappears when zoomed out is retained");
    view->scale = 1024;

    reset_canvas();
    layer = milton.canvas->working_layer;
    add(layer, 0, {1, 0, 0}, 0.02f, 4, {20, 150}, {300, 150}, true);
    add(layer, 0, {0, 1, 0}, 1, 4, {20, 150}, {95, 150});
    add(layer, 0, {0, 1, 0}, 1, 4, {225, 150}, {300, 150});
    begin(OptScope_LAYER);
    finish();
    check(g_opt.cut_strokes == 1 && layer->strokes.count == 4, "a faint middle section splits a vector stroke");
    if ( layer->strokes.count == 4 ) {
        Stroke* left = get(&layer->strokes, 0);
        Stroke* right = get(&layer->strokes, 1);
        check(left->angles && right->angles && left->pressures[left->num_points - 1] < right->pressures[0]
              && left->angles[left->num_points - 1] < right->angles[0], "both surviving pieces retain tilt and pressure");
    }
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    layer->alpha = 0.5f;
    add(layer, 0, {1, 0, 0}, 0.08f, 5, {40, 100}, {280, 100});
    begin(OptScope_LAYER);
    g_opt.min_pct = 1.0f;
    finish();
    check(layer->strokes.count == 1, "content above a lower threshold is retained");
    opt_free(&g_opt);
    begin(OptScope_LAYER);
    finish();
    check(layer->strokes.count == 0, "layer opacity participates in the selected-layer threshold");
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    view->angle = 0.55f;
    view->flipped = 1;
    add(layer, 0, {1, 0, 0}, 0.02f, 4, {-100, 100}, {200, 100});
    begin(OptScope_VIEW);
    finish();
    check(g_opt.cut_strokes == 1 && layer->strokes.count == 1
          && canvas_to_raster(view, get(&layer->strokes, 0)->points[0]).x < 0,
          "rotated and flipped view scope retains offscreen parts of a faint stroke");
    opt_free(&g_opt);

    reset_canvas();
    lower = milton.canvas->working_layer;
    add(lower, 0, {1, 0, 0}, 0.03f, 8, {40, 100}, {280, 100});
    add(lower, 0, {1, 0, 0}, 0.02f, 4, {40, 180}, {280, 180});
    milton_new_layer(&milton);
    upper = milton.canvas->working_layer;
    add(upper, 0, {0, 0, 1}, 0.03f, 8, {40, 100}, {280, 100});
    begin(OptScope_CANVAS);
    finish();
    check(lower->strokes.count == 1 && upper->strokes.count == 1,
          "canvas scope retains overlapping faint layers whose combined opacity exceeds the threshold");
    opt_free(&g_opt);

    reset_canvas();
    lower = milton.canvas->working_layer;
    add(lower, 0, {1, 0, 0}, 0.01f, 5, {40, 100}, {280, 100});
    lower->flags &= ~LayerFlags_VISIBLE;
    milton_new_layer(&milton);
    upper = milton.canvas->working_layer;
    add(upper, StrokeFlag_BLUR, {}, 1, 5, {40, 100}, {280, 100});
    begin(OptScope_CANVAS);
    finish();
    check(g_opt.skipped_layers == 2 && lower->strokes.count == 1 && upper->strokes.count == 1,
          "hidden layers and blur dependencies are retained");
    opt_free(&g_opt);

    reset_canvas();
    lower = milton.canvas->working_layer;
    add(lower, 0, {1, 0, 0}, 0.01f, 5, {40, 100}, {280, 100});
    milton_new_layer(&milton);
    upper = milton.canvas->working_layer;
    add(upper, StrokeFlag_ERASER, {}, 1, 10, {40, 100}, {280, 100});
    check(layer_merge_down(&milton), "create grouped layer");
    begin(OptScope_LAYER);
    finish();
    check(g_opt.skipped_layers == 1 && lower->strokes.count == 1 && lower->groups
          && g_opt.removed_erasers == 1,
          "an eraser cannot affect paint in a sibling merged group");
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    LayerGroup sibling = {}, parent = {}, child = {};
    sibling.id = 1; sibling.alpha = 1; sibling.next = &parent;
    parent.id = 2; parent.alpha = 1; parent.children = &child;
    child.id = 3; child.alpha = 1;
    layer->groups = &sibling;
    auto add_group = [&](int group, u32 flags, int y) {
        add(layer, flags, {1, 0, 0}, 1, 4, {40, y}, {280, y});
        get(&layer->strokes, layer->strokes.count - 1)->group_id = group;
    };
    add_group(1, StrokeFlag_DISTANCE_TO_OPACITY, 80);
    add_group(2, StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, 80);
    add_group(2, StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, 160);
    add_group(2, StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, 240);
    add_group(2, StrokeFlag_BLUR | StrokeFlag_DISTANCE_TO_OPACITY, 240);
    add_group(2, StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, 240);
    add_group(3, StrokeFlag_DISTANCE_TO_OPACITY, 160);
    u8* group_before = (u8*)mlt_calloc(image_bytes * 3, 1, "Optimize group reference");
    u8* group_after = (u8*)mlt_calloc(image_bytes, 1, "Optimize group result");
    for ( int z = 0; z < 3; ++z ) {
        view->scale = z == 0 ? 16001 : z == 1 ? 32002 : 65536;
        render();
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, group_before + z * image_bytes);
    }
    view->scale = 16001;
    begin(OptScope_LAYER);
    finish();
    check(g_opt.removed_erasers == 2 && layer->strokes.count == 5,
          "group erasers respect siblings, descendants and the order of blur strokes");
    opt_free(&g_opt);
    for ( int z = 0; z < 3; ++z ) {
        view->scale = z == 0 ? 16001 : z == 1 ? 32002 : 65536;
        render();
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, group_after);
        check(memcmp(group_before + z * image_bytes, group_after, image_bytes) == 0,
              "removing unused grouped erasers preserves pixels at multiple zoom levels");
    }
    free(group_before);
    free(group_after);
    view->scale = 16001;

    reset_canvas();
    layer = milton.canvas->working_layer;
    LayerGroup geometry_group = {};
    geometry_group.id = 1; geometry_group.alpha = 1;
    layer->groups = &geometry_group;
    add(layer, StrokeFlag_DISTANCE_TO_OPACITY, {1, 0, 0}, 1, 4, {30, 30}, {250, 250});
    get(&layer->strokes, 0)->group_id = 1;
    add(layer, StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, {}, 1, 4, {30, 60}, {250, 280});
    get(&layer->strokes, 1)->group_id = 1;
    begin(OptScope_LAYER);
    while ( g_opt.phase == 2 && g_opt.stage < 3 ) { opt_step(&milton); }
    check(g_opt.removed_erasers == 1 && layer->strokes.count == 2,
          "disjoint feathered paths are detected despite overlapping bounds");
    opt_free(&g_opt);
    check(layer->strokes.count == 2, "cancelling grouped eraser pruning leaves strokes intact");
    get(&layer->strokes, 0)->flags = 0;
    get(&layer->strokes, 1)->flags = StrokeFlag_ERASER;
    begin(OptScope_LAYER);
    finish();
    check(g_opt.removed_erasers == 0 && layer->strokes.count == 2,
          "hard strokes retain the maximum-zoom antialiasing margin");
    opt_free(&g_opt);

    reset_canvas();
    layer = milton.canvas->working_layer;
    LayerGroup effect_parent = {}, effect_child = {};
    LayerEffect effect = {};
    effect_parent.id = 1; effect_parent.alpha = 1; effect_parent.children = &effect_child;
    effect_child.id = 2; effect_child.alpha = 1; effect_child.effects = &effect;
    layer->groups = &effect_parent;
    add_group(2, 0, 80);
    add_group(1, StrokeFlag_ERASER, 240);
    begin(OptScope_LAYER);
    finish();
    check(g_opt.removed_erasers == 0 && layer->strokes.count == 2,
          "descendant effects prevent unsafe eraser pruning");
    opt_free(&g_opt);
    layer->groups = NULL;

    fprintf(passed ? stdout : stderr, "Optimizer scopes, conservative trimming, cancellation and eraser compositing: %s\n", passed ? "passed" : "FAILED");
    gpu_free_strokes(renderer, milton.canvas);
    gpu_release_data(renderer);
    arena_free(&milton.root_arena);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}

extern "C" int
main(int argc, char** argv)
{
    if ( argc == 2 && strcmp(argv[1], "--long-segment-precision") == 0 ) {
        return test_long_segment_precision() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--long-segment-tools") == 0 ) {
        return test_long_segment_tools() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--large-layer-blur") == 0 ) {
        return test_large_layer_blur() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--selection-wide-transform") == 0 ) {
        return test_selection_wide_transform() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--lasso-precision") == 0 ) {
        return test_lasso_precision() && test_selection_mask_region() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--legacy-resolution-migration") == 0 ) {
        return test_legacy_resolution_migration() && test_deep_zoom_documents() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--deep-zoom-documents") == 0 ) {
        return test_deep_zoom_documents() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--canvas-precision") == 0 ) {
        return test_canvas_precision() && test_five_point_strokes() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--optimize") == 0 ) {
        return test_optimize() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--flight-path") == 0 ) {
        return test_flight_path() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--background-picker") == 0 ) {
        return test_background_picker_deferred() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--merge-down") == 0 ) {
        return test_merge_down() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--merge-down-v14") == 0 ) {
        return test_merge_down(true) ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--navigation-drawing") == 0 ) {
        return test_navigation_drawing() ? 0 : 1;
    }
    if ( argc == 3 && strcmp(argv[1], "--merge-canvas") == 0 ) {
        return test_profile_canvas(argv[2], true) ? 0 : 1;
    }
    if ( argc == 3 && strcmp(argv[1], "--migration-canvas") == 0 ) {
        return test_profile_canvas(argv[2], false, true) ? 0 : 1;
    }
    if ( argc == 3 && strcmp(argv[1], "--profile-canvas") == 0 ) {
        return test_profile_canvas(argv[2]) ? 0 : 1;
    }
#if MILTON_HARDWARE_BRUSH_CURSOR
    if ( argc == 2 && strcmp(argv[1], "--brush-cursor") == 0 ) {
        return test_brush_cursor() ? 0 : 1;
    }
#endif
    if ( argc == 2 && strcmp(argv[1], "--tile-cache") == 0 ) {
        return test_tile_cache() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--eyedropper-preview") == 0 ) {
#if defined(_WIN32)
        if ( !test_windows_ink() ) { return 1; }
#endif
        return test_eyedropper_preview() ? 0 : 1;
    }
#if defined(_WIN32)
    if ( argc == 2 && strcmp(argv[1], "--tablet-focus") == 0 ) {
        return test_windows_ink() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--vram-stats") == 0 ) {
        return test_vram_stats() ? 0 : 1;
    }
#endif
    if ( argc == 2 && strcmp(argv[1], "--blur-performance") == 0 ) {
        return test_navigation_preview() && test_input_priority() && test_brush_resize_priority()
               && test_blur(true) ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--blur") == 0 ) {
        bool ui = test_blur_tool_ui();
        bool gpu = test_blur();
        bool continuous = test_blur_continuous();
        return ui && gpu && continuous ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--tool-pressure") == 0 ) {
        return test_tool_pressure_persistence() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--tilt") == 0 ) {
#if defined(_WIN32)
        if ( !test_windows_ink() ) { return 1; }
#endif
        return test_tilt_stroke() && test_tool_pressure_persistence() ? 0 : 1;
    }
    if ( argc == 2 && strcmp(argv[1], "--preserve-opacity-settings") == 0 ) {
        return test_preserve_opacity_settings() ? 0 : 1;
    }
#if defined(_WIN32)
    if ( !test_windows_ink() ) { return 1; }
#endif
    if ( !test_picker_slider_input() ) { return 1; }
    if ( !test_hud_picker() ) { return 1; }
    if ( !test_brush_resize_by_distance() ) { return 1; }
    if ( !test_flight_path() ) { return 1; }
    return test_save_load() ? 0 : 1;
}
