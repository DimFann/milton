// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license


#include "platform.h"

#include "memory.h"
#include <SDL_system.h>
#include <dxgi1_4.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>

extern "C" {

static FILE* g_win32_logfile;
static HWND g_win32_window;
static bool wintab_active = false;
static void ink_init(HWND hwnd);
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
platform_init(PlatformState* platform, SDL_SysWMinfo* sysinfo)
{
    platform->specific = (PlatformSpecific*)platform_allocate(sizeof(PlatformSpecific));
    platform->specific->win_dpi_api = (WinDpiApi*)mlt_calloc(1, sizeof(WinDpiApi), "Setup");
    win_load_dpi_api(platform->specific->win_dpi_api);

    platform->specific->win_dpi_api->SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);

    mlt_assert(sysinfo->subsystem == SDL_SYSWM_WINDOWS);

    // Handle the case where the window was too big for the screen.
    HWND hwnd = sysinfo->info.win.window;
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
            platform->width = win_rect.right - 20;
            platform->height = win_rect.bottom - 20;
            ShowWindow(hwnd, SW_MAXIMIZE);
        }
    }
    // Load EasyTab
    EasyTabResult easytab_res = EasyTab_Load(platform->specific->hwnd);
    if (easytab_res != EASYTAB_OK) {
        milton_log("EasyTab failed to load. Code %d\n", easytab_res);
    }
    ink_init(hwnd);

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
static Uint32 ink_event_type = (Uint32)-1;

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
    if ( ink_event_type == (Uint32)-1 ) {
        milton_log("Could not register Windows Ink events: %s\n", SDL_GetError());
        return;
    }
    // Wintab may not have loaded; Ink still needs the shared state.
    if ( !EasyTab ) {
        EasyTab = (EasyTabInfo*)calloc(1, sizeof(EasyTabInfo));
    }
    if ( EasyTab ) {
        SDL_SetWindowsMessageHook(ink_capture_message, hwnd);
    } else {
        milton_log("Could not allocate Windows Ink state\n");
    }
}

static void
ink_deinit()
{
    SDL_SetWindowsMessageHook(NULL, NULL);
    if ( ink_event_type != (Uint32)-1 ) {
        SDL_Event event;
        while ( SDL_PeepEvents(&event, 1, SDL_GETEVENT, ink_event_type, ink_event_type) == 1 ) {
            free(event.user.data1);
        }
        ink_event_type = (Uint32)-1;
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
platform_handle_sysevent(PlatformState* platform, SDL_SysWMEvent* sysevent)
{
    EasyTabResult res = EASYTAB_EVENT_NOT_HANDLED;
    mlt_assert(sysevent->msg->subsystem == SDL_SYSWM_WINDOWS);
    if ( !EasyTab ) {
        return res;
    }
    // Wintab handler dereferences its function table, so only call it with it loaded.
    if ( EasyTab->Dll == NULL ) {
        return EASYTAB_EVENT_NOT_HANDLED;
    }
    res = EasyTab_HandleEvent(sysevent->msg->msg.win.hwnd,
                              sysevent->msg->msg.win.msg,
                              sysevent->msg->msg.win.lParam,
                              sysevent->msg->msg.win.wParam);
    if ( res == EASYTAB_OK && sysevent->msg->msg.win.msg == WT_PACKET ) {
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
            snprintf(msg, msglen, "Could not load function %s\nYour GPU does not support Milton :(", name);
            milton_log(msg);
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
win32_log(char *format, ...)
{
    va_list args;
    va_start(args, format);

    win32_log_args(format, args);

    va_end(args);
}

void
win32_log_args(char* format, va_list args)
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
milton_fatal(char* message)
{
    milton_log("*** [FATAL] ***: \n\t");
    milton_log(message);
    exit(EXIT_FAILURE);
}

void
milton_die_gracefully(char* message)
{
    platform_dialog(message, "Fatal Error");
    exit(EXIT_FAILURE);
}

static PATH_CHAR* win32_filter_strings_image =
    L"PNG file\0" L"*.png\0"
    L"JPEG file\0" L"*.jpg\0"
    L"\0";

static PATH_CHAR* win32_filter_strings_milton =
    L"MLT file\0" L"*.mlt\0"
    L"\0";

static PATH_CHAR* win32_filter_strings_avi =
    L"AVI video\0" L"*.avi\0"
    L"\0";
static PATH_CHAR* win32_filter_strings_mp4 =
    L"MP4 video\0" L"*.mp4\0"
    L"\0";
static PATH_CHAR* win32_filter_strings_webm =
    L"WebM video\0" L"*.webm\0"
    L"\0";

void
win32_set_OFN_filter(OPENFILENAMEW* ofn, FileKind kind)
{
#pragma warning(push)
#pragma warning(disable:4061)
    switch( kind ) {
    case FileKind_IMAGE: {
        ofn->lpstrFilter = (LPCWSTR)win32_filter_strings_image;
        ofn->lpstrDefExt = L"jpg";
    } break;
    case FileKind_MILTON_CANVAS: {
        ofn->lpstrFilter = (LPCWSTR)win32_filter_strings_milton;
        ofn->lpstrDefExt = L"mlt";
    } break;
    case FileKind_VIDEO_AVI: {
        ofn->lpstrFilter = (LPCWSTR)win32_filter_strings_avi;
        ofn->lpstrDefExt = L"avi";
    } break;
    case FileKind_VIDEO_MP4: {
        ofn->lpstrFilter = (LPCWSTR)win32_filter_strings_mp4;
        ofn->lpstrDefExt = L"mp4";
    } break;
    case FileKind_VIDEO_WEBM: {
        ofn->lpstrFilter = (LPCWSTR)win32_filter_strings_webm;
        ofn->lpstrDefExt = L"webm";
    } break;
    default: {
        milton_die_gracefully("Invalid filter in Open File Dialog.");
    } break;
    }
#pragma warning(pop)
}

static HWND
win32_prepare_dialog()
{
    platform_cursor_show();
    // A dialog opened on pen-down must not inherit SDL's mouse capture.
    if ( g_win32_window && SDL_CaptureMouse(SDL_FALSE) != 0 ) {
        milton_log("Could not release mouse capture before dialog: %s\n", SDL_GetError());
    }
    return g_win32_window;
}

PATH_CHAR*
platform_save_dialog(FileKind kind)
{
    HWND owner = win32_prepare_dialog();
    PATH_CHAR* save_filename = (PATH_CHAR*)mlt_calloc(1, MAX_PATH*sizeof(PATH_CHAR), "Strings");

    OPENFILENAMEW ofn = {};

    ofn.lStructSize = sizeof(OPENFILENAME);
    ofn.hwndOwner = owner;
    //ofn.hInstance;
    win32_set_OFN_filter(&ofn, kind);
    ofn.lpstrFile = save_filename;
    ofn.nMaxFile = MAX_PATH;
    /* ofn.lpstrInitialDir; */
    /* ofn.lpstrTitle; */
    //ofn.Flags = OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT;
    ofn.Flags = OFN_OVERWRITEPROMPT;
    /* ofn.nFileOffset; */
    /* ofn.nFileExtension; */
    //ofn.lpstrDefExt = "jpg";
    /* ofn.lCustData; */
    /* ofn.lpfnHook; */
    /* ofn.lpTemplateName; */

    if ( kind == FileKind_MILTON_CANVAS ) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        swprintf(save_filename, MAX_PATH, L"%04d%02d%02d_%02d%02d%02d.mlt",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    }

    b32 ok = GetSaveFileNameW(&ofn);

    if ( !ok ) {
        mlt_free(save_filename, "Strings");
        return NULL;
    }
    return save_filename;
}

PATH_CHAR*
platform_open_dialog(FileKind kind)
{
    HWND owner = win32_prepare_dialog();
    OPENFILENAMEW ofn = {};

    PATH_CHAR* fname = (PATH_CHAR*)mlt_calloc(MAX_PATH, sizeof(PATH_CHAR), "Strings");

    ofn.lStructSize = sizeof(OPENFILENAME);
    ofn.hwndOwner = owner;
    win32_set_OFN_filter(&ofn, kind);
    ofn.lpstrFile = fname;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST;

    b32 ok = GetOpenFileNameW(&ofn);
    if ( ok == false ) {
        mlt_free(fname, "Strings");
        milton_log("[ERROR] could not open file! Error is %d\n", CommDlgExtendedError());
        return NULL;
    }
    return fname;
}

b32
platform_dialog_yesno(char* info, char* title)
{
    HWND owner = win32_prepare_dialog();
    i32 yes = MessageBoxA(owner, //_In_opt_ HWND    hWnd,
                          (LPCSTR)info, // _In_opt_ LPCTSTR lpText,
                          (LPCSTR)title,// _In_opt_ LPCTSTR lpCaption,
                          MB_YESNO//_In_     UINT    uType
                         );
    return yes == IDYES;
}

YesNoCancelAnswer
platform_dialog_yesnocancel(char* info, char* title)
{
    HWND owner = win32_prepare_dialog();
    i32 answer = MessageBoxA(owner, //_In_opt_ HWND    hWnd,
                             (LPCSTR)info, // _In_opt_ LPCTSTR lpText,
                             (LPCSTR)title,// _In_opt_ LPCTSTR lpCaption,
                             MB_YESNOCANCEL//_In_     UINT    uType
                            );
    if ( answer == IDYES )
        return YesNoCancelAnswer::YES_;
    if ( answer == IDNO )
        return YesNoCancelAnswer::NO_;
    return YesNoCancelAnswer::CANCEL_;
}

void
platform_dialog(char* info, char* title)
{
    HWND owner = win32_prepare_dialog();
    MessageBoxA( owner, //_In_opt_ HWND    hWnd,
                 (LPCSTR)info, // _In_opt_ LPCTSTR lpText,
                 (LPCSTR)title,// _In_opt_ LPCTSTR lpCaption,
                 MB_OK//_In_     UINT    uType
               );
}

void
platform_fname_at_exe(PATH_CHAR* fname, size_t len)
{
    PATH_CHAR* tmp = (PATH_CHAR*)mlt_calloc(1, len, "Strings");  // store the fname here
    PATH_STRCPY(tmp, fname);

    DWORD path_len = GetModuleFileNameW(NULL, fname, (DWORD)len);
    if (path_len > len)
    {
        milton_die_gracefully("Milton's install directory has a path that is too long.");
    }

    {  // Remove the exe name
        PATH_CHAR* last_slash = fname;
        for ( PATH_CHAR* iter = fname;
              *iter != '\0';
              ++iter ) {
            if ( *iter == '\\' ) {
                last_slash = iter;
            }
        }
        *(last_slash+1) = '\0';
    }

    PATH_STRCAT(fname, tmp);
    mlt_free(tmp, "Strings");

}

b32
platform_delete_file_at_config(PATH_CHAR* fname, int error_tolerance)
{
    b32 ok = true;
    PATH_CHAR* full = (PATH_CHAR*)mlt_calloc(MAX_PATH, sizeof(*full), "Strings");
    PATH_STRNCPY(full, fname, MAX_PATH);
    platform_fname_at_config(full, MAX_PATH);
    int r = DeleteFileW(full);
    if ( r == 0 ) {
        ok = false;

        int err = (int)GetLastError();
        if ( (error_tolerance&DeleteErrorTolerance_OK_NOT_EXIST) &&
             err == ERROR_FILE_NOT_FOUND ) {
            ok = true;
        }
    }
    mlt_free(full, "Strings");
    return ok;
}

void
win32_print_error(int err)
{
#pragma warning (push,0)
    LPTSTR error_text = NULL;

    FormatMessage(
                  // use system message tables to retrieve error text
                  FORMAT_MESSAGE_FROM_SYSTEM
                  // allocate buffer on local heap for error text
                  |FORMAT_MESSAGE_ALLOCATE_BUFFER
                  // Important! will fail otherwise, since we're not
                  // (and CANNOT) pass insertion parameters
                  |FORMAT_MESSAGE_IGNORE_INSERTS,
                  NULL,    // unused with FORMAT_MESSAGE_FROM_SYSTEM
                  err,
                  MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                  (LPTSTR)&error_text,  // output
                  0, // minimum size for output buffer
                  NULL);   // arguments - see note

    if ( error_text ) {
        milton_log(error_text);
        LocalFree(error_text);
    }
    milton_log("- %d\n", err);
#pragma warning (pop)
}

b32
platform_move_file(PATH_CHAR* src, PATH_CHAR* dest)
{
    b32 ok = MoveFileExW(src, dest, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
    //b32 ok = MoveFileExA(src, dest, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH);
    if (!ok) {
        int err = (int)GetLastError();
        win32_print_error(err);

        BOOL could_delete = DeleteFileW(src);
        if ( could_delete == FALSE ) {
            win32_print_error((int)GetLastError());

        }
    }
    return ok;
}

void
platform_fname_at_config(PATH_CHAR* fname, size_t len)
{
    //PATH_CHAR* base = SDL_GetPrefPath("MiltonPaint", "data");
    WCHAR path[MAX_PATH];
    WCHAR* worg = L"MiltonPaint";
    WCHAR* wapp = L"data";
    size_t new_wpath_len = 0;
    BOOL api_result = FALSE;

    if ( !SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, path)) ) {
        milton_die_gracefully("Couldn't locate our prefpath");
    }

    new_wpath_len = lstrlenW(worg) + lstrlenW(wapp) + lstrlenW(path) + (size_t)3;

    if ( (new_wpath_len + 1) < MAX_PATH ) {
        lstrcatW(path, L"\\");
        lstrcatW(path, worg);

        api_result = CreateDirectoryW(path, NULL);
        if ( api_result == FALSE ) {
            auto last_error = GetLastError();
            if ( last_error != ERROR_ALREADY_EXISTS ) {
                win32_print_error((int)last_error);
                milton_die_gracefully("Unexpected error when getting file name at config directory.");
            }
        }

        lstrcatW(path, L"\\");
        lstrcatW(path, wapp);

        api_result = CreateDirectoryW(path, NULL);
        if ( api_result == FALSE ) {
            auto last_error = GetLastError();
            if ( last_error != ERROR_ALREADY_EXISTS ) {
                win32_print_error((int)last_error);
                milton_die_gracefully("Unexpected error when getting file name at config directory.");
            }
        }

        lstrcatW(path, L"\\");

        PATH_CHAR* tmp = (PATH_CHAR*)mlt_calloc(1, len*sizeof(PATH_CHAR), "Strings");  // store the fname here
        PATH_STRCPY(tmp, fname);
        fname[0] = '\0';
        wcsncat(fname, path, len);
        wcsncat(fname, tmp, len);
        mlt_free(tmp, "Strings");
    }
}

// Delete old milton_tmp files from previous milton versions.
void
win32_cleanup_appdata()
{
    PATH_CHAR fname[MAX_PATH] = {};
    platform_fname_at_config(fname, MAX_PATH);

    PATH_CHAR* base_end = fname + wcslen(fname);

    wcscat((PATH_CHAR*)fname, L"milton_tmp.*.mlt");
    WIN32_FIND_DATAW find_data = {};

    HANDLE hfind = FindFirstFileW(fname, &find_data);
    if ( hfind != INVALID_HANDLE_VALUE ) {
        b32 can_delete = true;
        while ( can_delete ) {
            PATH_CHAR* fn = find_data.cFileName;
            //milton_log("AppData Cleanup: Deleting %s\n", fn);

            *base_end = '\0';

            wcscat(fname, fn);

            BOOL could_delete = DeleteFileW(fname);
            if ( could_delete == FALSE ) {
                win32_print_error((int)GetLastError());
            }
            can_delete = FindNextFileW(hfind, &find_data);
        }
        FindClose(hfind);
    }
}

static v2i
win32_client_to_screen(HWND hwnd, v2i client)
{
    POINT point = { client.x, client.y };
    int res = MapWindowPoints(
        hwnd,
        HWND_DESKTOP,
        &point,
        1
    );

    if (res == 0) {
        // TODO: Handle error
    }

    v2i screen = { point.x, point.y };
    return screen;
}

static v2i
win32_screen_to_client(HWND hwnd, v2i screen)
{
    POINT point = { screen.x, screen.y };
    int res = MapWindowPoints(
        HWND_DESKTOP,
        hwnd,
        &point,
        1
    );

    if (res == 0) {
        // TODO: Handle error
    }

    v2i client = { point.x, point.y };
    return client;
}

void
platform_open_link(char* link)
{
    ShellExecute(NULL, "open", link, NULL, NULL, SW_SHOWNORMAL);
}

static bool
win32_utf8_to_wide(const char* input, wchar_t* output, size_t capacity)
{
    if ( !input || !output || capacity == 0 ) { return false; }
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input, -1, output, (int)capacity);
    if ( count > 0 && (size_t)count <= capacity ) { return true; }
    output[0] = 0;
    return false;
}

b32
platform_ffmpeg_verify(const char* executable_path, char* version, size_t version_size)
{
    if ( version && version_size ) { version[0] = 0; }
    wchar_t executable[MAX_PATH * 2] = {};
    wchar_t command_line[MAX_PATH * 2 + 32] = {};
    if ( !win32_utf8_to_wide(executable_path, executable, array_count(executable))
         || GetFileAttributesW(executable) == INVALID_FILE_ATTRIBUTES
         || swprintf(command_line, array_count(command_line), L"\"%s\" -version", executable) <= 0 ) {
        return false;
    }

    SECURITY_ATTRIBUTES security = {};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE read_pipe = NULL, write_pipe = NULL;
    if ( !CreatePipe(&read_pipe, &write_pipe, &security, 0) ) { return false; }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = write_pipe;
    startup.hStdError = write_pipe;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION process = {};
    b32 ok = CreateProcessW(executable, command_line, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                            NULL, NULL, &startup, &process) != 0;
    CloseHandle(write_pipe);
    if ( !ok ) {
        CloseHandle(read_pipe);
        return false;
    }
    DWORD wait = WaitForSingleObject(process.hProcess, 5000);
    if ( wait != WAIT_OBJECT_0 ) { TerminateProcess(process.hProcess, 1); }
    DWORD exit_code = 1;
    GetExitCodeProcess(process.hProcess, &exit_code);
    char output[4096] = {};
    DWORD read = 0, available = 0;
    if ( PeekNamedPipe(read_pipe, NULL, 0, NULL, &available, NULL) && available > 0 ) {
        ReadFile(read_pipe, output, min(available, (DWORD)sizeof(output) - 1), &read, NULL);
    }
    CloseHandle(read_pipe);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    ok = wait == WAIT_OBJECT_0 && exit_code == 0 && strstr(output, "ffmpeg version") != NULL;
    if ( ok && version && version_size ) {
        char* newline = strpbrk(output, "\r\n");
        if ( newline ) { *newline = 0; }
        strncpy(version, output, version_size - 1);
        version[version_size - 1] = 0;
    }
    return ok;
}

void*
platform_process_start(const char* command)
{
    wchar_t command_utf16[16384] = {};
    wchar_t executable[8192] = {};
    if ( !win32_utf8_to_wide(command, command_utf16, array_count(command_utf16)) ) {
        return NULL;
    }
    wchar_t* end = NULL;
    if ( command_utf16[0] == L'"' ) {
        end = wcschr(command_utf16 + 1, L'"');
        if ( !end ) { return NULL; }
        size_t length = (size_t)(end - command_utf16 - 1);
        if ( length >= array_count(executable) ) { return NULL; }
        wcsncpy(executable, command_utf16 + 1, length);
    } else {
        end = wcschr(command_utf16, L' ');
        size_t length = end ? (size_t)(end - command_utf16) : wcslen(command_utf16);
        if ( length >= array_count(executable) ) { return NULL; }
        wcsncpy(executable, command_utf16, length);
    }
    if ( GetFileAttributesW(executable) == INVALID_FILE_ATTRIBUTES ) { return NULL; }
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION process = {};
    if ( !CreateProcessW(executable, command_utf16, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                         NULL, NULL, &startup, &process) ) {
        return NULL;
    }
    CloseHandle(process.hThread);
    return process.hProcess;
}

b32
platform_process_poll(void* process_, b32* finished, int* exit_code)
{
    HANDLE process = (HANDLE)process_;
    if ( !process ) { return false; }
    DWORD code = STILL_ACTIVE;
    if ( !GetExitCodeProcess(process, &code) ) { return false; }
    *finished = code != STILL_ACTIVE;
    if ( *finished ) {
        *exit_code = (int)code;
        CloseHandle(process);
    }
    return true;
}

void
platform_process_stop(void* process_)
{
    HANDLE process = (HANDLE)process_;
    if ( !process ) { return; }
    TerminateProcess(process, 1);
    WaitForSingleObject(process, 1000);
    CloseHandle(process);
}

WallTime
platform_get_walltime()
{
    WallTime wt = {};
    {
        SYSTEMTIME ST;
        GetLocalTime(&ST);
        wt.h = ST.wHour;
        wt.m = ST.wMinute;
        wt.s = ST.wSecond;
        wt.ms = ST.wMilliseconds;
    }
    return wt;
}

u64
perf_counter()
{
    u64 time = 0;
    LARGE_INTEGER li = {};
    // On XP and higher, this function always succeeds.
    QueryPerformanceCounter(&li);

    time = (u64)li.QuadPart;

    return time;
}

void
platform_system_stats(SystemStats* out)
{
    *out = {};
    out->cpu_percent = out->gpu_percent = out->gpu_app_percent = -1.0f;
    out->vram_used_mb = out->vram_system_used_mb = -1.0;
    const double MB = 1024.0 * 1024.0;
    static wchar_t vram_adapter_tag[64] = {};

    // CPU: delta of system times since the last call.
    {
        static ULARGE_INTEGER prev_idle, prev_kernel, prev_user;
        static bool have_prev = false;
        FILETIME fi, fk, fu;
        if ( GetSystemTimes(&fi, &fk, &fu) ) {
            ULARGE_INTEGER i, k, u;
            i.LowPart = fi.dwLowDateTime; i.HighPart = fi.dwHighDateTime;
            k.LowPart = fk.dwLowDateTime; k.HighPart = fk.dwHighDateTime;
            u.LowPart = fu.dwLowDateTime; u.HighPart = fu.dwHighDateTime;
            if ( have_prev ) {
                double idle = (double)(i.QuadPart - prev_idle.QuadPart);
                double total = (double)((k.QuadPart - prev_kernel.QuadPart) + (u.QuadPart - prev_user.QuadPart));
                if ( total > 0 ) { out->cpu_percent = (float)(100.0 * (total - idle) / total); }
            }
            prev_idle = i; prev_kernel = k; prev_user = u;
            have_prev = true;
        }
    }

    // RAM
    {
        PROCESS_MEMORY_COUNTERS pmc = {};
        pmc.cb = sizeof(pmc);
        if ( GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)) ) {
            out->ram_used_mb = (double)pmc.WorkingSetSize / MB;
        }
        MEMORYSTATUSEX ms = {};
        ms.dwLength = sizeof(ms);
        if ( GlobalMemoryStatusEx(&ms) ) {
            out->ram_total_mb = (double)ms.ullTotalPhys / MB;
            out->ram_system_used_mb = (double)(ms.ullTotalPhys - ms.ullAvailPhys) / MB;
        }
    }

    // VRAM via DXGI: use the adapter with the most dedicated memory.
    {
        static IDXGIAdapter3* adapter = NULL;
        static double total_mb = 0;
        static bool tried = false;
        if ( !tried ) {
            tried = true;
            IDXGIFactory1* factory = NULL;
            if ( SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)) ) {
                SIZE_T best = 0;
                IDXGIAdapter1* a = NULL;
                for ( UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &a)); ++i ) {
                    DXGI_ADAPTER_DESC1 desc = {};
                    if ( SUCCEEDED(a->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
                         && desc.DedicatedVideoMemory > best ) {
                        if ( adapter ) { adapter->Release(); adapter = NULL; }
                        a->QueryInterface(__uuidof(IDXGIAdapter3), (void**)&adapter);
                        best = desc.DedicatedVideoMemory;
                        total_mb = (double)best / MB;
                        swprintf(vram_adapter_tag, array_count(vram_adapter_tag), L"luid_0x%08lx_0x%08lx_",
                                 (unsigned long)desc.AdapterLuid.HighPart, desc.AdapterLuid.LowPart);
                    }
                    a->Release();
                }
                factory->Release();
            }
        }
        out->vram_total_mb = total_mb;
        if ( adapter ) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
            if ( SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) ) {
                out->vram_used_mb = (double)info.CurrentUsage / MB;
            }
        }
    }

    // GPU utilisation from the Windows performance counters.
    {
        static PDH_HQUERY query = NULL;
        static PDH_HCOUNTER counter = NULL;
        static PDH_HCOUNTER memory_counter = NULL;
        static bool tried = false;
        static bool primed = false;
        if ( !tried ) {
            tried = true;
            if ( PdhOpenQueryW(NULL, 0, &query) != ERROR_SUCCESS
                 || PdhAddEnglishCounterW(query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &counter) != ERROR_SUCCESS ) {
                query = NULL;
            }
            if ( query && PdhAddEnglishCounterW(query, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0,
                                                &memory_counter) != ERROR_SUCCESS ) {
                memory_counter = NULL;
                milton_log("VRAM usage counter unavailable; performance stats will show n/a.\n");
            }
        }
        if ( query ) {
            PdhCollectQueryData(query);
            if ( primed ) {
                DWORD bytes = 0, count = 0;
                PDH_STATUS st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bytes, &count, NULL);
                if ( st == PDH_MORE_DATA && bytes > 0 ) {
                    PDH_FMT_COUNTERVALUE_ITEM_W* items = (PDH_FMT_COUNTERVALUE_ITEM_W*)malloc(bytes);
                    if ( PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bytes, &count, items) == ERROR_SUCCESS ) {
                        wchar_t pid_tag[32];
                        swprintf(pid_tag, 32, L"pid_%lu_", GetCurrentProcessId());
                        double total = 0, app = 0;
                        for ( DWORD i = 0; i < count; ++i ) {
                            if ( !wcsstr(items[i].szName, L"engtype_3D") ) { continue; }
                            double v = items[i].FmtValue.doubleValue;
                            total += v;
                            if ( wcsstr(items[i].szName, pid_tag) ) { app += v; }
                        }
                        out->gpu_percent = (float)min(total, 100.0);
                        out->gpu_app_percent = (float)min(app, 100.0);
                    }
                    free(items);
                }
                if ( memory_counter && vram_adapter_tag[0] ) {
                    DWORD memory_bytes = 0, memory_count = 0;
                    if ( PdhGetFormattedCounterArrayW(memory_counter, PDH_FMT_LARGE, &memory_bytes, &memory_count, NULL)
                         == PDH_MORE_DATA && memory_bytes > 0 ) {
                        auto* memory_items = (PDH_FMT_COUNTERVALUE_ITEM_W*)malloc(memory_bytes);
                        if ( memory_items && PdhGetFormattedCounterArrayW(memory_counter, PDH_FMT_LARGE,
                                                                         &memory_bytes, &memory_count, memory_items) == ERROR_SUCCESS ) {
                            double used = 0;
                            bool found = false;
                            for ( DWORD i = 0; i < memory_count; ++i ) {
                                const auto& item = memory_items[i];
                                if ( _wcsnicmp(item.szName, vram_adapter_tag, wcslen(vram_adapter_tag)) == 0
                                     && (item.FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || item.FmtValue.CStatus == PDH_CSTATUS_NEW_DATA) ) {
                                    used += (double)item.FmtValue.largeValue;
                                    found = true;
                                }
                            }
                            if ( found ) { out->vram_system_used_mb = used / MB; }
                        }
                        free(memory_items);
                    }
                }
            }
            primed = true;
        }
    }
}

float
perf_count_to_sec(u64 counter)
{
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    float sec = (float)counter / (float)freq.QuadPart;
    return sec;
}

void
platform_cursor_hide()
{
    while ( SDL_ShowCursor(-1) == SDL_ENABLE )  {
        SDL_ShowCursor(SDL_DISABLE);
    }
    while ( ShowCursor(FALSE) >=  0 );
}

void
platform_cursor_show()
{
    while ( SDL_ShowCursor(-1) == SDL_DISABLE )  {
        SDL_ShowCursor(SDL_ENABLE);
    }

    while ( ShowCursor(TRUE) < 0 );
}

void
platform_cursor_set_position(PlatformState* platform, v2i pos)
{
    platform->pointer = pos;

    pos = win32_client_to_screen(platform->specific->hwnd, pos);
    SetCursorPos(pos.x, pos.y);

    // Pending mouse move events will have the cursor close to where it was before we set it.
    SDL_FlushEvent(SDL_MOUSEMOTION);
    SDL_FlushEvent(SDL_SYSWMEVENT);
}

v2i
platform_cursor_get_position(PlatformState* platform)
{
    v2i point = {};
    {
        POINT winPoint = {};
        GetCursorPos(&winPoint);
        point = { (i32)winPoint.x, (i32)winPoint.y };

        point = win32_screen_to_client(platform->specific->hwnd, point);
    }
    return point;
}

i32
platform_monitor_refresh_hz()
{
    i32 hz = 60;
    // Try and get the refresh rate from the main monitor.
    DEVMODE dm = {};
    if ( EnumDisplaySettings(/*deviceName*/NULL, ENUM_CURRENT_SETTINGS, &dm) != 0 ) {
        hz = (i32)dm.dmDisplayFrequency;
    }
    return hz;
}

void
str_to_path_char(char* str, PATH_CHAR* out, size_t out_sz)
{
    if ( out && str ) {
        size_t num_chars_converted = 0;
        mbstowcs_s(&num_chars_converted,
                   out,
                   out_sz / 4,
                   str,
                   out_sz / sizeof(PATH_CHAR));
    }
}


} // extern "C"

