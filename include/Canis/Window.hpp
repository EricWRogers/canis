#pragma once
#include <Canis/Math.hpp>

#include <string>

namespace Canis
{
    enum class NativeWindowMode
    {
        WINDOWED,
        BORDERLESS,
        FULLSCREEN,
    };

    struct WindowOptions
    {
        NativeWindowMode mode = NativeWindowMode::WINDOWED;
        bool resizable = true;
        bool startMaximized = false;
        bool vrContext = false;
    };

    class Window
    {
    public:
        typedef enum Sync
        {
            IMMEDIATE = 0,
            VSYNC = 1,
            ADAPTIVE = -1
        } Sync;

        Window(
            const char *title,
            int width,
            int height,
            bool _offscreen = false,
            WindowOptions _options = {});
        ~Window();

        // Gameplay/render surface size (current game view target).
        int GetScreenWidth() { return m_renderWidth; }
        int GetScreenHeight() { return m_renderHeight; }

        // Native SDL window pixel size.
        int GetWindowWidth() { return m_screenWidth; }
        int GetWindowHeight() { return m_screenHeight; }

        bool IsMouseLocked() { return m_mouseLock; }
        void LockMouse(bool _lock);
        void SetMouseLockRegion(void* _sdlWindow, int _x, int _y, int _width, int _height);
        void RefreshMouseLock();
        void CenterMouse();
        void SetMousePosition(int _x, int _y);
        void RequestClose() { m_shouldClose = true; }
        bool ShouldClose() const { return m_shouldClose; }
        bool MakeContextCurrent() const;
        bool HasDrawableSurface() const;

        void Clear() const;
        void SetClearColor(Color _color);
        Color GetClearColor() { return m_clearColor; }
        void SwapBuffer() const;

        void SetWindowIcon(std::string _path);

        void SetWindowSize(int _width, int _height);
        void SetRenderSize(int _width, int _height);
        void SetResized(bool _resized);
        bool IsResized();

        void* GetSDLWindow() { return m_window; }
        bool PrepareXRBinding();
        void* GetGLContext() { return m_context; }

        Sync GetSync();
        void SetSync(Sync _type);
        float GetDisplayRefreshRate() const;

    private:
        void* m_window = nullptr;
        void* m_context = nullptr;
        void* m_xrWindow = nullptr;

        Color m_clearColor;

        bool m_shouldClose = false;
        bool m_resized = false;

        int m_screenWidth = 0;
        int m_screenHeight = 0;
        int m_renderWidth = 0;
        int m_renderHeight = 0;

        bool m_mouseLock = false;
        void* m_mouseLockWindow = nullptr;
        bool m_hasMouseLockRegion = false;
        int m_mouseLockRegionX = 0;
        int m_mouseLockRegionY = 0;
        int m_mouseLockRegionWidth = 0;
        int m_mouseLockRegionHeight = 0;
        bool m_offscreen = false;

        void InitGL();
    };

} // namespace Canis
