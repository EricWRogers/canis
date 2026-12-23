#pragma once
#include "Renderer.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#include <memory>

namespace Canis::WebGPU
{
// Own the native view longer than its WebGPU surface.
struct Window
{
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> handle{nullptr, SDL_DestroyWindow};
#ifdef __APPLE__
    std::unique_ptr<void, decltype(&SDL_Metal_DestroyView)> metal{nullptr, SDL_Metal_DestroyView};
#endif
    Renderer renderer;
    void open(const Scene &scene, const char *shader, bool companion = false)
    {
        SDL_WindowFlags flags = companion ? SDL_WINDOW_NOT_FOCUSABLE : 0;
#ifdef __APPLE__
        flags |= SDL_WINDOW_METAL;
#endif
        handle.reset(
            SDL_CreateWindow("Canis WebGPU | Blockout preview", Renderer::width, Renderer::height, flags));
        if (!handle)
            throw std::runtime_error(SDL_GetError());
        if (!companion)
            SDL_RaiseWindow(handle.get());
        auto p = SDL_GetWindowProperties(handle.get());
        auto ptr = [p](const char *key) { return SDL_GetPointerProperty(p, key, nullptr); };
#ifdef __APPLE__
        metal.reset(SDL_Metal_CreateView(handle.get()));
        if (!metal)
            throw std::runtime_error(SDL_GetError());
        WGPUSurfaceSourceMetalLayer src = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
        src.layer = SDL_Metal_GetLayer(metal.get());
        renderer.initialize(scene, shader, WGPUBackendType_Metal, &src.chain);
#elif defined(_WIN32)
        WGPUSurfaceSourceWindowsHWND src = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
        src.hinstance = ptr(SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER);
        src.hwnd = ptr(SDL_PROP_WINDOW_WIN32_HWND_POINTER);
        renderer.initialize(scene, shader, WGPUBackendType_D3D12, &src.chain);
#else
        if (auto display = ptr(SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER))
        {
            WGPUSurfaceSourceWaylandSurface src = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
            src.display = display;
            src.surface = ptr(SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER);
            renderer.initialize(scene, shader, WGPUBackendType_Vulkan, &src.chain);
        }
        else
        {
            WGPUSurfaceSourceXlibWindow src = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
            src.display = ptr(SDL_PROP_WINDOW_X11_DISPLAY_POINTER);
            src.window = SDL_GetNumberProperty(p, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
            if (!src.display || !src.window)
                throw std::runtime_error("Expected X11 or Wayland");
            renderer.initialize(scene, shader, WGPUBackendType_Vulkan, &src.chain);
        }
#endif
    }
};
} // namespace Canis::WebGPU
