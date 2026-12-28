#include "persistence/mlta.h"
#include "tools/controller.h"

static bool test_sdl3_pen_events()
{
    if (!SDL_Init(SDL_INIT_EVENTS)) return false;
    ImGui::CreateContext();
    Milton milton = {};
    PlatformState platform = {};
    MiltonSettings settings = {};
    MiltonGui gui = {};
    milton.platform = &platform;
    milton.settings = &settings;
    milton.gui = &gui;
    milton.current_mode = MiltonMode::PEN;
    platform.window_id = 1;
    auto axis = [](SDL_PenAxis axis, float value) {
        SDL_Event e = {};
        e.type = SDL_EVENT_PEN_AXIS;
        e.paxis.windowID = 1;
        e.paxis.which = 2;
        e.paxis.axis = axis;
        e.paxis.value = value;
        return SDL_PushEvent(&e);
    };
    auto touch = [](bool down, float x) {
        SDL_Event e = {};
        e.type = down ? SDL_EVENT_PEN_DOWN : SDL_EVENT_PEN_UP;
        e.ptouch.windowID = 1;
        e.ptouch.which = 2;
        e.ptouch.x = x;
        e.ptouch.y = 50;
        e.ptouch.pen_state = down ? SDL_PEN_INPUT_DOWN : 0;
        return SDL_PushEvent(&e);
    };
    SDL_Event alias = {};
    alias.type = SDL_EVENT_MOUSE_BUTTON_UP;
    alias.button.button = SDL_BUTTON_LEFT;
    alias.button.windowID = 1;
    alias.button.which = SDL_PEN_MOUSEID;
    bool ok = axis(SDL_PEN_AXIS_PRESSURE, 0.625f) && axis(SDL_PEN_AXIS_YTILT, 25)
           && touch(true, 40) && SDL_PushEvent(&alias) && touch(false, 41) && touch(true, 90);
    auto first = sdl_event_loop(&milton, &platform);
    ok = ok && platform.num_point_results == 1 && first.points[0].x == 40
         && first.tilt_valid[0] && fabsf(first.tilt_angles[0] - 90) < 0.01f
         && first.pressures[0] == 0.625f && (first.flags & MiltonInputFlags_END_STROKE);
    auto second = sdl_event_loop(&milton, &platform);
    ok = ok && platform.num_point_results == 1 && second.points[0].x == 90
         && !(second.flags & MiltonInputFlags_END_STROKE) && platform.is_pointer_down;
    ImGui::DestroyContext();
    SDL_Quit();
    return ok;
}

static bool test_backend_settings()
{
    using Backend = mlt::GraphicsBackend;
    PATH_CHAR dir[MAX_PATH]{}, file[MAX_PATH]{};
    if (!platform_create_temp_directory(TO_PATH_STR("renderer"),dir,MAX_PATH)) return false;
    int length = PATH_SNPRINTF(file,MAX_PATH,TO_PATH_STR("%s/vulkan.txt"),dir);
    bool ok = length > 0 && length < MAX_PATH && !read_startup_flag(file)
        && write_startup_flag(file,true) && read_startup_flag(file)
        && write_startup_flag(file,false) && !read_startup_flag(file);
    if (length > 0 && length < MAX_PATH) persist_remove_file(file);
    platform_remove_temp_directory(dir);
    if (!ok) return false;

    auto state = BackendSettings::startup(Backend::OpenGL,nullptr);
    if (state.fallback() || state.needs_switch() || state.overridden) return false;
    state.pending = Backend::Vulkan;
    if (!state.needs_switch() || state.apply([](Backend){ return false; })
        || state.saved != Backend::OpenGL || state.active != Backend::OpenGL) return false;
    state.cancel();
    if (state.needs_switch() || state.pending != Backend::OpenGL) return false;
    state.pending = Backend::Vulkan;
    Backend disk = Backend::OpenGL;
    if (!state.apply([&](Backend b){ disk = b; return true; })
        || !state.needs_switch() || state.active != Backend::OpenGL) return false;
    auto next = BackendSettings::startup(disk,"unknown");
    if (next.active != Backend::Vulkan || next.needs_switch() || next.overridden) return false;
    next.active = Backend::OpenGL;
    if (!next.fallback() || next.saved != Backend::Vulkan || next.needs_switch()) return false;
    auto forced = BackendSettings::startup(disk,"OpenGL");
    return forced.overridden && forced.active == Backend::OpenGL && forced.saved == Backend::Vulkan
        && !forced.fallback() && !forced.needs_switch();
}

static bool test_framework()
{
    if (!mlt::experimental::test_scale_frame()) {
        fprintf(stderr, "Infinite canvas coordinate or round tip test failed\n");
        return false;
    }
    if (!test_backend_settings()) return false;
    // A projected half-pixel stroke must not thin its dabs at 262144.
    mlt::Stroke path{};
    path.brush.radius=1;
    path.brush.pressure_size=false;
    path.samples={{{0,0}},{{150000,0}}};
    mlt::Viewport long_camera{};
    long_camera.units_per_pixel=1;
    int stamps=0;
    if (!mlt::sample_path<false>(path,long_camera,150001,1,[&](const mlt::Dab& d) {
        return d.x==.5f*stamps++;
    }) || stamps!=300001) return false;
    // Fine rectangle marks retain their subpixel extent and center.
    mlt::Stroke fine{};
    fine.brush.tip=mlt::Tip::rectangle;
    fine.brush.hardness=.65f;
    fine.brush.radius=4;
    fine.brush.pressure_size=false;
    fine.samples.push_back({{75,125}});
    mlt::Viewport overview{{0,0},{10,10},100};
    bool accurate=false;
    if (!mlt::sample_path<true>(fine,overview,32,32,[&](const mlt::Dab& d) {
        accurate=std::abs(d.radius-.04f)<.0001f && d.x==10.25f && d.y==10.75f;
        return true;
    }) || !accurate) return false;
    static_assert(Binding::F1 == -2 && Binding::F12 == -13);
    for (int i=0; i<12; ++i) if (mlt::shortcut_key(SDLK_F1+i) != -2-i) return false;
    for (int i=0; i<9; ++i) if (mlt::shortcut_key(SDLK_KP_1+i) != '1'+i) return false;
    if (mlt::shortcut_key(SDLK_KP_0) != '0' || mlt::shortcut_key(SDLK_KP_ENTER) != '\r') return false;
    mlt::HeldActions<4> held{};
    SDL_KeyboardEvent key{};
    key.key = SDLK_P;
    key.scancode = SDL_SCANCODE_P;
    key.mod = SDL_KMOD_ALT;
    held.press(key,ActionRelease_PEEK_OUT);
    key.mod = SDL_KMOD_NONE;
    key.key = SDLK_Q;
    int released = 0;
    if (!held.finish(&key,[&](int id){ released=id; }) || released != ActionRelease_PEEK_OUT
        || held.finish(nullptr,[](int){})) return false;
    held.press(key,ActionRelease_DRAG_ZOOM);
    held.press(key,ActionRelease_TRANSFORM);
    int count = 0;
    held.finish(nullptr,[&](int){ ++count; });
    if (count != 2) return false;
    if (!test_scene() || !test_sdl3_pen_events()) return false;
    mlt::Document doc;
    mlt::Viewport view{{INT64_MIN+10, INT64_MAX-10}, {80,80}, 1};
    mlt::Point point;
    if (!view.to_canvas({81,79}, point) || point.x != INT64_MIN+11 || point.y != INT64_MAX-11
        || view.to_canvas({60,100}, point) || !view.zoom_at({81,79}, 8)) return false;
    if (doc.append({point}) || !doc.begin({}, {point, 0.7f, -1}) || !doc.commit()) return false;
    if (!doc.undo() || doc.size() || !doc.redo() || doc.size() != 1) return false;
    mlt::mlta::Bytes data;
    if (!mlt::mlta::encode(doc, data)) return false;
    data.insert(data.end(), {'T','E','S','T',1,0,0,0,42});
    mlt::Document loaded;
    if (!mlt::mlta::decode(data, loaded) || loaded.size() != 1) return false;
    const auto& s = loaded.stroke(0).samples.front();
    if (s.point.x != point.x || s.point.y != point.y || s.pressure != 0.7f || s.tilt != -1) return false;
    data.pop_back();
    if (mlt::mlta::decode(data, loaded) || loaded.size() != 1) return false;
    data[12] = 0xff;
    if (mlt::mlta::decode(data, loaded)) return false;

    mlt::Line line;
    mlt::Freehand draw;
    mlt::Viewport camera;
    mlt::ToolController controller(doc, camera);
    controller.select(line);
    if (!controller.press(1, {0,0}) || controller.motion(2, {4,4}) || controller.release(2)
        || !controller.motion(1, {4,4}) || !controller.motion(1, {8,8}) || !controller.release(1)
        || doc.stroke(1).samples.size() != 2 || doc.stroke(1).samples[1].point.x != 8192) return false;
    if (!controller.press(2, {4,4})) return false;
    controller.select(draw);
    if (doc.painting() || controller.active() || doc.size() != 2) return false;

    mlt::SDL3Pen pen{};
    SDL_Event event = {};
    event.type = SDL_EVENT_PEN_AXIS;
    event.paxis.which = 5;
    event.paxis.windowID = 4;
    event.paxis.axis = SDL_PEN_AXIS_PRESSURE;
    event.paxis.value = 0.625f;
    if (pen.process(event, 3) || !pen.process(event, 4)) return false;
    event.type = SDL_EVENT_PEN_DOWN;
    event.ptouch.pen_state = SDL_PEN_INPUT_DOWN | SDL_PEN_INPUT_ERASER_TIP;
    if (!pen.process(event, 4) || pen.sample.pressure != 0.625f ||
        !(pen.sample.buttons & SDL_PEN_INPUT_ERASER_TIP)) return false;
    mlt::TabletFrame tablet{};
    tablet.has_tilt = true;
    tablet.tilt_degrees = 75;
    pen.frame(event.type,tablet);
    if (tablet.has_tilt || tablet.tilt_degrees != 0 || tablet.orientation != -1) return false;
    event.type = SDL_EVENT_PEN_PROXIMITY_OUT;
    if (!pen.process(event, 4) || pen.sample.proximity || pen.sample.axes) return false;

    init_localization();
    MiltonBindings bindings = {};
    set_default_bindings(&bindings);
    for (auto language:{Language::English,Language::Spanish}) {
        set_language(language,false);
        char line[96];
        snprintf(line,sizeof(line),loc(TXT_usage_gpu),mlt::backend_name(mlt::GraphicsBackend::Vulkan),42.,10.);
        if (!strstr(line,"GPU (Vulkan) 42%")) return false;
        snprintf(line,sizeof(line),loc(TXT_gpu_na),mlt::backend_name(mlt::GraphicsBackend::OpenGL));
        if (!strstr(line,"GPU (OpenGL)")) return false;
    }
    localization_bindings(&bindings);
    if (!strstr(loc(TXT_undo), "Deshacer") || !strstr(loc(TXT_undo), "Ctrl+Z")) return false;
    binding(&bindings, Modifier_ALT, 'u', Action_UNDO);
    localization_bindings(&bindings);
    if (!strstr(loc(TXT_undo), "Alt+U")) return false;
    set_language(Language::English, false);
    if (strcmp(loc(TXT_undo), "Undo")) return false;
    for (int i = 0; i < TXT_Count; ++i) {
        if (!messages[i][0] || !messages[i][1]) return false;
    }
    return true;
}
