#pragma once
#include <SDL3/SDL.h>

namespace mlt {

inline int shortcut_key(SDL_Keycode k)
{
    if (k >= 1 && k <= 127) return int(k);
    if (k >= SDLK_F1 && k <= SDLK_F12) return -2-int(k-SDLK_F1);
    if (k >= SDLK_KP_1 && k <= SDLK_KP_9) return '1'+int(k-SDLK_KP_1);
    switch (k) {
        case SDLK_KP_0: return '0';
        case SDLK_KP_PERIOD: return '.';
        case SDLK_KP_DIVIDE: return '/';
        case SDLK_KP_MULTIPLY: return '*';
        case SDLK_KP_PLUS: return '+';
        case SDLK_KP_MINUS: return '-';
        case SDLK_KP_ENTER: return '\r';
        default: return 0;
    }
}

// Record the physical key at press time. A modified binding can end even
// after the modifiers, keyboard layout, focus or UI capture state changes.
struct HeldAction {
    SDL_Scancode scan;
    SDL_Keycode key;
    int release;

    bool matches(const SDL_KeyboardEvent& event) const
    {
        return release && (scan && event.scancode ? scan == event.scancode : key == event.key);
    }
};

template<int Count> struct HeldActions {
    HeldAction slots[Count];

    void press(const SDL_KeyboardEvent& event, int release)
    {
        if (!release || event.repeat) return;
        for (auto& item : slots) if (item.release == release) return;
        for (auto& item : slots) if (!item.release) {
            item = {event.scancode,event.key,release};
            return;
        }
    }

    template<class Dispatch> bool finish(const SDL_KeyboardEvent* event, Dispatch&& action)
    {
        bool any = false;
        for (auto& item : slots) if (item.release && (!event || item.matches(*event))) {
            int id = item.release;
            item = {};
            action(id);
            any = true;
        }
        return any;
    }
};

} // namespace mlt
