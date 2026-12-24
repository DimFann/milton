// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license


#include "platform.h"

#include "memory.h"
#include <SDL3/SDL_system.h>
#include <dxgi1_4.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>

extern "C" {

static FILE* g_win32_logfile;
static HWND g_win32_window;
static bool wintab_active = false;
static void ink_init(HWND hwnd);
static bool SDLCALL legacy_message(void*, MSG*);
static void ink_deinit();

struct PlatformSpecific
{
    HWND    hwnd;
    WinDpiApi* win_dpi_api;
};

#define LOAD_DLL_PROC(dll, name) name##Proc* name = (name##Proc*)GetProcAddress(dll, #name);


// Stub functions
SET_PROCESS_DPI_AWARENESS_PROC(  SetProcessDpiAwarenessStub  )
{
    return 0;
}
GET_DPI_FOR_MONITOR_PROC( GetDpiForMonitorStub )
{
    *dpiX = 96;
    *dpiY = 96;
    return 0;
}

void
platform_init(PlatformState* platform, SDL_Window* window)
{
    platform->specific = (PlatformSpecific*)platform_allocate(sizeof(PlatformSpecific));
    platform->specific->win_dpi_api = (WinDpiApi*)mlt_calloc(1, sizeof(WinDpiApi), "Setup");
    win_load_dpi_api(platform->specific->win_dpi_api);

    platform->specific->win_dpi_api->SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);


    // Handle the case where the window was too big for the screen.
    HWND hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    g_win32_window = hwnd;
    // TODO: Fullscreen
    // if (!is_fullscreen) {
    {
        RECT res_rect;
        RECT win_rect;
        HWND dhwnd = GetDesktopWindow();
        GetWindowRect(dhwnd, &res_rect);
        GetClientRect(hwnd, &win_rect);

        platform->specific->hwnd = hwnd;

        i32 snap_threshold = 300;
        if (win_rect.right != platform->width
            || win_rect.bottom != platform->height
            // Also maximize if the size is large enough to "snap"
            || (win_rect.right + snap_threshold >= res_rect.right
                && win_rect.left + snap_threshold >= res_rect.left)
            || win_rect.left < 0
            || win_rect.top < 0) {
            // Our prefs weren't right. Let's maximize.

            SetWindowPos(hwnd, HWND_TOP, 20, 20, win_rect.right - 20, win_rect.bottom - 20, SWP_SHOWWINDOW);
            ShowWindow(hwnd, SW_MAXIMIZE);
            // Load the saved camera and preview at the final client size.
            // SDL delivers the queued resize events only after milton_init.
            if ( GetClientRect(hwnd, &win_rect) && win_rect.right > 0 && win_rect.bottom > 0 ) {
                platform->width = win_rect.right;
                platform->height = win_rect.bottom;
            }
        }
    }
    if (!platform->legacy_tablet) return;
    // Load EasyTab
    EasyTabResult easytab_res = EasyTab_Load(platform->specific->hwnd);
    if (easytab_res != EASYTAB_OK) {
        milton_log("EasyTab failed to load. Code %d\n", easytab_res);
    }
    ink_init(hwnd);
    SDL_SetWindowsMessageHook(legacy_message, platform);

}

void
platform_deinit(PlatformState* platform)
{
    ink_deinit();
    EasyTab_Unload();
    g_win32_window = NULL;
}

int
platform_titlebar_height(PlatformState* p)
{
    HWND window = p->specific->hwnd;
    TITLEBARINFO ti = {};

    ti.cbSize = sizeof(TITLEBARINFO);

    GetTitleBarInfo(window, &ti);

    int height = ti.rcTitleBar.bottom - ti.rcTitleBar.top;

    return height;
}

void
platform_setup_cursor(Arena* arena, PlatformState* platform)
{
    {  // Load icon (Win32)
        int si = sizeof(HICON);
        HINSTANCE handle = GetModuleHandle(nullptr);
        PATH_CHAR icopath[MAX_PATH] = L"milton_icon.ico";
        platform_fname_at_exe(icopath, MAX_PATH);
        HICON icon = (HICON)LoadImageW(NULL, icopath, IMAGE_ICON, /*W*/0, /*H*/0,
                                       LR_LOADFROMFILE | LR_DEFAULTSIZE | LR_SHARED);
        if ( icon != NULL ) {
            SendMessage(platform->specific->hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
        }
    }

    // Setup hardware cursor.

#if MILTON_HARDWARE_BRUSH_CURSOR
    {  // Set brush HW cursor
        milton_log("Setting up hardware cursor.\n");
        size_t w = (size_t)GetSystemMetrics(SM_CXCURSOR);
        size_t h = (size_t)GetSystemMetrics(SM_CYCURSOR);

        size_t arr_sz = (w*h+7) / 8;

        char* andmask = arena_alloc_array(arena, arr_sz, char);
        char* xormask = arena_alloc_array(arena, arr_sz, char);

        i32 counter = 0;
        {
            size_t cx = w/2;
            size_t cy = h/2;
            for ( size_t j = 0; j < h; ++j ) {
                for ( size_t i = 0; i < w; ++i ) {
                    size_t dist = (i-cx)*(i-cx) + (j-cy)*(j-cy);

                    // 32x32 default;
                    i64 girth = 3; // girth of cursor in pixels
                    size_t radius = 8;
                    if ( w == 32 && h == 32 ) {
                        // 32x32
                    }
                    else if ( w == 64 && h == 64 ) {
                        girth *= 2;
                        radius *= 2;
                    }
                    else {
                        milton_log("WARNING: Got an unexpected cursor size of %dx%d. Using 32x32 and hoping for the best.\n", w, h);
                        w = 32;
                        h = 32;
                        cx = 16;
                        cy = 16;
                    }
                    i64 diff        = (i64)(dist - SQUARE(radius));
                    b32 in_white = diff < SQUARE(girth-0.5f) && diff > -SQUARE(girth-0.5f);
                    diff = (i64)(dist - SQUARE(radius+1));
                    b32 in_black = diff < SQUARE(girth) && diff > -SQUARE(girth);

                    size_t idx = j*w + i;

                    size_t ai = idx / 8;
                    size_t bi = idx % 8;

                    // This code block for windows CreateCursor
#if 0
                    if (incircle &&
                        // Cross-hair effect. Only pixels inside half-radius bands get drawn.
                        (i > cx-radius/2 && i < cx+radius/2 || j > cy-radius/2 && j < cy+radius/2))
                    {
                        if (toggle_black)
                        {
                            xormask[ai] |= (1 << (7 - bi));
                        }
                        else
                        {
                            xormask[ai] &= ~(1 << (7 - bi));
                            xormask[ai] &= ~(1 << (7 - bi));
                        }
                        toggle_black = !toggle_black;
                    }
                    else
                    {
                        andmask[ai] |= (1 << (7 - bi));
                    }
#endif
                    // SDL code block
                    if ( in_white ) {
                        // Cross-hair effect. Only pixels inside half-radius bands get drawn.
                        /* (i > cx-radius/2 && i < cx+radius/2 || j > cy-radius/2 && j < cy+radius/2)) */
                        andmask[ai] &= ~(1 << (7 - bi));  // White
                        xormask[ai] |= (1 << (7 - bi));
                    }
                    else if ( in_black ) {
                        xormask[ai] |= (1 << (7 - bi));  // Black
                        andmask[ai] |= (1 << (7 - bi));

                    }
                    else {
                        andmask[ai] &= ~(1 << (7 - bi));     // Transparent
                        xormask[ai] &= ~(1 << (7 - bi));
                    }
                }
            }
        }
        //platform->hcursor = CreateCursor(/*HINSTANCE*/ 0,
        //                                      /*xHotSpot*/(int)(w/2),
        //                                      /*yHotSpot*/(int)(h/2),
        //                                      /* nWidth */(int)w,
        //                                      /* nHeight */(int)h,
        //                                      (VOID*)andmask,
        //                                      (VOID*)xormask);

        platform->cursor_brush = SDL_CreateCursor((Uint8*)andmask,
                                                 (Uint8*)xormask,
                                                 (int)w,
                                                 (int)h,
                                                 /*xHotSpot*/(int)(w/2),
                                                 /*yHotSpot*/(int)(h/2));

    }
    mlt_assert(platform->cursor_brush != NULL);
#endif  // MILTON_HARDWARE_BRUSH_CURSOR
}

// Windows Ink (WM_POINTER) feeds the same EasyTab state as Wintab.
typedef BOOL (WINAPI GetPointerTypeProc)(UINT32, POINTER_INPUT_TYPE*);
typedef BOOL (WINAPI GetPointerPenInfoProc)(UINT32, POINTER_PEN_INFO*);
typedef BOOL (WINAPI GetPointerPenInfoHistoryProc)(UINT32, UINT32*, POINTER_PEN_INFO*);

static GetPointerTypeProc*           ink_GetPointerType = NULL;
static GetPointerPenInfoProc*        ink_GetPointerPenInfo = NULL;
static GetPointerPenInfoHistoryProc* ink_GetPointerPenInfoHistory = NULL;
static Uint32 ink_event_type = 0;

struct InkEvent
{
    UINT message;
    POINTER_PEN_INFO latest;
    v2i position;
    int count;
    struct {
        POINT position;
        f32 pressure;
        f32 tilt_x, tilt_y;
        b32 tilt_valid;
    } samples[EASYTAB_PACKETQUEUE_SIZE];
};

static void
ink_collect_samples(InkEvent* batch, HWND hwnd, const POINTER_PEN_INFO* history, UINT32 count)
{
    // Windows returns newest first. Only in-contact samples belong to the stroke,
    // including any moves coalesced with the pen-up message.
    while ( count > 0 ) {
        const POINTER_PEN_INFO& pen = history[--count];
        if ( !(pen.pointerInfo.pointerFlags & POINTER_FLAG_INCONTACT)
             || (pen.penFlags & PEN_FLAG_BARREL) ) {
            continue;
        }
        POINT p = pen.pointerInfo.ptPixelLocation;
        ScreenToClient(hwnd, &p);
        auto& sample = batch->samples[batch->count++];
        sample.position = p;
        sample.pressure = (pen.penMask & PEN_MASK_PRESSURE) ? (f32)pen.pressure / 1024.0f : 1.0f;
        sample.tilt_x = (f32)pen.tiltX;
        sample.tilt_y = (f32)pen.tiltY;
        sample.tilt_valid = (pen.penMask & PEN_MASK_TILT_X) && (pen.penMask & PEN_MASK_TILT_Y);
    }
}

static void SDLCALL
ink_capture_message(void* userdata, void* window, unsigned int msg, Uint64 wparam, Sint64)
{
    if ( window != userdata || wintab_active ) {
        return;
    }
    switch ( msg ) {
        case WM_POINTERENTER:
        case WM_POINTERLEAVE:
        case WM_POINTERDOWN:
        case WM_POINTERUP:
        case WM_POINTERUPDATE: break;
        default: return;
    }

    UINT32 id = GET_POINTERID_WPARAM(wparam);
    POINTER_INPUT_TYPE type = PT_POINTER;
    if ( !ink_GetPointerType(id, &type) || type != PT_PEN ) {
        return;
    }
    POINTER_PEN_INFO pen = {};
    if ( !ink_GetPointerPenInfo(id, &pen) ) {
        milton_log("GetPointerPenInfo failed: %lu\n", GetLastError());
        return;
    }

    InkEvent* batch = (InkEvent*)malloc(sizeof(InkEvent));
    if ( !batch ) {
        milton_log("Could not allocate Windows Ink event\n");
        return;
    }
    HWND hwnd = (HWND)window;
    batch->message = msg;
    batch->latest = pen;
    batch->count = 0;
    POINT p = pen.pointerInfo.ptPixelLocation;
    ScreenToClient(hwnd, &p);
    batch->position = v2i{p.x, p.y};

    // The history is tied to the native message, not the later SDL_SYSWMEVENT.
    // Capture it before SDL retrieves another Windows message.
    POINTER_PEN_INFO history[EASYTAB_PACKETQUEUE_SIZE];
    UINT32 count = EASYTAB_PACKETQUEUE_SIZE;
    bool have_history = false;
    if ( (msg == WM_POINTERUPDATE || msg == WM_POINTERUP) && pen.pointerInfo.historyCount > 1
         && ink_GetPointerPenInfoHistory ) {
        have_history = ink_GetPointerPenInfoHistory(id, &count, history);
        if ( have_history ) {
            ink_collect_samples(batch, hwnd, history, min(count, (UINT32)EASYTAB_PACKETQUEUE_SIZE));
        } else {
            milton_log("GetPointerPenInfoHistory failed: %lu\n", GetLastError());
        }
    }
    if ( !have_history && msg != WM_POINTERUP && msg != WM_POINTERLEAVE ) {
        ink_collect_samples(batch, hwnd, &pen, 1);
    }

    SDL_Event event = {};
    event.type = ink_event_type;
    event.user.data1 = batch;
    if ( SDL_PushEvent(&event) != 1 ) {
        milton_log("Could not queue Windows Ink event: %s\n", SDL_GetError());
        free(batch);
    }
}

static bool SDLCALL
legacy_message(void* data, MSG* msg)
{
    auto* platform = (PlatformState*)data;
    HWND hwnd = platform->specific->hwnd;
    if (msg->hwnd != hwnd) return true;
    if (ink_event_type) ink_capture_message(hwnd, hwnd, msg->message, msg->wParam, msg->lParam);
    if (EasyTab && EasyTab->Dll && msg->message >= WT_PACKET && msg->message < WT_PACKET + 16) {
        SDL_Event event = {};
        event.type = platform->legacy_event;
        event.user.code = msg->message;
        event.user.data1 = (void*)msg->wParam;
        event.user.data2 = (void*)msg->lParam;
        SDL_PushEvent(&event);
    }
    return true;
}

static void
ink_init(HWND hwnd)
{
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if ( user32 ) {
        ink_GetPointerType = (GetPointerTypeProc*)GetProcAddress(user32, "GetPointerType");
        ink_GetPointerPenInfo = (GetPointerPenInfoProc*)GetProcAddress(user32, "GetPointerPenInfo");
        ink_GetPointerPenInfoHistory = (GetPointerPenInfoHistoryProc*)GetProcAddress(user32, "GetPointerPenInfoHistory");
    }
    if ( !ink_GetPointerType || !ink_GetPointerPenInfo ) {
        return;
    }
    ink_event_type = SDL_RegisterEvents(1);
    if ( ink_event_type == 0 ) {
        milton_log("Could not register Windows Ink events: %s\n", SDL_GetError());
        return;
    }
    // Wintab may not have loaded; Ink still needs the shared state.
    if ( !EasyTab ) {
        EasyTab = (EasyTabInfo*)calloc(1, sizeof(EasyTabInfo));
    }
    if ( !EasyTab ) {
        milton_log("Could not allocate Windows Ink state\n");
    }
}

static void
ink_deinit()
{
    SDL_SetWindowsMessageHook(NULL, NULL);
    if ( ink_event_type != 0 ) {
        SDL_Event event;
        while ( SDL_PeepEvents(&event, 1, SDL_GETEVENT, ink_event_type, ink_event_type) == 1 ) {
            free(event.user.data1);
        }
        ink_event_type = 0;
    }
}

bool
platform_is_ink_event(const SDL_Event& event)
{
    return event.type == ink_event_type;
}

bool
platform_ink_in_proximity()
{
    return !wintab_active && EasyTab && EasyTab->PenInProximity;
}

EasyTabResult
platform_handle_ink_event(const SDL_Event& event, v2i* position)
{
    InkEvent* batch = (InkEvent*)event.user.data1;
    if ( wintab_active ) {
        free(batch);
        return EASYTAB_EVENT_NOT_HANDLED;
    }

    const POINTER_PEN_INFO& pen = batch->latest;
    UINT msg = batch->message;

    POINTER_FLAGS flags = pen.pointerInfo.pointerFlags;
    b32 in_range = (flags & POINTER_FLAG_INRANGE) != 0 && msg != WM_POINTERLEAVE;
    b32 touching = in_range && (flags & POINTER_FLAG_INCONTACT) != 0 && msg != WM_POINTERUP;

    EasyTab->PenInProximity = in_range ? EASYTAB_TRUE : EASYTAB_FALSE;

    EasyTab->Buttons = 0;
    if ( touching ) { EasyTab->Buttons |= EasyTab_Buttons_Pen_Touch; }
    if ( pen.penFlags & PEN_FLAG_BARREL ) { EasyTab->Buttons |= EasyTab_Buttons_Pen_Lower; }

    // Eraser end of the pen maps to negative altitude (see the pen/eraser switch in the main loop).
    EasyTab->Orientation.Altitude = (pen.penFlags & PEN_FLAG_INVERTED) ? -1 : 1;
    if ( pen.penMask & PEN_MASK_ROTATION ) { EasyTab->Orientation.Twist = (int32_t)pen.rotation; }

    *position = batch->position;
    EasyTab->NumPackets = batch->count;
    for ( int i = 0; i < batch->count; ++i ) {
        EasyTab->PosX[i] = batch->samples[i].position.x;
        EasyTab->PosY[i] = batch->samples[i].position.y;
        EasyTab->Pressure[i] = batch->samples[i].pressure;
        f32 tx = batch->samples[i].tilt_x, ty = batch->samples[i].tilt_y;
        if ( batch->samples[i].tilt_valid && tx * tx + ty * ty > 25.0f ) {
            EasyTab->TiltAngleDeg = atan2f(ty, tx) * 180.0f / 3.14159265f;
            EasyTab->TiltValid = 1;
        }
        EasyTab->PacketTiltAngle[i] = EasyTab->TiltAngleDeg;
        EasyTab->PacketTiltValid[i] = EasyTab->TiltValid;
    }
    if ( (pen.penMask & PEN_MASK_TILT_X) && (pen.penMask & PEN_MASK_TILT_Y) ) {
        f32 tx = (f32)pen.tiltX, ty = (f32)pen.tiltY;
        if ( tx * tx + ty * ty > 25.0f ) {
            EasyTab->TiltAngleDeg = atan2f(ty, tx) * 180.0f / 3.14159265f;
            EasyTab->TiltValid = 1;
        }
    }
    free(batch);
    return EASYTAB_OK;
}

EasyTabResult
platform_handle_sysevent(PlatformState* platform, const SDL_Event& native_event)
{
    EasyTabResult res = EASYTAB_EVENT_NOT_HANDLED;
    if ( !EasyTab ) {
        return res;
    }
    // Wintab handler dereferences its function table, so only call it with it loaded.
    if ( EasyTab->Dll == NULL ) {
        return EASYTAB_EVENT_NOT_HANDLED;
    }
    res = EasyTab_HandleEvent(platform->specific->hwnd,
                              native_event.user.code,
                              (LPARAM)native_event.user.data2,
                              (WPARAM)native_event.user.data1);
    if ( res == EASYTAB_OK && native_event.user.code == WT_PACKET ) {
        wintab_active = true;  // Real Wintab data is flowing; stop listening to Windows Ink.
    }
    return res;
}

void
platform_event_tick()
{
}

void*
platform_get_gl_proc(char* name)
{
    void* func = NULL;
    func = (void*)wglGetProcAddress(name);
    if ( func == NULL )  {
        static HMODULE dll_handle = LoadLibraryA("OpenGL32.dll");
        if (dll_handle) {
            func = (void*)GetProcAddress(dll_handle, name);
        }

        if (func) {
            milton_log("Loaded %s from OpenGL32.dll\n", name);
        }
        else {
            static const sz msglen = 128;
            char msg[msglen] = {};
            snprintf(msg, msglen, loc(TXT_fatal_gl_symbol), name);
            milton_log("%s",msg);
            milton_die_gracefully(msg);
        }
    }
    else {
        milton_log("Loaded %s rom WGL\n", name);
    }
    return func;
}

void
win_load_dpi_api(WinDpiApi* api) {
    HMODULE shcore = LoadLibrary("Shcore.dll");
    api->GetDpiForMonitor = GetDpiForMonitorStub;
    api->SetProcessDpiAwareness = SetProcessDpiAwarenessStub;
    if (shcore) {
        LOAD_DLL_PROC(shcore, GetDpiForMonitor);
        LOAD_DLL_PROC(shcore, SetProcessDpiAwareness);

        if (GetDpiForMonitor) {
            api->GetDpiForMonitor = GetDpiForMonitor;
        }
        if (SetProcessDpiAwareness) {
            api->SetProcessDpiAwareness = SetProcessDpiAwareness;
        }
    }
}

int
_path_snprintf(PATH_CHAR* buffer, size_t count, const PATH_CHAR* format, ...)
{
    va_list args;
    mlt_assert (format != NULL);
    va_start(args, format);

#pragma warning(push)
#pragma warning(disable:4774)
    int result = _snwprintf(buffer,
                            count,
                            format,
                            args);
#pragma warning(pop)
    return result;

}

FILE*
platform_fopen(const PATH_CHAR* fname, const PATH_CHAR* mode)
{
    FILE* fd = _wfopen(fname, mode);
    return fd;
}

void*
platform_allocate(size_t size)
{
    void* result = VirtualAlloc(NULL,
                                (size),
                                MEM_COMMIT | MEM_RESERVE,
                                PAGE_READWRITE);
    return result;
}

void
platform_deallocate_internal(void** pointer)
{
    mlt_assert(*pointer);
    VirtualFree(*pointer, 0, MEM_RELEASE);
    *pointer = NULL;
}

void
win32_debug_output(char* str)
{
    if ( g_win32_logfile ) {
        fputs(str, g_win32_logfile);
        fflush(g_win32_logfile);  // Make sure output is written in case of a crash.
    }
}

float
platform_ui_scale(PlatformState* p)
{
    WinDpiApi* api = p->specific->win_dpi_api;
    HMONITOR hmon = MonitorFromWindow(p->specific->hwnd, MONITOR_DEFAULTTONEAREST);
    UINT dpix = 96;
    UINT dpiy = dpix;
    api->GetDpiForMonitor(hmon, MDT_EFFECTIVE_DPI, &dpix, &dpiy);

    float scale = dpix / 96.0;
    return scale;
}

void    platform_point_to_pixel(PlatformState* ps, v2l* inout)
{

}

void    platform_point_to_pixel_i(PlatformState* ps, v2i* inout)
{

}

void    platform_pixel_to_point(PlatformState* ps, v2l* inout)
{

}

void
win32_log(const char *format, ...)
{
    va_list args;
    va_start(args, format);

    win32_log_args(format, args);

    va_end(args);
}

void
win32_log_args(const char* format, va_list args)
{
    char message[ 4096 ];

    int num_bytes_written = 0;

    mlt_assert (format != NULL);

    num_bytes_written = _vsnprintf(message, sizeof( message ) - 1, format, args);

    if ( num_bytes_written > 0 ) {
        #if WIN32_DEBUGGER_OUTPUT
        OutputDebugStringA(message);
        #endif

        win32_debug_output(message);
    }
}

void
milton_fatal(const char* message)
{
    milton_log("*** [FATAL] ***: \n\t");
    milton_log("%s\n", message);
#if !defined(TESTING)
    wchar_t body[2048] = {}, title[128] = {};
    MultiByteToWideChar(CP_UTF8,0,message,-1,body,array_count(body));
    MultiByteToWideChar(CP_UTF8,0,loc(TXT_fatal_title),-1,title,array_count(title));
    MessageBoxW(g_win32_window,body,title,MB_OK | MB_ICONERROR);
#endif
    exit(EXIT_FAILURE);
}

void
milton_die_gracefully(char* message)
{
    milton_fatal(message);
}
