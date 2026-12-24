#include "integration/sdl3/backend.h"
#include "integration/sdl3/canvas.h"
#include "tools/edit.h"
#include "persistence/mlta.h"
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

static bool run(SDL_Window* window, SDL_Renderer* renderer, bool smoke, const char* path)
{
    mlt::Document doc;
    mlt::Viewport view;
    mlt::mlta::Presentation settings;
    if (path) {
        std::size_t size = 0;
        auto* data = static_cast<Uint8*>(SDL_LoadFile(path,&size));
        if (!data) return false;
        mlt::mlta::Bytes bytes(data,data+size);
        SDL_free(data);
        if (!mlt::mlta::decode(bytes,doc,&settings)) return SDL_SetError("Invalid MLTA drawing");
        view = settings.view;
    }
    mlt::SDLCanvas canvas;
    mlt::SDL3Pen pen{};
    mlt::Freehand freehand;
    mlt::Line line;
    mlt::Rectangle rectangle;
    mlt::Lasso lasso;
    mlt::ToolController tools(doc, view);
    tools.select(freehand);
    tools.brush.radius = 6*view.units_per_pixel;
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
    int pass = 0;
    const auto bg = settings.background;
    for (;;) {
        if (!SDL_SetRenderDrawColor(renderer, Uint8(bg>>24), Uint8(bg>>16), Uint8(bg>>8), 255) || !SDL_RenderClear(renderer)
            || !canvas.draw(renderer, view, doc)) return false;
        if (smoke) {
            SDL_Surface* surface = SDL_RenderReadPixels(renderer, nullptr);
            if (!surface) return false;
            bool ok = true;
            for (int y : {30, 70, 110, 150}) {
                Uint8 r, g, b, a;
                ok &= SDL_ReadSurfacePixel(surface, 80, y, &r, &g, &b, &a)
                      && (y == 150 ? r == 255 : r < 80);
                if (!ok) std::fprintf(stderr,"Pass %d row %d red %u\n",pass,y,unsigned(r));
            }
            if (pass >= 2) {
                Uint8 r,g,b,a;
                ok &= SDL_ReadSurfacePixel(surface,50,200,&r,&g,&b,&a) && r==255;
                if (!ok) std::fprintf(stderr,"Eraser red %u\n",unsigned(r));
                ok &= SDL_ReadSurfacePixel(surface,100,200,&r,&g,&b,&a) && r<80;
                if (!ok) std::fprintf(stderr,"Fill red %u\n",unsigned(r));
                if (pass >= 3) {
                    ok &= SDL_ReadSurfacePixel(surface,320,320,&r,&g,&b,&a) && (pass==5 ? r==255 : r<80);
                    ok &= canvas.uploaded_pixels() == (pass==4 ? 0u : 128u*128u);
                }
            }
            if (!ok) std::fprintf(stderr,"Readback failed on pass %d\n",pass);
            SDL_DestroySurface(surface);
            if (!ok || !SDL_RenderPresent(renderer)) return false;
            if (++pass == 6) return true;
            if (pass == 3) {
                tools.brush.mode = mlt::PaintMode::paint;
                if (!tools.press(mouse,{320,320}) || !tools.release(mouse)) return false;
                continue;
            }
            if (pass == 4) continue;
            if (pass == 5) {
                if (!doc.undo()) return false;
                continue;
            }
            if (pass == 1) canvas.custom = cross_tip;
            else {
                canvas.custom = nullptr;
                if (!SDL_SetWindowSize(window,640,480) || !SDL_SyncWindow(window)) return false;
                if (!doc.set_layer({1,"overlay"})) return false;
                mlt::Mask region{{{20,180},{120,180},{120,220},{20,220}}};
                for (auto& point : region.points) if (!view.to_canvas(point,point)) return false;
                if (!mlt::fill(doc,tools.brush,region)) return false;
                tools.brush.tip = mlt::Tip::round;
                tools.brush.mode = mlt::PaintMode::erase;
                if (!tools.press(mouse,{50,200}) || !tools.release(mouse)) return false;
                mlt::mlta::Bytes bytes;
                if (!mlt::mlta::encode(doc,bytes) || !mlt::mlta::decode(bytes,doc)) return false;
            }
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
                else if (e.type == SDL_EVENT_PEN_DOWN) {
                    auto mode = tools.brush.mode;
                    if (p.buttons & SDL_PEN_INPUT_ERASER_TIP) tools.brush.mode = mlt::PaintMode::erase;
                    tools.press(stylus,pixel(p.x,p.y),pressure,tilt);
                    tools.brush.mode = mode;
                }
                else if (p.buttons & SDL_PEN_INPUT_DOWN) tools.motion(stylus, pixel(p.x, p.y), pressure, tilt);
                continue;
            }
            switch (e.type) {
                case SDL_EVENT_QUIT: return true;
                case SDL_EVENT_RENDER_DEVICE_RESET: canvas.release(); break;
                case SDL_EVENT_WINDOW_FOCUS_LOST: tools.cancel(); pan = false; pen = {}; break;
                case SDL_EVENT_KEY_DOWN:
                    if (e.key.key == SDLK_ESCAPE) tools.cancel();
                    if (e.key.key == SDLK_C) canvas.custom = canvas.custom ? nullptr : cross_tip;
                    if (e.key.key == SDLK_R) tools.select(rectangle);
                    if (e.key.key == SDLK_S) tools.select(lasso);
                    if (e.key.key == SDLK_F && (e.key.mod & SDL_KMOD_SHIFT)) mlt::fill(doc,tools.brush,lasso.selection);
                    else if (e.key.key == SDLK_F) tools.brush.mode = mlt::PaintMode::blur;
                    if (e.key.key == SDLK_G) tools.brush.mode = mlt::PaintMode::spectral_blur;
                    if (e.key.key == SDLK_E) tools.brush.mode = mlt::PaintMode::erase;
                    if (e.key.key == SDLK_X) tools.brush.mode = mlt::PaintMode::cut;
                    if (e.key.key == SDLK_4) tools.brush.tip = mlt::Tip::speckle;
                    if (e.key.key == SDLK_L) tools.select(line);
                    if (e.key.key == SDLK_B) { tools.brush.mode = mlt::PaintMode::paint; tools.select(freehand); }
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
                        mlt::Point next;
                        if (mlt::translate(view.anchor.x,std::round(e.motion.xrel),next.x)
                            && mlt::translate(view.anchor.y,std::round(e.motion.yrel),next.y)) view.anchor = next;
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
    const auto backend = vk ? mlt::GraphicsBackend::Vulkan : mlt::GraphicsBackend::OpenGL;
    if (!SDL_Init(SDL_INIT_VIDEO)) return 1;
    auto flags = mlt::window_flags(backend) | SDL_WINDOW_RESIZABLE;
    SDL_Window* window = SDL_CreateWindow("Canvas", 960, 640, flags | (smoke ? SDL_WINDOW_HIDDEN : 0));
    // Smoke-test embedding in a host that already owns the Vulkan device.
    SDL_GPUDevice* device = window && vk && smoke
        ? SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV,false,"vulkan") : nullptr;
    SDL_Renderer* renderer = window && (!vk || !smoke || device)
        ? mlt::create_renderer(window,backend,device) : nullptr;
    bool ok = renderer != nullptr;
    ok = ok && run(window, renderer, smoke, !smoke && argc>2 ? argv[2] : nullptr);
    std::printf("%s: %s\n", vk ? "Vulkan" : "OpenGL", ok ? "OK" : SDL_GetError());
    SDL_DestroyRenderer(renderer);
    if (device) SDL_DestroyGPUDevice(device);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return ok ? 0 : 1;
}
