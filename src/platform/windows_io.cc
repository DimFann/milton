// Portions from upstream src/platform_windows.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

struct FileDialogText {
    wchar_t filter[512]{};
    wchar_t title[128]{};
    int used = 0;

    void append(Texts label, const wchar_t* pattern)
    {
        int count = MultiByteToWideChar(CP_UTF8, 0, loc(label), -1, filter + used, 128);
        if (count <= 0) return;
        used += count;
        size_t length = wcslen(pattern) + 1;
        memcpy(filter + used, pattern, length * sizeof(wchar_t));
        used += (int)length;
    }

    void configure(OPENFILENAMEW& ofn, FileKind kind, Texts caption)
    {
        MultiByteToWideChar(CP_UTF8, 0, loc(caption), -1, title, 128);
        ofn.lpstrTitle = title;
        ofn.lpstrFilter = filter;
        switch (kind) {
            case FileKind_IMAGE:
                append(TXT_filter_png, L"*.png");
                append(TXT_filter_jpeg, L"*.jpg;*.jpeg");
                ofn.lpstrDefExt = L"jpg";
                break;
            case FileKind_SPECKLE_MAP: append(TXT_filter_spkl, L"*.spkl"); ofn.lpstrDefExt = L"spkl"; break;
            case FileKind_MILTON_CANVAS: append(TXT_filter_mlt, L"*.mlt"); ofn.lpstrDefExt = L"mlt"; break;
            case FileKind_VIDEO_AVI: append(TXT_filter_avi, L"*.avi"); ofn.lpstrDefExt = L"avi"; break;
            case FileKind_VIDEO_MP4: append(TXT_filter_mp4, L"*.mp4"); ofn.lpstrDefExt = L"mp4"; break;
            case FileKind_GIF: append(TXT_filter_gif, L"*.gif"); ofn.lpstrDefExt = L"gif"; break;
            case FileKind_VIDEO_WEBM: append(TXT_filter_webm, L"*.webm"); ofn.lpstrDefExt = L"webm"; break;
            default: ofn.lpstrFilter = nullptr; break;
        }
    }
};

static HWND
win32_prepare_dialog()
{
    platform_cursor_show();
    // A dialog opened on pen-down must not inherit SDL's mouse capture.
    if ( g_win32_window && !SDL_CaptureMouse(false) ) {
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
    FileDialogText text;
    text.configure(ofn, kind, TXT_save_file);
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
    FileDialogText text;
    text.configure(ofn, kind, TXT_open_file);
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

static int localized_dialog(const char* info, const char* title, int count)
{
    win32_prepare_dialog();
    SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, IDYES, loc(count == 1 ? TXT_ok : TXT_yes)},
        {0, IDNO, loc(TXT_no)},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, IDCANCEL, loc(TXT_cancel)}
    };
    SDL_MessageBoxData box = {};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.window = SDL_GetKeyboardFocus();
    box.title = title;
    box.message = info;
    box.numbuttons = count;
    box.buttons = buttons;
    int answer = IDCANCEL;
    if (!SDL_ShowMessageBox(&box, &answer)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, info, NULL);
        return IDCANCEL;
    }
    return answer;
}

b32
platform_dialog_yesno(const char* info, const char* title)
{
    return localized_dialog(info, title, 2) == IDYES;
}

YesNoCancelAnswer
platform_dialog_yesnocancel(const char* info, const char* title)
{
    int answer = localized_dialog(info, title, 3);
    if (answer == IDYES) return YesNoCancelAnswer::YES_;
    if (answer == IDNO) return YesNoCancelAnswer::NO_;
    return YesNoCancelAnswer::CANCEL_;
}

void
platform_dialog(const char* info, const char* title)
{
#if defined(TESTING)
    // Unattended fixture failures must not block the test process.
    fprintf(stderr,"%s: %s\n",title,info);
#else
    localized_dialog(info, title, 1);
#endif
}

void
platform_fname_at_exe(PATH_CHAR* fname, size_t len)
{
    PATH_CHAR* tmp = (PATH_CHAR*)mlt_calloc(1, len, "Strings");  // store the fname here
    PATH_STRCPY(tmp, fname);

    DWORD path_len = GetModuleFileNameW(NULL, fname, (DWORD)len);
    if (path_len > len)
    {
        milton_die_gracefully(loc(TXT_fatal_install_path));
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
    // A reader without FILE_SHARE_DELETE can briefly block replacement.
    // Retry the same completed file, keeping the old one intact on failure.
    for ( DWORD delay = 2; ; delay *= 2 ) {
        if ( MoveFileExW(src, dest, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED) ) { return true; }
        DWORD err = GetLastError();
        if ( delay > 64 || (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED) ) {
            win32_print_error(err);
            return false;
        }
        Sleep(delay);
    }
}

void
platform_fname_at_config(PATH_CHAR* fname, size_t len)
{
    //PATH_CHAR* base = SDL_GetPrefPath("MiltonPaint", "data");
    WCHAR path[MAX_PATH];
    WCHAR* worg = L"MiltonPaint";
    WCHAR* wapp =
#if defined(TESTING)
        L"tests";
#else
        L"data";
#endif
    size_t new_wpath_len = 0;
    BOOL api_result = FALSE;

    if ( !SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, path)) ) {
        milton_die_gracefully(loc(TXT_fatal_config_missing));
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
                milton_die_gracefully(loc(TXT_fatal_config_name));
            }
        }

        lstrcatW(path, L"\\");
        lstrcatW(path, wapp);

        api_result = CreateDirectoryW(path, NULL);
        if ( api_result == FALSE ) {
            auto last_error = GetLastError();
            if ( last_error != ERROR_ALREADY_EXISTS ) {
                win32_print_error((int)last_error);
                milton_die_gracefully(loc(TXT_fatal_config_name));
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
platform_create_temp_directory(const PATH_CHAR* prefix, PATH_CHAR* result, size_t capacity)
{
    wchar_t temp[MAX_PATH] = {};
    DWORD length = GetTempPathW(array_count(temp), temp);
    if ( !length || length >= array_count(temp) ) { return false; }
    wchar_t candidate[MAX_PATH] = {};
    const wchar_t* requested = prefix && prefix[0] ? prefix : L"milton";
    const DWORD process_id = GetCurrentProcessId();
    for ( i32 attempt = 0; attempt < 256; ++attempt ) {
        if ( PATH_SNPRINTF(candidate, array_count(candidate),
                           TO_PATH_STR("%s%s-%lu-%lu"),
                           temp, requested, (unsigned long)process_id,
                           (unsigned long)attempt) <= 0 ) {
            return false;
        }
        if ( CreateDirectoryW(candidate, NULL) ) {
            if ( PATH_STRLEN(candidate) >= capacity ) {
                RemoveDirectoryW(candidate);
                return false;
            }
            PATH_STRNCPY(result, candidate, capacity);
            return true;
        }
        if ( GetLastError() != ERROR_ALREADY_EXISTS ) { return false; }
    }
    return false;
}

void
platform_remove_temp_directory(const PATH_CHAR* path)
{
    if ( path && path[0] && !RemoveDirectoryW(path) ) {
        platform_milton_log("Could not remove temporary flight-video directory.\n");
    }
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

struct WindowsVramAdapter
{
    IDXGIAdapter3* adapter;
    u64 dedicated_bytes;
    wchar_t tag[64];
};

static const WindowsVramAdapter&
windows_vram_adapter()
{
    static const WindowsVramAdapter adapter = [] {
        WindowsVramAdapter selected = {};
        IDXGIFactory1* factory = NULL;
        if ( FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)) ) {
            milton_log("Cannot query dedicated VRAM: DXGI factory unavailable.\n");
            return selected;
        }
        for ( UINT i = 0; ; ++i ) {
            IDXGIAdapter1* candidate = NULL;
            HRESULT status = factory->EnumAdapters1(i, &candidate);
            if ( status == DXGI_ERROR_NOT_FOUND ) { break; }
            if ( FAILED(status) ) {
                milton_log("Cannot enumerate DXGI adapters for dedicated VRAM: 0x%lx.\n", (unsigned long)status);
                break;
            }
            DXGI_ADAPTER_DESC1 desc = {};
            status = candidate->GetDesc1(&desc);
            if ( FAILED(status) ) {
                milton_log("Cannot read DXGI adapter description for dedicated VRAM: 0x%lx.\n", (unsigned long)status);
            } else if ( !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
                        && desc.DedicatedVideoMemory > selected.dedicated_bytes ) {
                if ( selected.adapter ) { selected.adapter->Release(); selected.adapter = NULL; }
                candidate->QueryInterface(__uuidof(IDXGIAdapter3), (void**)&selected.adapter);
                selected.dedicated_bytes = desc.DedicatedVideoMemory;
                swprintf(selected.tag, array_count(selected.tag), L"luid_0x%08lx_0x%08lx_",
                         (unsigned long)desc.AdapterLuid.HighPart, desc.AdapterLuid.LowPart);
            }
            candidate->Release();
        }
        factory->Release();
        return selected;
    }();
    return adapter;
}

u64
platform_dedicated_vram_bytes()
{
    return windows_vram_adapter().dedicated_bytes;
}

void
platform_system_stats(SystemStats* out)
{
    *out = {};
    out->cpu_percent = out->gpu_percent = out->gpu_app_percent = -1.0f;
    out->vram_used_mb = out->vram_system_used_mb = -1.0;
    const double MB = 1024.0 * 1024.0;
    const WindowsVramAdapter& vram = windows_vram_adapter();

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

    out->vram_total_mb = (double)vram.dedicated_bytes / MB;
    if ( vram.adapter ) {
        DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
        if ( SUCCEEDED(vram.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) ) {
            out->vram_used_mb = (double)info.CurrentUsage / MB;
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
                if ( memory_counter && vram.tag[0] ) {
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
                                if ( _wcsnicmp(item.szName, vram.tag, wcslen(vram.tag)) == 0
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
    SDL_HideCursor();
}

void
platform_cursor_show()
{
    SDL_ShowCursor();
}

void
platform_cursor_set_position(PlatformState* platform, v2i pos)
{
    platform->pointer = pos;

    pos = win32_client_to_screen(platform->specific->hwnd, pos);
    SetCursorPos(pos.x, pos.y);

    // Pending mouse move events will have the cursor close to where it was before we set it.
    SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);
    SDL_FlushEvents(SDL_EVENT_PEN_PROXIMITY_IN, SDL_EVENT_PEN_AXIS);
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

