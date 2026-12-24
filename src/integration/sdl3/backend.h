#pragma once

#include <SDL3/SDL.h>

namespace mlt {

enum class GraphicsBackend { OpenGL, Vulkan };

inline const char* backend_name(GraphicsBackend backend)
{
    return backend == GraphicsBackend::Vulkan ? "Vulkan" : "OpenGL";
}

inline SDL_WindowFlags window_flags(GraphicsBackend backend)
{
    return backend == GraphicsBackend::Vulkan ? SDL_WINDOW_VULKAN : SDL_WINDOW_OPENGL;
}

// The caller owns the returned renderer and any supplied GPU device. Destroy
// the renderer before destroying the device or window. No global SDL hints.
inline SDL_Renderer* create_renderer(SDL_Window* window, GraphicsBackend backend,
                                     SDL_GPUDevice* device = nullptr)
{
    if (!window || !(SDL_GetWindowFlags(window) & window_flags(backend))) {
        SDL_SetError("Window flags do not match the requested graphics backend");
        return nullptr;
    }
    if (backend == GraphicsBackend::OpenGL) {
        if (!device) return SDL_CreateRenderer(window,"opengl");
        SDL_SetError("An SDL GPU device requires a GPU renderer");
        return nullptr;
    }
    if (device && SDL_strcmp(SDL_GetGPUDeviceDriver(device),"vulkan") != 0) {
        SDL_SetError("Expected a Vulkan device");
        return nullptr;
    }
    SDL_PropertiesID props = SDL_CreateProperties();
    if (!props) return nullptr;
    bool ok = SDL_SetPointerProperty(props, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, window)
        && SDL_SetStringProperty(props, SDL_PROP_RENDERER_CREATE_NAME_STRING, "gpu");
    if (ok) ok = device
        ? SDL_SetPointerProperty(props, SDL_PROP_RENDERER_CREATE_GPU_DEVICE_POINTER, device)
        : SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "vulkan");
    auto* renderer = ok ? SDL_CreateRendererWithProperties(props) : nullptr;
    SDL_DestroyProperties(props);
    if (!renderer) return nullptr;
    auto* actual = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(
        SDL_GetRendererProperties(renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
    if (!actual || (device && actual != device) || SDL_strcmp(SDL_GetGPUDeviceDriver(actual),"vulkan") != 0) {
        SDL_DestroyRenderer(renderer);
        SDL_SetError("Vulkan device unavailable");
        return nullptr;
    }
    return renderer;
}

} // namespace mlt
