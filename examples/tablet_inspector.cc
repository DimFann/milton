#include "input/sdl3_pen.h"
#include <cstdio>

int main(int, char**)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) return 1;
    auto* window = SDL_CreateWindow("Pen inspector", 760, 420, SDL_WINDOW_RESIZABLE);
    if (!window) {
        std::fprintf(stderr, "%s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    mlt::SDL3Pen pen{};
    mlt::TabletFrame frame{};
    SDL_Event e;
    Uint64 start = SDL_GetTicks(), packets = 0;
    while (SDL_WaitEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE)) break;
        if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) pen = {};
        if (!pen.process(e, SDL_GetWindowID(window))) continue;
        pen.frame(e.type, frame);
        packets += frame.count;
        const auto& p = pen.sample;
        const auto sampled = SDL_GetTicksNS();
        const double latency = p.timestamp && sampled >= p.timestamp ? (sampled-p.timestamp)*1e-6 : 0;
        char title[256];
        std::snprintf(title, sizeof(title), "Pen %u   %s   %.1f, %.1f   pressure %.3f   tilt %.1f, %.1f   rotation %.1f   %s   event age %.2f ms",
                      p.device, frame.down ? "down" : frame.proximity ? "hover" : "out",
                      p.x, p.y, p.pressure, p.tilt_x, p.tilt_y, p.rotation, frame.orientation < 0 ? "eraser" : "tip", latency);
        SDL_SetWindowTitle(window, title);
        const Uint64 now = SDL_GetTicks();
        if (now - start >= 1000) {
            std::printf("%s   %.1f packets/s\n", title, packets * 1000.0 / (now - start));
            packets = 0;
            start = now;
        }
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
