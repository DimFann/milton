#include "integration/sdl3/canvas.h"
#include "tools/controller.h"
#include <cstdio>
#include <cstring>

// A client can replace the tip geometry while retaining spacing and pressure.
static bool cross_tip(SDL_Renderer* renderer, const mlt::Viewport& view, const mlt::Stroke& stroke)
{
    int w, h;
    if (!SDL_GetCurrentRenderOutputSize(renderer, &w, &h)
        || !SDL_SetRenderDrawColor(renderer, 12, 95, 195, 255)) return false;
    return mlt::sample_stroke(stroke, view, w, h, [&](const mlt::Dab& d) {
        return SDL_RenderLine(renderer, d.x - d.radius, d.y, d.x + d.radius, d.y)
            && SDL_RenderLine(renderer, d.x, d.y - d.radius, d.x, d.y + d.radius);
    });
}

static bool run(SDL_Window* window, SDL_Renderer* renderer, bool smoke)
{
    mlt::Document doc;
    mlt::Viewport view;
    mlt::SDLCanvas canvas;
    mlt::SDL3Pen pen{};
    mlt::Freehand freehand;
    mlt::Line line;
    mlt::ToolController tools(doc, view);
    tools.select(freehand);
    constexpr Uint64 mouse = 1, stylus = 2;
    auto pixel = [](float x, float y) { return mlt::Point{std::lround(x), std::lround(y)}; };
    if (smoke) {
        for (auto tip : {mlt::Tip::round, mlt::Tip::rectangle, mlt::Tip::bristle}) {
            tools.brush.tip = tip;
            float y = 30 + 40 * int(tip);
            if (!tools.press(mouse, pixel(20, y)) || !tools.motion(mouse, pixel(150, y))
                || !tools.release(mouse)) return false;
        }
        if (!doc.undo() || !doc.redo()) return false;
    }
    bool pan = false;
    for (;;) {
        if (!SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255) || !SDL_RenderClear(renderer)
            || !canvas.draw(renderer, view, doc)) return false;
        if (smoke) {
            SDL_Surface* surface = SDL_RenderReadPixels(renderer, nullptr);
            if (!surface) return false;
            bool ok = true;
            for (int y : {30, 70, 110, 150}) {
                Uint8 r, g, b, a;
                ok &= SDL_ReadSurfacePixel(surface, 80, y, &r, &g, &b, &a)
                      && (y == 150 ? r == 255 : r < 80);
            }
            SDL_DestroySurface(surface);
            if (!ok || !SDL_RenderPresent(renderer)) return false;
            if (canvas.custom) return true;
            canvas.custom = cross_tip;
            continue;
        }
        if (!SDL_RenderPresent(renderer)) return false;
        SDL_Event e;
        if (!SDL_WaitEvent(&e)) return false;
        do {
            SDL_ConvertEventToRenderCoordinates(renderer, &e);
            if (pen.process(e, SDL_GetWindowID(window))) {
                const auto& p = pen.sample;
                const float pressure = p.axes & (1u << SDL_PEN_AXIS_PRESSURE) ? p.pressure : 1;
                const float tilt = std::atan2(p.tilt_y, p.tilt_x);
                if (e.type == SDL_EVENT_PEN_UP || !p.proximity) tools.release(stylus);
                else if (e.type == SDL_EVENT_PEN_DOWN) tools.press(stylus, pixel(p.x, p.y), pressure, tilt);
                else if (p.buttons & SDL_PEN_INPUT_DOWN) tools.motion(stylus, pixel(p.x, p.y), pressure, tilt);
                continue;
            }
            switch (e.type) {
                case SDL_EVENT_QUIT: return true;
                case SDL_EVENT_WINDOW_FOCUS_LOST: tools.cancel(); pan = false; pen = {}; break;
                case SDL_EVENT_KEY_DOWN:
                    if (e.key.key == SDLK_ESCAPE) tools.cancel();
                    if (e.key.key == SDLK_C) canvas.custom = canvas.custom ? nullptr : cross_tip;
                    if (e.key.key == SDLK_L) tools.select(line);
                    if (e.key.key == SDLK_B) tools.select(freehand);
                    if (e.key.key == SDLK_1) tools.brush.tip = mlt::Tip::round;
                    if (e.key.key == SDLK_2) tools.brush.tip = mlt::Tip::rectangle;
                    if (e.key.key == SDLK_3) tools.brush.tip = mlt::Tip::bristle;
                    if (e.key.mod & SDL_KMOD_CTRL && e.key.key == SDLK_Z) {
                        if (e.key.mod & SDL_KMOD_SHIFT) doc.redo();
                        else doc.undo();
                    }
                    break;
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                    if (e.button.which == SDL_PEN_MOUSEID) break;
                    if (e.button.button == SDL_BUTTON_LEFT) tools.press(mouse, pixel(e.button.x, e.button.y));
                    if (e.button.button == SDL_BUTTON_MIDDLE) pan = true;
                    break;
                case SDL_EVENT_MOUSE_BUTTON_UP:
                    if (e.button.which == SDL_PEN_MOUSEID) break;
                    if (e.button.button == SDL_BUTTON_LEFT) tools.release(mouse);
                    if (e.button.button == SDL_BUTTON_MIDDLE) pan = false;
                    break;
                case SDL_EVENT_MOUSE_MOTION:
                    if (e.motion.which == SDL_PEN_MOUSEID) break;
                    if (pan) {
                        view.anchor.x += std::lround(e.motion.xrel);
                        view.anchor.y += std::lround(e.motion.yrel);
                    } else tools.motion(mouse, pixel(e.motion.x, e.motion.y));
                    break;
                case SDL_EVENT_MOUSE_WHEEL:
                    view.zoom_at({std::lround(e.wheel.mouse_x), std::lround(e.wheel.mouse_y)},
                                 e.wheel.y > 0 ? view.units_per_pixel/2 : view.units_per_pixel*2);
                    break;
            }
        } while (SDL_PollEvent(&e));
    }
}

int main(int argc, char** argv)
{
    const bool vk = argc > 1 && !std::strcmp(argv[1], "vulkan");
    const bool smoke = argc > 2 && !std::strcmp(argv[2], "--smoke");
    if (vk) SDL_SetHint(SDL_HINT_GPU_DRIVER, "vulkan");
    if (!SDL_Init(SDL_INIT_VIDEO)) return 1;
    auto flags = (vk ? SDL_WINDOW_VULKAN : SDL_WINDOW_OPENGL) | SDL_WINDOW_RESIZABLE;
    SDL_Window* window = SDL_CreateWindow("Canvas", 960, 640, flags | (smoke ? SDL_WINDOW_HIDDEN : 0));
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, vk ? "gpu" : "opengl") : nullptr;
    bool ok = renderer != nullptr;
    if (ok && vk) {
        auto device = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(
            SDL_GetRendererProperties(renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
        ok = device && !std::strcmp(SDL_GetGPUDeviceDriver(device), "vulkan");
    }
    ok = ok && run(window, renderer, smoke);
    std::printf("%s: %s\n", vk ? "Vulkan" : "OpenGL", ok ? "OK" : SDL_GetError());
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return ok ? 0 : 1;
}
