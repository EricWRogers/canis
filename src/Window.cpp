#include "PresentationTimings.hpp"
#include "GraphicsBackend.hpp"
#ifdef CANIS_WEBGPU_PREVIEW
#include "EditorGPU.hpp"
#endif
#include <Canis/EditorGraphics.hpp>
#include <Canis/Window.hpp>
#include <Canis/RenderMetrics.hpp>
#include <Canis/OpenGL.hpp>
#include <Canis/Debug.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_log.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <stb_image.h>

namespace Canis
{
    float Window::GetDisplayRefreshRate() const
    {
        const auto display = SDL_GetDisplayForWindow(static_cast<SDL_Window*>(m_window));
        const auto* mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr;
        if (!mode) return 0;
        const float rate = mode->refresh_rate_numerator > 0 && mode->refresh_rate_denominator > 0
            ? float(mode->refresh_rate_numerator) / mode->refresh_rate_denominator : mode->refresh_rate;
        return std::isfinite(rate) && rate > 0 ? rate : 0;
    }
    Window::Window(
        const char *title,
        int width,
        int height,
        bool _offscreen,
        WindowOptions _options)
    {
        m_offscreen = _offscreen;
#ifdef __linux__
        // GLX, detached editor windows and the headset mirror still use X11.
        // Native Wayland avoids an extra XWayland presentation round trip on
        // hybrid laptops. SDL honors an explicit SDL_VIDEO_DRIVER override.
        const bool nativePlayer = GraphicsBackend::webGPUOnly && !CANIS_EDITOR &&
            !_options.vrContext && !_offscreen && std::getenv("WAYLAND_DISPLAY");
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, nativePlayer ? "wayland,x11" : "x11");
#endif
        // FPS capture should keep the native pointer centered instead of
        // allowing its hidden absolute position to drift toward an edge.
        SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_MODE_CENTER, "1");
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD) == false)
        {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_Init Error: %s", SDL_GetError());
            std::exit(1);
        }

        if (!GraphicsBackend::webGPUOnly)
        {
#ifdef __EMSCRIPTEN__
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
            SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
#elif defined(__APPLE__)
            SDL_GL_SetAttribute(SDL_GL_ACCELERATED_VISUAL, 1);
            // Apple's core profile provides OpenGL 4.1 on these Intel/AMD Macs.
            // GLSL 330 remains usable; macOS cannot create the VR 4.5 context.
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
            SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#else
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, _options.vrContext ? 4 : 3);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, _options.vrContext ? 5 : 3);
            SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
        }

        m_screenWidth = width;
        m_screenHeight = height;
        m_renderWidth = width;
        m_renderHeight = height;

        SDL_WindowFlags windowFlags = GraphicsBackend::webGPUOnly ? 0 : SDL_WINDOW_OPENGL;
        if (_options.resizable && _options.mode != NativeWindowMode::FULLSCREEN)
            windowFlags |= SDL_WINDOW_RESIZABLE;
        if (_options.mode == NativeWindowMode::BORDERLESS)
            windowFlags |= SDL_WINDOW_BORDERLESS;
        else if (_options.mode == NativeWindowMode::FULLSCREEN)
            windowFlags |= SDL_WINDOW_FULLSCREEN;
        if (_options.startMaximized && _options.mode == NativeWindowMode::WINDOWED)
            windowFlags |= SDL_WINDOW_MAXIMIZED;
        if (m_offscreen)
            windowFlags |= SDL_WINDOW_HIDDEN;
        m_window = SDL_CreateWindow(title, width, height, windowFlags);
        if (!m_window)
        {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to create window: %s", SDL_GetError());
            std::exit(1);
        }

        if (GraphicsBackend::webGPUOnly)
        {
            Debug::Log("WebGPU native editor window (no OpenGL context)");
            return;
        }
        m_context = (void*)SDL_GL_CreateContext((SDL_Window*)m_window);
        if (!m_context)
        {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to create GL context: %s", SDL_GetError());
            std::exit(1);
        }

        

        InitGL();
        Debug::Log("Active GPU: %s",reinterpret_cast<const char*>(glGetString(GL_RENDERER)));

#ifdef __EMSCRIPTEN__
        SDL_GL_SetSwapInterval(static_cast<int>(VSYNC));
#else
        SDL_GL_SetSwapInterval(0);
#endif
    }

    Window::~Window()
    {
        if (m_context) { MakeContextCurrent(); RenderMetrics::Shutdown(); }
        if (m_context)
            SDL_GL_DestroyContext((SDL_GLContext)m_context);
        if (m_xrWindow) SDL_DestroyWindow(static_cast<SDL_Window*>(m_xrWindow));
        if (m_window)
            SDL_DestroyWindow((SDL_Window*)m_window);
        SDL_Quit();
        GraphicsBackend::webGPUOnly = false;
    }

    // The existing OpenXR extension requires a current WGL/GLX binding.
    // Keep its drawable separate from the WebGPU presentation surface.
    bool Window::PrepareXRBinding()
    {
        if (!GraphicsBackend::webGPUOnly || m_context) return MakeContextCurrent();
#ifdef __EMSCRIPTEN__
        return false;
#else
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
#ifdef __APPLE__
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
#else
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
#endif
        auto *binding = SDL_CreateWindow("Canis XR transfer", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (!binding) return false;
        auto context = SDL_GL_CreateContext(binding);
        glewExperimental = GL_TRUE;
        if (!context || !SDL_GL_MakeCurrent(binding,context) || glewInit() != GLEW_OK)
        {
            if (context) SDL_GL_DestroyContext(context);
            SDL_DestroyWindow(binding);
            return false;
        }
        m_xrWindow = binding;
        m_context = context;
        return true;
#endif
    }

    bool Window::MakeContextCurrent() const
    {
        if (GraphicsBackend::webGPUOnly && !m_context) return m_window != nullptr;
        if (m_window == nullptr || m_context == nullptr)
            return false;

        if (!SDL_GL_MakeCurrent(static_cast<SDL_Window*>(m_xrWindow ? m_xrWindow : m_window), static_cast<SDL_GLContext>(m_context)))
        {
            Debug::Warning("SDL_GL_MakeCurrent failed: %s", SDL_GetError());
            return false;
        }

        return true;
    }

    bool Window::HasDrawableSurface() const
    {
        if (m_window == nullptr || m_screenWidth <= 0 || m_screenHeight <= 0)
            return false;

        if (m_offscreen)
            return true;

        const Uint64 flags = SDL_GetWindowFlags(static_cast<SDL_Window*>(m_window));
        return (flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED)) == 0u;
    }

    void Window::LockMouse(bool _lock)
    {
        SDL_Window* mainWindow = static_cast<SDL_Window*>(m_window);
        SDL_Window* lockWindow = static_cast<SDL_Window*>(m_mouseLockWindow);
        (void)SDL_CaptureMouse(false);
        if (_lock)
        {
            m_mouseLock = true;
            m_mouseLockWindow = mainWindow;
            m_hasMouseLockRegion = false;
            RefreshMouseLock();
            return;
        }

        // Release whichever ImGui platform window owned capture, as well as
        // the main window in case capture was migrated between viewports.
        if (lockWindow != nullptr)
        {
            (void)SDL_SetWindowRelativeMouseMode(lockWindow, false);
            (void)SDL_SetWindowMouseGrab(lockWindow, false);
            (void)SDL_SetWindowMouseRect(lockWindow, nullptr);
        }
        if (mainWindow != nullptr && mainWindow != lockWindow)
        {
            (void)SDL_SetWindowRelativeMouseMode(mainWindow, false);
            (void)SDL_SetWindowMouseGrab(mainWindow, false);
            (void)SDL_SetWindowMouseRect(mainWindow, nullptr);
        }

        m_mouseLock = false;
        m_mouseLockWindow = nullptr;
        m_hasMouseLockRegion = false;
        (void)SDL_ShowCursor();
    }

    void Window::SetMouseLockRegion(
        void* _sdlWindow,
        int _x,
        int _y,
        int _width,
        int _height)
    {
        if (!m_mouseLock || _width <= 0 || _height <= 0)
            return;

        SDL_Window* newLockWindow = static_cast<SDL_Window*>(
            _sdlWindow != nullptr ? _sdlWindow : m_window);
        SDL_Window* oldLockWindow = static_cast<SDL_Window*>(m_mouseLockWindow);
        if (newLockWindow == nullptr)
            return;

        if (oldLockWindow != nullptr && oldLockWindow != newLockWindow)
        {
            (void)SDL_SetWindowRelativeMouseMode(oldLockWindow, false);
            (void)SDL_SetWindowMouseGrab(oldLockWindow, false);
            (void)SDL_SetWindowMouseRect(oldLockWindow, nullptr);
        }

        int windowWidth = 0;
        int windowHeight = 0;
        (void)SDL_GetWindowSize(newLockWindow, &windowWidth, &windowHeight);
        const int regionX = std::clamp(_x, 0, std::max(0, windowWidth - 1));
        const int regionY = std::clamp(_y, 0, std::max(0, windowHeight - 1));
        const int regionWidth = std::clamp(_width, 1, std::max(1, windowWidth - regionX));
        const int regionHeight = std::clamp(_height, 1, std::max(1, windowHeight - regionY));
        const bool regionChanged =
            oldLockWindow != newLockWindow ||
            !m_hasMouseLockRegion ||
            m_mouseLockRegionX != regionX ||
            m_mouseLockRegionY != regionY ||
            m_mouseLockRegionWidth != regionWidth ||
            m_mouseLockRegionHeight != regionHeight;

        m_mouseLockWindow = newLockWindow;
        m_hasMouseLockRegion = true;
        m_mouseLockRegionX = regionX;
        m_mouseLockRegionY = regionY;
        m_mouseLockRegionWidth = regionWidth;
        m_mouseLockRegionHeight = regionHeight;
        if (regionChanged)
        {
            const SDL_Rect region = {
                m_mouseLockRegionX,
                m_mouseLockRegionY,
                m_mouseLockRegionWidth,
                m_mouseLockRegionHeight
            };
            if (!SDL_SetWindowMouseRect(newLockWindow, &region))
                Debug::Warning("SDL_SetWindowMouseRect failed: %s", SDL_GetError());
        }
        RefreshMouseLock();
    }

    void Window::RefreshMouseLock()
    {
        if (!m_mouseLock)
            return;

        SDL_Window* lockWindow = static_cast<SDL_Window*>(
            m_mouseLockWindow != nullptr ? m_mouseLockWindow : m_window);
        if (lockWindow == nullptr)
            return;

        if (!SDL_GetWindowMouseGrab(lockWindow) &&
            !SDL_SetWindowMouseGrab(lockWindow, true))
        {
            Debug::Warning("SDL_SetWindowMouseGrab(true) failed: %s", SDL_GetError());
        }
        if (!SDL_GetWindowRelativeMouseMode(lockWindow) &&
            !SDL_SetWindowRelativeMouseMode(lockWindow, true))
        {
            Debug::Warning("SDL_SetWindowRelativeMouseMode(true) failed: %s", SDL_GetError());
            (void)SDL_SetWindowMouseGrab(lockWindow, false);
            (void)SDL_SetWindowMouseRect(lockWindow, nullptr);
            m_mouseLock = false;
            m_mouseLockWindow = nullptr;
            m_hasMouseLockRegion = false;
            (void)SDL_ShowCursor();
            return;
        }

        (void)SDL_HideCursor();
    }

    void Window::CenterMouse()
    {
        if (!MakeContextCurrent())
            return;

        SetMousePosition(m_renderWidth/2, m_renderHeight/2);
    }

    void Window::SetMousePosition(int _x, int _y)
    {
        if (!MakeContextCurrent())
            return;

        SDL_WarpMouseInWindow((SDL_Window*)m_window, _x, m_renderHeight - _y);
    }

    void Window::Clear() const
    {
        if (!m_context || GraphicsBackend::webGPUOnly) return;
        float r = m_clearColor.r;
        float g = m_clearColor.g;
        float b = m_clearColor.b;
        float a = m_clearColor.a;
        glClearColor(r, g, b, a);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }

    void Window::SetClearColor(Color _color)
    {
        m_clearColor = _color;
    }

    void Window::SwapBuffer() const
    {
        if (GraphicsBackend::webGPUOnly) return;
#if CANIS_EDITOR
        if (EditorGraphics::UsesWebGPU()) return;
#endif
        if (SDL_GL_SwapWindow(static_cast<SDL_Window *>(m_window)))
            RecordBenchmarkPresentation();
        else if (std::getenv("CANIS_BENCH_TIMING"))
            Debug::Warning("Benchmark missed presentation: %s", SDL_GetError());
    }

    void Window::SetWindowIcon(std::string _path)
    {
        stbi_set_flip_vertically_on_load(false);

        int w, h, channels;
        // force RGBA
        unsigned char* pixels = stbi_load(_path.c_str(), &w, &h, &channels, 4);
        if (!pixels)
        {
            Debug::Log("Failed to load icon '%s': %s", _path.c_str(), stbi_failure_reason());
            return;
        }

        SDL_Surface* surface = SDL_CreateSurfaceFrom(
            w,
            h,
            SDL_PIXELFORMAT_RGBA32,
            pixels,
            w * 4
        );

        if (!surface)
        {
            SDL_Log("Failed to create icon surface: %s", SDL_GetError());
            stbi_image_free(pixels);
            return;
        }
        
        SDL_SetWindowIcon((SDL_Window*)m_window, surface);

        SDL_DestroySurface(surface);
        stbi_image_free(pixels);
    }

    void Window::InitGL()
    {
#ifdef __EMSCRIPTEN__

#else
        if (!MakeContextCurrent())
            std::exit(1);
        
        glewExperimental = GL_TRUE; // required for core profile
        GLenum err = glewInit();
#if defined(__linux__) && defined(GLEW_ERROR_NO_GLX_DISPLAY)
        // SDL uses EGL on Wayland. GLEW has already loaded the core entry
        // points when its optional GLX initialization reports no X display.
        const auto *driver = SDL_GetCurrentVideoDriver();
        if (err == GLEW_ERROR_NO_GLX_DISPLAY && driver && SDL_strcmp(driver, "wayland") == 0 &&
            GLEW_VERSION_3_3 && glGetString(GL_VERSION))
            return;
#endif
        if (err != GLEW_OK)
        {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                        "GLEW initialization failed: %s",
                        (const char*)glewGetErrorString(err));
            std::exit(1);
        }
#endif
    }

    void Window::SetWindowSize(int _width, int _height)
    {
        if (_width == m_screenWidth && _height == m_screenHeight)
            return;

        m_resized = true;

        m_screenWidth = _width;
        m_screenHeight = _height;
        m_renderWidth = _width;
        m_renderHeight = _height;
    }

    void Window::SetRenderSize(int _width, int _height)
    {
        if (_width <= 0 || _height <= 0)
            return;

        m_renderWidth = _width;
        m_renderHeight = _height;
    }

    void Window::SetResized(bool _resized)
    {
        m_resized = _resized;
    }

    bool Window::IsResized()
    {
        return m_resized;
    }

    Window::Sync Window::GetSync()
    {
#ifdef CANIS_WEBGPU_PREVIEW
        if (!m_context && m_window)
            return SDL_GetBooleanProperty(SDL_GetWindowProperties(static_cast<SDL_Window*>(m_window)),
                                          WebGPU::immediateProperty, false) ? IMMEDIATE : VSYNC;
#endif
        if (!m_context) return VSYNC;
        int sync = 0;
        if (!SDL_GL_GetSwapInterval(&sync))
        {
            Debug::Warning("SDL_GL_GetSwapInterval failed: %s", SDL_GetError());
            return IMMEDIATE;
        }

        return static_cast<Sync>(sync);
    }

    void Window::SetSync(Sync _type)
    {
        if (!MakeContextCurrent())
            return;

        if (!m_context) return;
        if (!SDL_GL_SetSwapInterval(static_cast<int>(_type)))
        {
            Debug::Warning("SDL_GL_SetSwapInterval(%d) failed: %s", static_cast<int>(_type), SDL_GetError());

            // Adaptive sync is optional; fall back to normal VSync when unsupported.
            if (_type == ADAPTIVE)
            {
                if (!SDL_GL_SetSwapInterval(static_cast<int>(VSYNC)))
                    Debug::Warning("SDL_GL_SetSwapInterval(VSYNC) fallback failed: %s", SDL_GetError());
            }
        }
    }
} // namespace Canis
