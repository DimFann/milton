#pragma once

#include "integration/sdl3/backend.h"
#include <initializer_list>

// Switch only after Settings is confirmed and its last frame has been presented.
struct BackendSettings {
    using Backend = mlt::GraphicsBackend;
    Backend saved, pending, requested, active;
    bool overridden;
    bool switch_queued = false;

    static BackendSettings startup(Backend preference, const char* override_name)
    {
        Backend choice = preference;
        bool forced = false;
        for (auto backend : {Backend::OpenGL,Backend::Vulkan}) {
            if (override_name && SDL_strcasecmp(override_name,mlt::backend_name(backend)) == 0) {
                choice = backend;
                forced = true;
            }
        }
        return {preference,preference,choice,choice,forced};
    }

    bool fallback() const { return active != requested; }
    bool needs_switch() const { return !overridden && pending != active && pending != requested; }
    void cancel() { pending = saved; }

    template<class Save> bool apply(Save save)
    {
        if (pending == saved) return true;
        if (!save(pending)) return false;
        saved = pending;
        return true;
    }
};
