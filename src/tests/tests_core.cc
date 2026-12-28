// Original test helpers and persistence checks from upstream src/tests.cc by Sergio Gonzalez.
// SPDX-License-Identifier: GPL-3.0-or-later
#undef main // SDL does things we don't want
#include "imgui_internal.h"

#if defined(_WIN32)
static POINTER_PEN_INFO test_ink_history[512];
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
    if ( !SDL_Init(SDL_INIT_EVENTS) ) {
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
    MiltonGui gui = {};
    Milton milton = {};
    milton.current_mode = MiltonMode::PEN;
    milton.settings = &settings;
    milton.gui = &gui;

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
    alias.type = SDL_EVENT_MOUSE_MOTION;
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
    space.type = SDL_EVENT_KEY_DOWN;
    space.key.key = SDLK_SPACE;
    space.key.scancode = SDL_SCANCODE_SPACE;
    passed = passed && SDL_PushEvent(&space) == 1;
    test_ink_message(hwnd, WM_POINTERDOWN, 150, 1, false);
    test_ink_message(hwnd, WM_POINTERUPDATE, 151, 2, false);
    space.type = SDL_EVENT_KEY_UP;
    passed = passed && SDL_PushEvent(&space) == 1;
    test_ink_message(hwnd, WM_POINTERUP, 153, 2, true);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && !platform.is_space_down && !platform.is_pointer_down
             && (input.flags & MiltonInputFlags_TRANSFORM_INPUT)
             && (input.flags & MiltonInputFlags_END_STROKE);

    SDL_SetModState(SDL_KMOD_LALT);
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
    button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    button.button.windowID = platform.window_id;
    button.button.button = SDL_BUTTON_LEFT;
    button.button.x = 50;
    button.button.y = 50;
    passed = passed && SDL_PushEvent(&button) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && input.mode_to_set == MiltonMode::EYEDROPPER && platform.is_pointer_down;
    button.type = SDL_EVENT_MOUSE_BUTTON_UP;
    passed = passed && SDL_PushEvent(&button) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && (input.flags & MiltonInputFlags_CLICKUP) && !platform.is_pointer_down;
    SDL_SetModState(SDL_KMOD_NONE);

    // A synthetic mouse release during a stationary pen hold must not
    // complete the lasso. Resume motion, then lift the pen for real.
    Selection lasso = {};
    milton.selection = &lasso;
    lasso.armed = true;
    lasso.state = SelState_LASSO;
    test_ink_message(hwnd, WM_POINTERDOWN, 176, 1, false);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && (input.flags & MiltonInputFlags_PRIMARY_PRESS);
    button.type = SDL_EVENT_MOUSE_BUTTON_UP;
    passed = passed && SDL_PushEvent(&button) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.is_pointer_down && !(input.flags & MiltonInputFlags_PRIMARY_RELEASE);
    test_ink_message(hwnd, WM_POINTERUPDATE, 177, 1, false);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.is_pointer_down && platform.num_point_results == 1;
    test_ink_message(hwnd, WM_POINTERUP, 178, 1, true);
    input = sdl_event_loop(&milton, &platform);
    passed = passed && !platform.is_pointer_down && (input.flags & MiltonInputFlags_PRIMARY_RELEASE);
    tablet.PenInProximity = EASYTAB_FALSE;
    button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    passed = passed && SDL_PushEvent(&button) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.is_pointer_down && (input.flags & MiltonInputFlags_PRIMARY_PRESS);
    button.type = SDL_EVENT_MOUSE_BUTTON_UP;
    button.button.button = SDL_BUTTON_RIGHT;
    passed = passed && SDL_PushEvent(&button) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && platform.is_pointer_down && !(input.flags & MiltonInputFlags_PRIMARY_RELEASE);
    button.button.button = SDL_BUTTON_LEFT;
    passed = passed && SDL_PushEvent(&alias) == 1 && SDL_PushEvent(&button) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && !platform.is_pointer_down && (input.flags & MiltonInputFlags_PRIMARY_RELEASE)
             && platform.num_point_results == 1 && input.points[0] == v2l{120, 130};
    milton.selection = nullptr;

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
    ImGui::GetKeyData(ImGuiKey_Space)->Down = true;
    ImGui::GetIO().KeyCtrl = true;
    SDL_Event focus = {};
    focus.window.windowID = platform.window_id;
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    passed = passed && SDL_PushEvent(&focus) == 1;
    input = sdl_event_loop(&milton, &platform);
    passed = passed && !platform.imgui_pointer_captured && !platform.is_pointer_down
             && !platform.is_space_down && !platform.is_middle_button_down && !platform.is_right_button_down
             && !platform.is_panning && !tablet.PenInProximity && !tablet.Buttons
             && !ImGui::GetIO().MouseDown[0] && !ImGui::IsKeyDown(ImGuiKey_Space)
             && !ImGui::GetIO().KeyCtrl && (input.flags & MiltonInputFlags_END_STROKE);
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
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
    const bool new_background_uses_default = !milton.canvas->background_color_set
        && milton.view->background_color == milton_default_background_color(milton.settings);
    const v3f canvas_background = {0.2f, 0.3f, 0.4f};
    milton_commit_background_color(&milton, canvas_background);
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

    if ( !new_background_uses_default || !milton.canvas->background_color_set
         || !loaded_milton.canvas->background_color_set
         || loaded_milton.view->background_color != canvas_background ) {
        fprintf(stderr, "Canvas background default or saved color did not survive the round-trip\n");
        return false;
    }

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
                 && loaded_milton.canvas->flight_path[0].stop == 1) );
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
    push(&canvas.flight_path, FlightPathKeyframe{14.0, {-400, 80}, 200, 0.5f, 1, 1});
    push(&canvas.flight_path, FlightPathKeyframe{16.0, {400, 80}, 400, 1.0f});
    check(milton_flight_path_sample(&milton, 5.0, &sample) && sample.center == v2l{500,250}
          && milton_flight_path_sample(&milton, 9.99, &sample) && sample.center == v2l{1000,500}
          && milton_flight_path_sample(&milton, 13.999, &sample) && sample.center == v2l{1000,500}
          && sample.scale==100 && !sample.flipped && sample.angle==0
          && milton_flight_path_sample(&milton, 14, &sample) && sample.center == v2l{-400,80}
          && sample.scale==200 && sample.flipped && sample.angle==0.5f,
          "Stop eases in and holds the full camera until the next timestamp");
    check(milton_flight_path_sample(&milton,14.01,&sample) && sample.center==v2l{-396,80}
          && sample.angle>0.502f,"a cut does not steer the following flythrough");
    {
        InfiniteCanvas world;
        MiltonPersist persist{};
        persist.coordinate_resolution=MLT_RESOLUTION_DEEP;
        milton.persist=&persist;
        canvas.infinite=&world;
        auto detail=world.intern({{},-1});
        reset(&canvas.flight_path);
        push(&canvas.flight_path,FlightPathKeyframe{0,{},8192,0});
        push(&canvas.flight_path,FlightPathKeyframe{2,{4096000000LL,0},1048576,0.4f,0,1,0,detail});
        push(&canvas.flight_path,FlightPathKeyframe{5,{4096000000LL,4096000000LL},131072,1.0f,0,0,0,detail});
        FlightPathKeyframe left{},join{},right{};
        v2l l{},r{};
        double ls=0,rs=0;
        world.current=detail;
        check(milton_flight_path_sample(&milton,1.998,&left) && left.transient
              && milton_flight_path_sample(&milton,2,&join) && !join.transient
              && milton_flight_path_sample(&milton,2.002,&right)
              && flight_local_view(&canvas,left,&l,&ls) && flight_local_view(&canvas,right,&r,&rs)
              && join.center==canvas.flight_path[1].center && join.frame_id==detail
              && l.y<0 && r.x>join.center.x && join.center.x-l.x>100000
              && fabs(double(r.x-join.center.x)/(join.center.x-l.x)-1)<0.08
              && fabs(double(r.y)/-l.y-1)<0.08
              && ls>join.scale && rs<join.scale && fabs(log(ls/join.scale)/log(join.scale/rs)-1)<0.08
              && left.angle<0.3997f && right.angle>0.4003f,
              "flythrough crosses grids on a curve with continuous pan, zoom and rotation");
        if (!passed) fprintf(stderr,"Cross-frame offsets %lld %lld / %lld %lld, scales %.2f %.2f, angles %.6f %.6f\n",
                             (long long)(l.x-join.center.x),(long long)l.y,(long long)(r.x-join.center.x),
                             (long long)r.y,ls,rs,left.angle,right.angle);
        // Moving the last camera into its own origin must not introduce
        // a pause when both sides of a join cross a frame boundary.
        auto unshifted=r;
        auto& last=canvas.flight_path[2];
        auto origin=world.frames[detail].at({last.center.x,last.center.y});
        last.frame_id=world.intern({origin,-1});
        last.center={};
        check(milton_flight_path_sample(&milton,2.002,&right) && right.transient
              && flight_local_view(&canvas,right,&r,&rs) && r==unshifted && r.x>join.center.x && r.y>0
              && fabs(double(r.x-join.center.x)/(join.center.x-l.x)-1)<0.08
              && fabs(double(r.y)/-l.y-1)<0.08,
              "consecutive precision changes preserve the direction and speed of a flythrough");
        canvas.flight_path[1].flythrough=false;
        check(milton_flight_path_sample(&milton,1.998,&left)
              && milton_flight_path_sample(&milton,2.002,&right)
              && fabs(left.angle-0.4)<0.00001 && fabs(right.angle-0.4)<0.00001,
              "Scene eases on both sides of a precision boundary");
        canvas.flight_path[0].stop=true;
        check(milton_flight_path_sample(&milton,1.999,&left) && !left.transient && !left.frame_id
              && milton_flight_path_sample(&milton,2,&right) && right.frame_id==detail,
              "Stop holds across grids until the cut");
        // A zoom spanning more than the exponent range of double keeps
        // the pivot exact in both directions and never interns samples.
        auto far_frame=world.intern({origin,-200});
        reset(&canvas.flight_path);
        push(&canvas.flight_path,FlightPathKeyframe{0,{},65536,0,0,0,0,detail});
        push(&canvas.flight_path,FlightPathKeyframe{2,{},65536,0,0,0,0,far_frame});
        push(&canvas.flight_path,FlightPathKeyframe{4,{},65536,0,0,0,0,detail});
        canvas.flight_path[0].center=canvas.flight_path[2].center={4096000000LL,4096000000LL};
        auto frames=world.frames.size();
        check(milton_flight_path_sample(&milton,1,&left) && milton_flight_path_sample(&milton,3,&right)
              && left.transient && right.transient && left.center==v2l{} && right.center==v2l{}
              && left.sampled_level==right.sampled_level && left.scale==right.scale
              && left.sampled_level< -90 && left.sampled_level> -110 && world.frames.size()==frames,
              "extreme frame gaps preserve the zoom pivot in both directions");
        canvas.infinite=nullptr;
        milton.persist=nullptr;
    }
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
    push(&canvas.flight_path, FlightPathKeyframe{0.0, {0, 0}, 100, 0.0f, 0, 0});
    push(&canvas.flight_path, FlightPathKeyframe{1.0, {1000000, 0}, 100, 0.0f, 0, 1});
    push(&canvas.flight_path, FlightPathKeyframe{2.0, {1000100, 50}, 100, 0.0f, 0, 1});
    push(&canvas.flight_path, FlightPathKeyframe{3.0, {1000200, 100}, 100, 0.0f, 0, 0});
    v2l spatial_samples[257] = {};
    bool stays_local = true;
    for ( i32 i = 0; i < array_count(spatial_samples); ++i ) {
        check(milton_flight_path_sample(&milton, 1.0 + (double)i / 256, &sample),
              "samples a short flythrough segment beside a distant point");
        spatial_samples[i] = sample.center;
        stays_local = stays_local
            && hypot(canvas_coordinate_difference(sample.center.x, 1000000),
                      canvas_coordinate_difference(sample.center.y, 0)) <= 150.0;
    }
    check(stays_local, "close keyframes do not take a large detour toward distant neighbors");
    canvas.flight_path[2].time = 101.0;
    canvas.flight_path[3].time = 102.0;
    bool timing_preserves_shape = true;
    for ( i32 i = 0; i <= 64; ++i ) {
        check(milton_flight_path_sample(&milton, 1.0 + 100.0 * i / 64, &sample),
              "samples the retimed flythrough segment");
        double nearest = INFINITY;
        for ( i32 j = 0; j < array_count(spatial_samples); ++j ) {
            nearest = min(nearest, hypot(canvas_coordinate_difference(sample.center.x, spatial_samples[j].x),
                                         canvas_coordinate_difference(sample.center.y, spatial_samples[j].y)));
        }
        timing_preserves_shape = timing_preserves_shape && nearest <= 2.0;
    }
    check(timing_preserves_shape, "changing frame spacing changes travel time, not the spatial curve");
    canvas.flight_path[2].center = canvas.flight_path[1].center;
    bool holds_position = true;
    for ( i32 i = 0; i <= 64; ++i ) {
        check(milton_flight_path_sample(&milton, 1.0 + 100.0 * i / 64, &sample),
              "samples repeated-position flythrough keyframes");
        holds_position = holds_position && sample.center == canvas.flight_path[1].center;
    }
    check(holds_position, "coincident keyframes hold position instead of creating a motion loop");

    reset(&canvas.flight_path);
    push(&canvas.flight_path, FlightPathKeyframe{0.0, {0, 0}, 100, 0.0f});
    push(&canvas.flight_path, FlightPathKeyframe{1.0, {1000, 0}, 100, 0.0f, 0, 1});
    push(&canvas.flight_path, FlightPathKeyframe{2.0, {1000, 1000}, 100, 0.0f, 0, 1});
    push(&canvas.flight_path, FlightPathKeyframe{3.0, {2000, 1000}, 100, 0.0f});
    check(milton_flight_path_sample(&milton, 1.25, &sample)
          && sample.center.x > 1000 && sample.center.y > 0 && sample.center.y < 250,
          "flythrough still rounds corners instead of becoming a straight-line path");

    reset(&canvas.flight_path);
    push(&canvas.flight_path, FlightPathKeyframe{0.0, {0, 0}, 100, 0.0f});
    push(&canvas.flight_path, FlightPathKeyframe{1.0, {1000, 0}, 10000, pi - 0.2f, 0, 1});
    push(&canvas.flight_path, FlightPathKeyframe{2.0, {2000, 0}, 11000, -pi + 0.2f, 0, 1});
    push(&canvas.flight_path, FlightPathKeyframe{3.0, {3000, 0}, 12000, -pi + 0.3f});
    FlightPathKeyframe camera_samples[65] = {};
    bool camera_blend_bounded = true;
    for ( i32 i = 0; i < array_count(camera_samples); ++i ) {
        check(milton_flight_path_sample(&milton, 1.0 + (double)i / 64, &sample),
              "samples flythrough zoom and wrapped rotation");
        camera_samples[i] = sample;
        const f32 angle = flight_path_angle_delta(pi - 0.2f, sample.angle);
        camera_blend_bounded = camera_blend_bounded
            && sample.scale >= 10000 && sample.scale <= 11000
            && angle >= -0.00001f && angle <= 0.40001f
            && (i == 0 || (sample.scale >= camera_samples[i - 1].scale
                           && angle >= flight_path_angle_delta(pi - 0.2f, camera_samples[i - 1].angle)));
    }
    check(camera_blend_bounded, "zoom and shortest-path rotation blend monotonically without overshoot");
    canvas.flight_path[2].time = 101.0;
    canvas.flight_path[3].time = 102.0;
    bool camera_retiming_bounded = true;
    for ( i32 i = 0; i < array_count(camera_samples); ++i ) {
        check(milton_flight_path_sample(&milton, 1.0 + 100.0 * i / 64, &sample),
              "samples retimed zoom and rotation");
        camera_samples[i] = sample;
        const f32 angle = flight_path_angle_delta(pi - 0.2f, sample.angle);
        camera_retiming_bounded = camera_retiming_bounded
            && sample.scale >= 10000 && sample.scale <= 11000
            && angle >= -0.00001f && angle <= 0.40001f
            && (i == 0 || (sample.scale >= camera_samples[i - 1].scale
                           && angle >= flight_path_angle_delta(pi - 0.2f, camera_samples[i - 1].angle)));
    }
    check(camera_retiming_bounded, "retimed zoom and rotation stay monotone without overshoot");
    canvas.flight_path[2].scale = canvas.flight_path[1].scale;
    canvas.flight_path[2].angle = canvas.flight_path[1].angle;
    bool holds_camera = true;
    for ( i32 i = 0; i <= 64; ++i ) {
        check(milton_flight_path_sample(&milton, 1.0 + 100.0 * i / 64, &sample),
              "samples unchanged camera channels");
        holds_camera = holds_camera && sample.scale == 10000
            && fabsf(flight_path_angle_delta(pi - 0.2f, sample.angle)) < 0.00001f;
    }
    check(holds_camera, "identical zoom and rotation do not wobble between flythrough keyframes");
    canvas.flight_path[0].scale = 10000;
    canvas.flight_path[0].angle = 0.0f;
    canvas.flight_path[1].scale = 10010;
    canvas.flight_path[1].angle = 0.001f;
    canvas.flight_path[2].scale = 20000;
    canvas.flight_path[2].angle = 1.0f;
    canvas.flight_path[3].scale = 40000;
    canvas.flight_path[3].angle = 2.0f;
    check(milton_flight_path_sample(&milton, 26.0, &sample)
          && sample.scale < exp(log(10010.0) * 0.75 + log(20000.0) * 0.25)
          && sample.angle > 0.001f && sample.angle < 0.25075f,
          "zoom and rotation smoothly ramp up after smaller preceding changes instead of linear lerp");

    // Keyframes from a saved document whose second flythrough join braked abruptly.
    reset(&canvas.flight_path);
    push(&canvas.flight_path, FlightPathKeyframe{0.000, {9960999, -44013295}, 68160, 0.0371f, 0, 0});
    push(&canvas.flight_path, FlightPathKeyframe{2.725, {20064400, -30770878}, 33011, 0.0943f, 0, 1});
    push(&canvas.flight_path, FlightPathKeyframe{6.050, {37174541, -17268240}, 13440, -0.0397f, 0, 1});
    push(&canvas.flight_path, FlightPathKeyframe{9.465, {36869035, -12282441}, 2873, 0.0943f, 0, 1});
    push(&canvas.flight_path, FlightPathKeyframe{12.125, {37064727, -12045067}, 229, 0.1432f, 0, 1});
    push(&canvas.flight_path, FlightPathKeyframe{15.675, {37173073, -12014316}, 28, 0.0943f, 0, 0});
    bool joins_continuous = true;
    for ( i64 k = 1; k <= 3; ++k ) {
        const double join = canvas.flight_path[k].time;
        const double h = 0.02;
        FlightPathKeyframe s0 = {}, s1 = {}, s2 = {};
        milton_flight_path_sample(&milton, join - h, &s0);
        milton_flight_path_sample(&milton, join, &s1);
        milton_flight_path_sample(&milton, join + h, &s2);
        const double speed_before = hypot((double)(s1.center.x - s0.center.x), (double)(s1.center.y - s0.center.y));
        const double speed_after = hypot((double)(s2.center.x - s1.center.x), (double)(s2.center.y - s1.center.y));
        const double zoom_before = log((double)s1.scale / s0.scale);
        const double zoom_after = log((double)s2.scale / s1.scale);
        joins_continuous = joins_continuous
            && fabs(speed_after / speed_before - 1.0) < 0.05
            && fabs(zoom_after / zoom_before - 1.0) < 0.1;
    }
    check(joins_continuous, "flythrough joins keep pan speed and zoom rate continuous across unequal segments");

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

    MiltonGui gui = {};
    gui.scale = 1.0f;
    milton.gui = &gui;
    view = {};
    view.screen_size = {1000, 600};
    view.zoom_center = view.screen_size / 2;
    view.scale = 100;
    const FlightPathKeyframe original = {2.0, {0, 0}, 50, 0.0f, 0, 1, 0};
    FlightPathOverlayFrame frame;
    check(gui_flight_path_frame(&milton, original, &frame)
          && frame.center.x == 500 && frame.center.y == 300
          && fabsf(frame.corners[2].y - frame.corners[1].y - 300) < 0.01f
          && fabsf((frame.corners[1].x - frame.corners[0].x) / 300 - 16.0f / 9.0f) < 0.001f,
          "16:9 frame matches height-based video framing and keyframe zoom");
    FlightPathKeyframe full_frame = original;
    full_frame.scale = view.scale;
    check(gui_flight_path_frame(&milton, full_frame, &frame)
          && frame.rotation.y >= 12 && frame.scale_controls[0].x >= 12
          && frame.scale_controls[0].y >= 12 && frame.scale_controls[2].x <= 988
          && frame.scale_controls[2].y <= 588,
          "peripheral controls stay reachable when the camera frame fills the window");
    full_frame.scale = milton_min_scale(&milton);
    view.scale = milton_max_scale(&milton);
    check(gui_flight_path_frame(&milton, full_frame, &frame)
          && !gui_flight_path_hit(frame.center, frame.scale_controls[0], 10),
          "tiny target frames keep zoom handles separate from the move control");
    view.scale = 100;
    FlightPathKeyframe edited = {};
    view.angle = pi * 0.5f;
    view.flipped = true;
    check(gui_flight_path_edit(&milton, original, FlightPathOverlayHandle_MOVE,
                               ImVec2(500, 300), ImVec2(510, 320), &edited)
          && edited.center == v2l{-2000, -1000}
          && edited.time == original.time && edited.flythrough == original.flythrough
          && edited.scale == original.scale,
          "center drag respects rotated/flipped view and preserves keyframe metadata");
    view.angle = 0;
    view.flipped = false;
    check(gui_flight_path_edit(&milton, original, FlightPathOverlayHandle_ROTATE,
                               ImVec2(500, 100), ImVec2(700, 300), &edited)
          && fabsf(edited.angle - pi * 0.5f) < 0.001f
          && edited.scale == original.scale && edited.center == original.center,
          "peripheral rotation changes only the target angle");
    view.flipped = true;
    check(gui_flight_path_edit(&milton, original, FlightPathOverlayHandle_ROTATE,
                               ImVec2(500, 100), ImVec2(700, 300), &edited)
          && fabsf(edited.angle + pi * 0.5f) < 0.001f,
          "rotation drag reverses correctly in a flipped editor view");
    view.flipped = false;
    MiltonPersist persist = {};
    milton.persist = &persist;
    const u32 resolutions[] = {MLT_RESOLUTION_LEGACY, MLT_RESOLUTION_DEEP};
    for ( const u32 resolution : resolutions ) {
        persist.coordinate_resolution = resolution;
        check(gui_flight_path_edit(&milton, original, FlightPathOverlayHandle_SCALE,
                                   ImVec2(600, 300), ImVec2(500, 300), &edited)
              && edited.scale == milton_min_scale(&milton),
              "zoom-in drag clamps at the application minimum");
        check(gui_flight_path_edit(&milton, original, FlightPathOverlayHandle_SCALE,
                                   ImVec2(600, 300), ImVec2(1e12f, 300), &edited)
              && edited.scale == milton_max_scale(&milton)
              && edited.center == original.center && edited.angle == original.angle,
              "zoom-out drag clamps at each document resolution's maximum");
    }
    FlightPathKeyframe boundary = original;
    boundary.center.x = INT64_MAX - 100;
    edited = original;
    check(!gui_flight_path_edit(&milton, boundary, FlightPathOverlayHandle_MOVE,
                                ImVec2(500, 300), ImVec2(501, 300), &edited)
          && edited.center == original.center,
          "rejects target viewport overflow without partially applying the edit");
    milton.persist = NULL;

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = ImVec2(1000, 600);
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    FlightVideoExport overlay_video = {};
    milton.flight_video = &overlay_video;
    PlatformState platform = {};
    push(&canvas.flight_path, original);
    path.show_path = true;
    milton_flight_path_clear_selection(&milton);
    push(&canvas.flight_path, FlightPathKeyframe{4.0, {100, 100}, 100, 0.0f});
    path.playhead = 2.0;
    check(gui_flight_path_editable_keyframe(&milton) == 0,
          "paused keyframe exposes handles without a timeline selection");
    path.playhead = 3.0;
    check(gui_flight_path_editable_keyframe(&milton) == -1,
          "interpolated playback poses are not mistaken for editable keyframes");
    milton_flight_path_select(&milton, 1, false, false);
    check(gui_flight_path_editable_keyframe(&milton) == 1,
          "explicit timeline selection takes precedence over the playhead");
    milton_flight_path_clear_selection(&milton);
    --canvas.flight_path.count;
    path.playhead = 2.0;
    const bool initialized_cursor_video = SDL_InitSubSystem(SDL_INIT_VIDEO);
    check(initialized_cursor_video, "initializes SDL for native cursor verification");
    SDL_Cursor* arrow = initialized_cursor_video
                        ? SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT) : NULL;
    platform.cursor_sizeall = initialized_cursor_video
                           ? SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_MOVE) : NULL;
    check(arrow && platform.cursor_sizeall, "creates native arrow and move cursors");
    if ( arrow ) { SDL_SetCursor(arrow); }
    auto overlay_frame = [&](ImVec2 pointer, bool down) {
        io.MousePos = pointer;
        io.MouseDown[0] = down;
        platform.pointer = {(i32)pointer.x, (i32)pointer.y};
        platform.num_point_results = 1;
        platform.is_pointer_down = down;
        platform.imgui_pointer_captured = false;
        MiltonInput input = {};
        ImGui::NewFrame();
        gui_flight_path_overlay(&milton, &platform, &input);
        ImGui::Render();
        return input.flags;
    };
    overlay_frame(ImVec2(500, 300), false);
    check(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeAll
          && platform.cursor_sizeall && SDL_GetCursor() == platform.cursor_sizeall
          && SDL_CursorVisible(),
          "hovering a draggable center immediately shows the native move cursor");
    ImGuiWindow* overlay = ImGui::FindWindowByName("##flight_path_overlay");
    bool visible_handles = false;
    if ( overlay ) {
        for ( const ImDrawVert& vertex : overlay->DrawList->VtxBuffer ) {
            visible_handles |= vertex.col == IM_COL32(255, 255, 255, 255);
        }
    }
    check(visible_handles, "paused frame renders high-contrast peripheral handles before selection");
    gui_flight_path_frame(&milton, original, &frame);
    const ImVec2 edge = (frame.corners[0] + frame.corners[1]) * 0.5f;
    overlay_frame(edge, false);
    check(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeAll,
          "hovering the draggable frame outline shows the move cursor");
    check(overlay_frame(edge, true) & MiltonInputFlags_IMGUI_GRABBED_INPUT,
          "frame outline can start a move without painting");
    overlay_frame(edge + ImVec2(10, 20), true);
    check(canvas.flight_path[0].center == v2l{1000, 2000},
          "dragging the frame outline moves its target");
    overlay_frame(edge + ImVec2(10, 20), false);
    canvas.flight_path[0] = original;
    milton_flight_path_clear_selection(&milton);
    overlay_frame(ImVec2(500, 300), false);
    check((overlay_frame(ImVec2(500, 300), true) & MiltonInputFlags_IMGUI_GRABBED_INPUT)
          && platform.num_point_results == 0 && !platform.is_pointer_down
          && path.selected_keyframe == 0,
          "pressing a center selects its keyframe and prevents a paint stroke");
    overlay_frame(ImVec2(510, 320), true);
    check(canvas.flight_path[0].center == v2l{1000, 2000} && view.pan_center == v2l{0, 0},
          "overlay drag updates the keyframe without moving the editor camera");
    overlay_frame(ImVec2(510, 320), false);
    gui_flight_path_frame(&milton, canvas.flight_path[0], &frame);
    const ImVec2 zoom_start = frame.scale_controls[1];
    overlay_frame(zoom_start, false);
    check(overlay_frame(zoom_start, true) & MiltonInputFlags_IMGUI_GRABBED_INPUT,
          "corner zoom control captures its press");
    overlay_frame(frame.center + (zoom_start - frame.center) * 0.5f, true);
    check(canvas.flight_path[0].scale == 25,
          "dragging the peripheral zoom control scales the target view");
    overlay_frame(frame.center + (zoom_start - frame.center) * 0.5f, false);
    gui_flight_path_frame(&milton, canvas.flight_path[0], &frame);
    const ImVec2 rotate_start = frame.rotation;
    overlay_frame(rotate_start, false);
    check(overlay_frame(rotate_start, true) & MiltonInputFlags_IMGUI_GRABBED_INPUT,
          "rotation control captures its press");
    overlay_frame(frame.center + ImVec2(100, 0), true);
    check(fabsf(canvas.flight_path[0].angle - pi * 0.5f) < 0.001f,
          "dragging the peripheral rotation control rotates the target view");
    overlay_frame(frame.center + ImVec2(100, 0), false);
    check(!(overlay_frame(ImVec2(50, 550), true) & MiltonInputFlags_IMGUI_GRABBED_INPUT)
          && platform.num_point_results == 1,
          "ordinary canvas clicks remain available away from controls");
    check(!(overlay_frame(ImVec2(510, 320), true) & MiltonInputFlags_IMGUI_GRABBED_INPUT)
          && platform.num_point_results == 1,
          "moving an existing canvas contact over a control does not steal its input");
    overlay_frame(ImVec2(50, 550), false);
    path.show_path = false;
    check(!(overlay_frame(ImVec2(510, 320), true) & MiltonInputFlags_IMGUI_GRABBED_INPUT),
          "hidden path controls do not intercept input");
    check(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow,
          "hidden path controls do not request the move cursor");
    ImGui::DestroyContext();
    if ( arrow ) { SDL_SetCursor(arrow); }
    if ( platform.cursor_sizeall ) { SDL_DestroyCursor(platform.cursor_sizeall); }
    if ( arrow ) { SDL_DestroyCursor(arrow); }
    if ( initialized_cursor_video ) { SDL_QuitSubSystem(SDL_INIT_VIDEO); }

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
