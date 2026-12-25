// SDL dispatches the newest position in each WM_POINTER message. Retrieve
// earlier samples while that message is current and enqueue them before SDL
// sends motion or lift. SDL retains ownership of buttons and contact edges.
typedef BOOL (WINAPI PointerRectsProc)(HANDLE, RECT*, RECT*);
static PointerRectsProc* pen_device_rects;

static bool SDLCALL
pen_history_message(void* data, MSG* msg)
{
    auto* platform = static_cast<PlatformState*>(data);
    if (msg->hwnd != platform->specific->hwnd ||
        (msg->message != WM_POINTERUPDATE && msg->message != WM_POINTERUP)) return true;

    UINT32 id = GET_POINTERID_WPARAM(msg->wParam);
    POINTER_INPUT_TYPE type;
    POINTER_PEN_INFO latest{};
    if (!ink_GetPointerType(id,&type) || type != PT_PEN || !ink_GetPointerPenInfo(id,&latest))
        return true;
    UINT32 count = latest.pointerInfo.historyCount;
    if (count <= 1) return true;

    // A long frame can span more than one tablet batch. Request the whole
    // history before splitting it into bounded events in chronological order.
    auto* history = static_cast<POINTER_PEN_INFO*>(SDL_malloc(size_t(count)*sizeof(POINTER_PEN_INFO)));
    if (!history) return true;
    UINT32 capacity = count;
    if (!ink_GetPointerPenInfoHistory(id,&count,history) || count > capacity) {
        SDL_free(history);
        return true;
    }
    // Use the same raw device mapping as the SDL Windows backend. Mixing
    // predicted screen coordinates with raw endpoints introduces zigzags.
    RECT device{}, display{};
    bool raw = pen_device_rects && latest.pointerInfo.sourceDevice &&
        pen_device_rects(latest.pointerInfo.sourceDevice,&device,&display) && device.right && device.bottom;
    POINT origin{};
    ClientToScreen(msg->hwnd,&origin);
    mlt::TabletFrame* batch = nullptr;
    auto submit = [&]() {
        SDL_Event event{};
        event.type = platform->pen_history_event;
        event.user.windowID = platform->window_id;
        event.user.data1 = batch;
        if (!SDL_PushEvent(&event)) SDL_free(batch);
        batch = nullptr;
    };
    // Index zero is the current message, already delivered by SDL.
    while (count > 1) {
        const auto& pen = history[--count];
        const auto& info = pen.pointerInfo;
        if (!(info.pointerFlags & POINTER_FLAG_INCONTACT) || (pen.penFlags & PEN_FLAG_BARREL)) continue;
        if (!batch) {
            batch = static_cast<mlt::TabletFrame*>(SDL_calloc(1,sizeof(mlt::TabletFrame)));
            if (!batch) break;
        }
        auto& sample = batch->points[batch->count++];
        if (raw) {
            float u = float(info.ptHimetricLocationRaw.x)/device.right;
            float v = float(info.ptHimetricLocationRaw.y)/device.bottom;
            sample.x = int(display.left + u*(display.right-display.left) - origin.x);
            sample.y = int(display.top + v*(display.bottom-display.top) - origin.y);
        } else {
            sample.x = info.ptPixelLocation.x-origin.x;
            sample.y = info.ptPixelLocation.y-origin.y;
        }
        sample.pressure = (pen.penMask & PEN_MASK_PRESSURE) ? pen.pressure/1024.f : 1.f;
        float x = float(pen.tiltX), y = float(pen.tiltY);
        if ((pen.penMask & PEN_MASK_TILT_X) && (pen.penMask & PEN_MASK_TILT_Y) && x*x+y*y > 25.f) {
            sample.has_tilt = true;
            sample.tilt_degrees = atan2f(y,x)*57.29578f;
        }
        if (batch->count == mlt::TabletFrame::capacity) submit();
    }
    if (batch) submit();
    SDL_free(history);
    return true;
}

static void
pen_history_init(PlatformState* platform)
{
    load_pointer_api();
    if (!ink_GetPointerType || !ink_GetPointerPenInfo || !ink_GetPointerPenInfoHistory) return;
    pen_device_rects = (PointerRectsProc*)GetProcAddress(GetModuleHandleA("user32.dll"),"GetPointerDeviceRects");
    platform->pen_history_event = SDL_RegisterEvents(1);
    if (platform->pen_history_event) SDL_SetWindowsMessageHook(pen_history_message,platform);
}

static void
pen_history_deinit(PlatformState* platform)
{
    Uint32 type = platform->pen_history_event;
    if (!type) return;
    SDL_Event event;
    while (SDL_PeepEvents(&event,1,SDL_GETEVENT,type,type)==1) SDL_free(event.user.data1);
    platform->pen_history_event = 0;
}
