#include <dbghelp.h>

static wchar_t g_win32_dump_path[MAX_PATH];
static wchar_t g_win32_log_path[MAX_PATH];
static decltype(&MiniDumpWriteDump) g_win32_write_dump;

static LONG WINAPI
win32_unhandled_exception(EXCEPTION_POINTERS* exception)
{
    DWORD code = exception->ExceptionRecord->ExceptionCode;
    milton_log("Unhandled exception 0x%08lx at %p\n", (unsigned long)code,
               exception->ExceptionRecord->ExceptionAddress);
    b32 dumped = false;
    DWORD dump_error = ERROR_PROC_NOT_FOUND;
    if ( g_win32_write_dump && g_win32_dump_path[0] ) {
        HANDLE file = CreateFileW(g_win32_dump_path, GENERIC_WRITE, 0, NULL,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if ( file != INVALID_HANDLE_VALUE ) {
            MINIDUMP_EXCEPTION_INFORMATION info = {};
            info.ThreadId = GetCurrentThreadId();
            info.ExceptionPointers = exception;
            dumped = g_win32_write_dump(GetCurrentProcess(), GetCurrentProcessId(),
                                        file, MiniDumpNormal, &info, NULL, NULL);
            dump_error = dumped ? ERROR_SUCCESS : GetLastError();
            if ( dumped && !FlushFileBuffers(file) ) {
                dumped = false;
                dump_error = GetLastError();
            }
            CloseHandle(file);
        } else {
            dump_error = GetLastError();
        }
    }
    wchar_t message[1024] = {};
    if ( dumped ) {
        _snwprintf(message, array_count(message) - 1,
                   L"Milton encountered an unexpected error (0x%08lx).\n\n"
                   L"Crash dump:\n%s\n\nLog:\n%s\n\nClick OK to close.",
                   (unsigned long)code, g_win32_dump_path, g_win32_log_path);
    } else {
        _snwprintf(message, array_count(message) - 1,
                   L"Milton encountered an unexpected error (0x%08lx).\n\n"
                   L"Could not write a crash dump (Windows error %lu).\n"
                   L"Log:\n%s\n\nClick OK to close.",
                   (unsigned long)code, (unsigned long)dump_error, g_win32_log_path);
    }
    MessageBoxW(NULL, message, L"Milton crash", MB_OK | MB_ICONERROR | MB_TASKMODAL);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void
win32_install_crash_handler()
{
    SetUnhandledExceptionFilter(win32_unhandled_exception);
    HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if ( dbghelp ) {
        g_win32_write_dump = reinterpret_cast<decltype(&MiniDumpWriteDump)>(
            GetProcAddress(dbghelp, "MiniDumpWriteDump"));
    }
}
