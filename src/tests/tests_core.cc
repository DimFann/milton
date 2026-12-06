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
    PATH_STRCPY(command_export.temp_directory, TO_PATH_STR("temporary-flight-directory"));
    check(milton_flight_video_build_ffmpeg_command(&command_milton, NULL)
          && strstr(command_export.command, "temporary-flight-directory") != NULL
          && strstr(command_export.command, "flight_%06d.png") != NULL,
          "builds the MP4 input pattern inside the temporary directory");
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
