#include "startup_preferences.h"

// These flags must be available before the editor and its settings exist.
// Keep the original single-byte files for existing installations.
static bool read_startup_flag(const PATH_CHAR* path)
{
    FILE* file = platform_fopen(path,TO_PATH_STR("rb"));
    if (!file) return false;
    const bool enabled = fgetc(file) == '1' && fgetc(file) == EOF && !ferror(file);
    return fclose(file) == 0 && enabled;
}

static bool write_startup_flag(PATH_CHAR* path, bool enabled)
{
    PATH_CHAR tmp[MAX_PATH] = {};
    int length = PATH_SNPRINTF(tmp,MAX_PATH,TO_PATH_STR("%s.%llu.tmp"),path,
                               (unsigned long long)SDL_GetTicksNS());
    if (length <= 0 || length >= MAX_PATH) return false;
    FILE* file = platform_fopen(tmp,TO_PATH_STR("wbx"));
    if (!file) return false;
    bool ok = fputc(enabled ? '1' : '0',file) != EOF;
    ok = fclose(file) == 0 && ok;
    if (ok && platform_move_file(tmp,path)) return true;
    persist_remove_file(tmp);
    return false;
}

static bool tablet_preference(bool save, bool legacy)
{
    PATH_CHAR path[MAX_PATH] = TO_PATH_STR("tablet-provider.txt");
    platform_fname_at_config(path,MAX_PATH);
    return save ? write_startup_flag(path,legacy) : read_startup_flag(path);
}

static mlt::GraphicsBackend load_backend_preference()
{
    PATH_CHAR path[MAX_PATH] = TO_PATH_STR("vulkan.txt");
    platform_fname_at_config(path,MAX_PATH);
    return read_startup_flag(path) ? mlt::GraphicsBackend::Vulkan : mlt::GraphicsBackend::OpenGL;
}

static bool save_backend_preference(mlt::GraphicsBackend backend)
{
    PATH_CHAR path[MAX_PATH] = TO_PATH_STR("vulkan.txt");
    platform_fname_at_config(path,MAX_PATH);
    return write_startup_flag(path,backend == mlt::GraphicsBackend::Vulkan);
}
