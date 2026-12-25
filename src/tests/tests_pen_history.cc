#if defined(_WIN32)
// Replay the same 240 Hz path with one coalesced Windows update per display
// frame. Include a final movement batch in the message that lifts the pen.
struct PenCurve {
    v2l points[512];
    float pressures[512];
};

static BOOL WINAPI
test_pen_mapping(HANDLE, RECT* device, RECT* display)
{
    *device = {0,0,8192,4096};
    *display = {-1024,-512,1024,512};
    return TRUE;
}

static bool
test_pen_curve(int per_frame, bool legacy, PenCurve& reference, bool raw = false)
{
    PlatformSpecific specific{};
    specific.hwnd = GetDesktopWindow();
    PlatformState p{};
    p.specific = &specific;
    p.legacy_tablet = legacy;
    p.window_id = 1;
    EasyTabInfo tablet{};
    EasyTab = legacy ? &tablet : nullptr;
    if (!legacy) p.pen_history_event = SDL_RegisterEvents(1);
    Milton m{};
    MiltonGui gui{};
    MiltonSettings settings{};
    m.gui = &gui;
    m.platform = &p;
    m.current_mode = MiltonMode::PEN;
    m.settings = &settings;

    constexpr int samples = 480;
    CanvasView view{};
    view.scale = 1024;
    CanvasState canvas{};
    SmoothFilter filter{};
    m.view = &view;
    m.canvas = &canvas;
    m.smooth_filter = &filter;
    m.flags |= MiltonStateFlags_BRUSH_SMOOTHING;
    settings.position_smoothing = 0.6f;
    settings.pressure_smoothing = 0.25f;
    m.brushes[BrushEnum_PEN] = default_brush();
    PenCurve result{};
    m.working_stroke.points = result.points;
    m.working_stroke.pressures = result.pressures;
    auto location = [](int i) {
        double a = i*0.087;
        return POINT{LONG(500+350*cos(a)),LONG(400+310*sin(a))};
    };
    auto pressure = [](int i) { return 200+i; };
    int received = 0, lifts = 0;
    auto drain = [&]() {
        do {
            p.force_next_frame = false;
            auto input = sdl_event_loop(&m,&p);
            if (p.num_point_results!=p.num_pressure_results) return false;
            for (int j=0;j<p.num_point_results;++j,++received) {
                auto point = location(received);
                if (input.points[j]!=v2l{point.x,point.y}
                    || input.pressures[j]!=pressure(received)/1024.f
                    || !input.tilt_valid[j] || fabsf(input.tilt_angles[j]-45.f)>0.01f) {
                    fprintf(stderr,"Pen curve mismatch at %d, batch %d, legacy %d\n",received,per_frame,legacy);
                    return false;
                }
            }
            if (received>samples) return false;
            input.input_count = p.num_point_results;
            milton_stroke_input(&m,&input);
            if (input.flags & MiltonInputFlags_END_STROKE) {
                if (received!=samples) return false;
                ++lifts;
            }
        } while (p.force_next_frame);
        return true;
    };
    auto queue = [&](int first,int last,UINT message) {
        test_ink_count = last-first+1;
        bool up = message==WM_POINTERUP;
        for (int i=first;i<=last;++i) {
            auto& info = test_ink_history[last-i];
            info = {};
            info.pointerInfo.historyCount = test_ink_count;
            info.pointerInfo.pointerFlags = POINTER_FLAG_INRANGE;
            if (i<samples) info.pointerInfo.pointerFlags |= POINTER_FLAG_INCONTACT;
            info.pointerInfo.ptPixelLocation = location(i);
            ClientToScreen(specific.hwnd,&info.pointerInfo.ptPixelLocation);
            if (raw) {
                POINT screen = info.pointerInfo.ptPixelLocation;
                info.pointerInfo.sourceDevice = specific.hwnd;
                info.pointerInfo.ptHimetricLocationRaw = {(screen.x+1024)*4,(screen.y+512)*4};
                info.pointerInfo.ptPixelLocation.x += 12; // Simulate a predicted position.
            }
            info.penMask = PEN_MASK_PRESSURE | PEN_MASK_TILT_X | PEN_MASK_TILT_Y;
            info.pressure = pressure(i);
            info.tiltX = info.tiltY = 25;
        }
        if (legacy) {
            ink_capture_message(specific.hwnd,specific.hwnd,message,1,0);
            return true;
        }
        MSG msg{};
        msg.hwnd = specific.hwnd;
        msg.message = message;
        msg.wParam = 1;
        if (!pen_history_message(&p,&msg)) return false;
        // SDL dispatches the endpoint and its axes after the message hook.
        auto send = [&](SDL_EventType type,SDL_PenAxis axis,float value) {
            SDL_Event event{};
            event.type = type;
            event.common.timestamp = (Uint64(last)+1)*1000000000/240;
            event.pmotion.windowID = p.window_id;
            event.pmotion.which = 2;
            event.pmotion.x = float(location(last).x);
            event.pmotion.y = float(location(last).y);
            if (message==WM_POINTERUPDATE || type==SDL_EVENT_PEN_DOWN)
                event.pmotion.pen_state = SDL_PEN_INPUT_DOWN;
            if (type==SDL_EVENT_PEN_AXIS) {
                event.paxis.axis = axis;
                event.paxis.value = value;
            }
            return SDL_PushEvent(&event);
        };
        if (up) return send(SDL_EVENT_PEN_UP,SDL_PEN_AXIS_PRESSURE,0);
        SDL_Event alias{};
        alias.type = SDL_EVENT_MOUSE_MOTION;
        alias.motion.windowID = p.window_id;
        alias.motion.which = SDL_PEN_MOUSEID;
        if (!send(SDL_EVENT_PEN_MOTION,SDL_PEN_AXIS_PRESSURE,0) || !SDL_PushEvent(&alias)
            || !send(SDL_EVENT_PEN_AXIS,SDL_PEN_AXIS_PRESSURE,pressure(last)/1024.f)) return false;
        if (message==WM_POINTERDOWN)
            return send(SDL_EVENT_PEN_AXIS,SDL_PEN_AXIS_XTILT,25)
                && send(SDL_EVENT_PEN_AXIS,SDL_PEN_AXIS_YTILT,25)
                && send(SDL_EVENT_PEN_DOWN,SDL_PEN_AXIS_PRESSURE,0);
        return true;
    };
    bool ok = queue(0,0,WM_POINTERDOWN);
    for (int start=1;ok && start<=samples;start+=per_frame) {
        int last = min(samples,start+per_frame-1);
        ok = queue(start,last,last==samples ? WM_POINTERUP : WM_POINTERUPDATE) && drain();
    }
    pen_history_deinit(&p);
    EasyTab = nullptr;
    if (!ok || received!=samples || lifts!=1 || p.is_pointer_down || m.working_stroke.num_points!=samples)
        return false;
    if (legacy && per_frame==1) reference = result;
    for (int i=0;i<samples;++i)
        if (result.points[i]!=reference.points[i] || result.pressures[i]!=reference.pressures[i]) return false;
    return true;
}

static bool
test_native_pen_history()
{
    if (!SDL_Init(SDL_INIT_EVENTS)) return false;
    ImGui::CreateContext();
    ink_event_type = SDL_RegisterEvents(1);
    ink_GetPointerType = test_ink_type;
    ink_GetPointerPenInfo = test_ink_latest;
    ink_GetPointerPenInfoHistory = test_ink_get_history;
    bool ok = true;
    PenCurve reference{};
    for (int group : {1,2,4,8,16,24,48}) {
        ok = ok && test_pen_curve(group,true,reference) && test_pen_curve(group,false,reference);
        if (ok) printf("240 Hz pen at %d FPS: 480 matching native and legacy samples\n",240/group);
    }
    // Split at the motion/axis boundary and exceed both buffer sizes.
    ok = ok && test_pen_curve(128,false,reference) && test_pen_curve(300,false,reference);
    auto saved_mapping = pen_device_rects;
    pen_device_rects = test_pen_mapping;
    ok = ok && test_pen_curve(16,false,reference,true);
    pen_device_rects = saved_mapping;
    ink_deinit();
    ImGui::DestroyContext();
    SDL_Quit();
    return ok;
}
#endif
