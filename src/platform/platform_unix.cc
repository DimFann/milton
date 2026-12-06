// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license


#include "platform.h"
#include "platform_unix.h"

#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>

static FILE* g_unix_logfile;

b32
platform_create_temp_directory(const PATH_CHAR* prefix, PATH_CHAR* result, size_t capacity)
{
    const char* requested = prefix && prefix[0] ? prefix : "milton";
    char pattern[MAX_PATH] = {};
    if ( snprintf(pattern, sizeof(pattern), "/tmp/%s-XXXXXX", requested) <= 0 ) {
        return false;
    }
    char* path = mkdtemp(pattern);
    if ( !path ) { return false; }
    size_t length = strlen(path);
    if ( length >= capacity ) {
        rmdir(path);
        return false;
    }
    memcpy(result, path, length + 1);
    return true;
}

void
platform_remove_temp_directory(const PATH_CHAR* path)
{
    if ( path && path[0] && rmdir(path) != 0 ) {
        milton_log("Could not remove temporary directory %s\n", path);
    }
}

void
unix_log_args(const char* format, va_list args)
{
    char message [ 4096] = {0};
    int num_bytes_written = 0;
    mlt_assert(format != NULL);

    num_bytes_written = vsnprintf(message, sizeof(message) - 1, format, args);

    if ( num_bytes_written > 0 ) {
        printf("%s", message);
        if (!g_unix_logfile) {
            char fname[MAX_PATH] = TO_PATH_STR("milton.log");
            platform_fname_at_config(fname, MAX_PATH);
            g_unix_logfile = platform_fopen(fname, "wb");
            if (!g_unix_logfile) {
                fprintf(stderr, "ERROR: Can't open log file %s\n", fname);
            }
        }
        if (g_unix_logfile) {
            fwrite(message, 1, num_bytes_written, g_unix_logfile);
        }
    }
}

void
unix_log(const char* format, ...)
{
    char message[ 4096 ];

    int num_bytes_written = 0;

    va_list args;

    mlt_assert (format != NULL);

    va_start(args, format);

    unix_log_args(format, args);

    va_end( args );
}

void
milton_fatal(const char* message)
{
    milton_log("*** [FATAL] ***: \n\t");
    puts(message);
    exit(EXIT_FAILURE);
}

b32
platform_ffmpeg_verify(const char* executable_path, char* version, size_t version_size)
{
    if ( version && version_size ) { version[0] = 0; }
    if ( !executable_path || access(executable_path, X_OK) != 0 ) { return false; }
    char command[MAX_PATH * 2 + 32] = {};
    if ( snprintf(command, sizeof(command), "\"%s\" -version 2>&1", executable_path) <= 0 ) {
        return false;
    }
    FILE* process = popen(command, "r");
    if ( !process ) { return false; }
    char output[4096] = {};
    size_t read = fread(output, 1, sizeof(output) - 1, process);
    output[read] = 0;
    int status = pclose(process);
    b32 ok = status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0
           && strstr(output, "ffmpeg version") != NULL;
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
    pid_t pid = fork();
    if ( pid < 0 ) { return NULL; }
    if ( pid == 0 ) {
        execl("/bin/sh", "sh", "-c", command, (char*)NULL);
        _exit(127);
    }
    return (void*)(intptr_t)pid;
}

b32
platform_process_poll(void* process, b32* finished, int* exit_code)
{
    pid_t pid = (pid_t)(intptr_t)process;
    if ( pid <= 0 ) { return false; }
    int status = 0;
    pid_t result = waitpid(pid, &status, WNOHANG);
    if ( result < 0 ) { return false; }
    *finished = result == pid;
    if ( *finished ) {
        *exit_code = WIFEXITED(status) ? WEXITSTATUS(status)
                    : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
    }
    return true;
}

void
platform_process_stop(void* process)
{
    pid_t pid = (pid_t)(intptr_t)process;
    if ( pid > 0 ) {
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
    }
}

// TODO: Show a message box, and then die
void
milton_die_gracefully(char* message)
{
    milton_log("*** [FATAL] ***: \n\t");
    milton_log(message);
    exit(EXIT_FAILURE);
}

typedef struct UnixMemoryHeader_s
{
    size_t size;
} UnixMemoryHeader;

void*
platform_allocate(size_t size)
{
    u8* ptr = (u8*)mmap(NULL, size + sizeof(UnixMemoryHeader),
                        PROT_WRITE | PROT_READ,
                        /*MAP_NORESERVE |*/ MAP_PRIVATE | MAP_ANONYMOUS,
                        -1, 0);
    if ( ptr ) {
        // NOTE: This should be a footer if we intend on returning aligned data.
        *((UnixMemoryHeader*)ptr) = (UnixMemoryHeader)
        {
            .size = size,
        };
        ptr += sizeof(UnixMemoryHeader);
    }
    return ptr;
}

void
platform_deallocate_internal(void** ptr)
{
    mlt_assert(*ptr);
    u8* begin = (u8*)(*ptr) - sizeof(UnixMemoryHeader);
    size_t size = *((size_t*)begin);
    munmap(*ptr, size);
}

void
platform_cursor_hide()
{
    int shown = SDL_ShowCursor(-1);
    if ( shown ) {
        int res = SDL_ShowCursor(0);
        if ( res < 0 ) {
            INVALID_CODE_PATH;
        }
    }
}

void
str_to_path_char(char* str, PATH_CHAR* out, size_t out_sz)
{
    if ( out && str ) {
        PATH_STRNCPY(out, str, out_sz);
    }
}

void
platform_cursor_show()
{
    int shown = SDL_ShowCursor(-1);
    if ( !shown ) {
        SDL_ShowCursor(1);
    }
}

i32
platform_monitor_refresh_hz()
{
    i32 hz = 60;
    // TODO: Implement this on macOs and Linux.
    return hz;
}

int
platform_titlebar_height(PlatformState* p)
{
    return 20; // TODO: implement on mac and linux
}

int
main(int argc, char** argv)
{
    char* file_to_open = NULL;
    if ( argc == 2 ) {
        file_to_open = argv[1];
    }
    milton_main(false, file_to_open);
}


u64
platform_dedicated_vram_bytes()
{
    return 0;
}

