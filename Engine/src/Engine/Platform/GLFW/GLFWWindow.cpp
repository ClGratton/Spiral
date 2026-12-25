#include "Engine/Platform/WindowBackgroundPolicy.h"
#include "Engine/Platform/GLFW/GLFWWindow.h"

#include "Engine/Core/Log.h"
#include "Engine/Events/ApplicationEvent.h"
#include "Engine/Events/KeyEvent.h"
#include "Engine/Events/MouseEvent.h"
#include "Engine/Platform/InputTranslation.h"

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <Windows.h>
    #include <crtdbg.h>
    #include <cstdlib>
#endif

#include <GLFW/glfw3.h>
#if defined(_WIN32)
    #define GLFW_EXPOSE_NATIVE_WIN32
    #include <GLFW/glfw3native.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

namespace Engine
{
    namespace
    {
        static_assert(GlfwInputValues::ActionRelease == GLFW_RELEASE);
        static_assert(GlfwInputValues::ActionPress == GLFW_PRESS);
        static_assert(GlfwInputValues::ActionRepeat == GLFW_REPEAT);
        static_assert(GlfwInputValues::ModShift == GLFW_MOD_SHIFT);
        static_assert(GlfwInputValues::ModControl == GLFW_MOD_CONTROL);
        static_assert(GlfwInputValues::ModAlt == GLFW_MOD_ALT);
        static_assert(GlfwInputValues::ModSuper == GLFW_MOD_SUPER);
        static_assert(GlfwInputValues::ModCapsLock == GLFW_MOD_CAPS_LOCK);
        static_assert(GlfwInputValues::ModNumLock == GLFW_MOD_NUM_LOCK);

        u32 s_GLFWWindowCount = 0;

        void GLFWErrorCallback(int error, const char* description)
        {
            Log::Error("GLFW error ", error, ": ", description);
        }

#if defined(_WIN32)
        // Covers every window of this thread, including ImGui detached panels:
        // new top-level windows go to the bottom of the z-order and activation is refused.
        LRESULT CALLBACK BackgroundWindowHook(int code, WPARAM wParam, LPARAM lParam)
        {
            if (code == HCBT_CREATEWND)
            {
                CBT_CREATEWNDW* create = reinterpret_cast<CBT_CREATEWNDW*>(lParam);
                if (!(create->lpcs->style & WS_CHILD))
                    create->hwndInsertAfter = HWND_BOTTOM;
            }
            else if (code == HCBT_ACTIVATE)
                return 1;
            return CallNextHookEx(nullptr, code, wParam, lParam);
        }

        // GLFW answers every session end query with yes, so the main window asks first.
        // https://learn.microsoft.com/windows/win32/shutdown/shutdown-changes-for-windows-vista
        constexpr wchar_t kEventCallbackProperty[] = L"SpiralEventCallback";
        WNDPROC s_GLFWWindowProcedure = nullptr;

        LRESULT CALLBACK SessionEndProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
        {
            auto* callback = static_cast<Window::EventCallbackFn*>(GetPropW(window, kEventCallbackProperty));
            if (message == WM_QUERYENDSESSION && callback && *callback)
            {
                ShutdownBlockReasonDestroy(window);
                SessionEndQueryEvent event;
                (*callback)(event);
                if (!event.Handled)
                    return TRUE;
                ShutdownBlockReasonCreate(window, L"The project has unsaved changes.");
                return FALSE;
            }
            if (message == WM_ENDSESSION)
                ShutdownBlockReasonDestroy(window);
            if (message == WM_NCDESTROY)
                RemovePropW(window, kEventCallbackProperty);
            return CallWindowProcW(s_GLFWWindowProcedure, window, message, wParam, lParam);
        }
#endif
    }

    bool ResolveBackgroundWindow(bool requested)
    {
        return ResolveBackgroundWindow(requested, std::getenv("GE_BACKGROUND_WINDOW"),
            std::getenv("CLAUDECODE") || std::getenv("CODEX_THREAD_ID"));
    }

    GLFWWindow::GLFWWindow(WindowSpecification specification)
        : m_Specification(std::move(specification))
    {
        // Supervised script children and agent shells, including direct Window users.
        m_Specification.Background = ResolveBackgroundWindow(m_Specification.Background);

        Initialize();
    }

    GLFWWindow::~GLFWWindow()
    {
        Shutdown();
    }

    void GLFWWindow::Initialize()
    {
        m_Data.Title = m_Specification.Title;
        m_Data.Width = m_Specification.Width;
        m_Data.Height = m_Specification.Height;

        if (s_GLFWWindowCount == 0)
        {
            // GLFW documents the error callback as valid before glfwInit, and an
            // init failure (no display server, missing platform library) reports
            // its only diagnosis through it.
            glfwSetErrorCallback(GLFWErrorCallback);
            if (!glfwInit())
            {
                const char* description = nullptr;
                glfwGetError(&description);
                throw std::runtime_error(description && *description
                    ? std::string("Could not initialize GLFW: ") + description
                    : std::string("Could not initialize GLFW"));
            }
        }

        WindowGraphicsAPI graphicsAPI = m_Specification.GraphicsAPI;
        if (graphicsAPI == WindowGraphicsAPI::Default)
        {
#if defined(GE_HAS_NVRHI_D3D12) || defined(GE_HAS_NVRHI_VULKAN)
            graphicsAPI = WindowGraphicsAPI::None;
#else
            graphicsAPI = WindowGraphicsAPI::OpenGL;
#endif
        }

        m_UsesOpenGLContext = graphicsAPI == WindowGraphicsAPI::OpenGL;
        if (m_UsesOpenGLContext)
        {
            glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_API);
            glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 2);
            glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);
        }
        else
        {
            glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        }

        const int focus = m_Specification.Background ? GLFW_FALSE : GLFW_TRUE;
        glfwWindowHint(GLFW_FOCUSED, focus);
        glfwWindowHint(GLFW_FOCUS_ON_SHOW, focus);
#if defined(_WIN32)
        if (m_Specification.Background)
        {
            static const HHOOK hook = SetWindowsHookExW(WH_CBT, BackgroundWindowHook, nullptr, GetCurrentThreadId());
            if (!hook)
                throw std::runtime_error("Could not install the background-window hook");
            // A CRT assert or crash dialog would block the run and take focus: report to stderr instead.
            SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
            _set_error_mode(_OUT_TO_STDERR);
            _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
            _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
            _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
            _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
            _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
            // Created hidden, then shown at the bottom of the z-order below.
            glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
            Log::Info("Automated run: window opens in the background without focus");
        }
#endif

        m_Window = glfwCreateWindow(static_cast<int>(m_Data.Width), static_cast<int>(m_Data.Height), m_Data.Title.c_str(), nullptr, nullptr);
        if (!m_Window)
        {
            if (s_GLFWWindowCount == 0)
                glfwTerminate();
            throw std::runtime_error("Could not create GLFW window");
        }
        ++s_GLFWWindowCount;

#if defined(_WIN32)
        if (m_Specification.Background)
        {
            const HWND handle = glfwGetWin32Window(m_Window);
            SetWindowLongPtrW(handle, GWL_EXSTYLE, (GetWindowLongPtrW(handle, GWL_EXSTYLE) | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW);
            // Right of every monitor: the person keeps the whole desktop, and rendering and present still run.
            const int offscreenX = GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) + 100;
            int x = offscreenX;
            int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
            // The caller may name another place, such as a virtual monitor: "x,y".
            int requestedX = 0;
            int requestedY = 0;
            const char* position = std::getenv("GE_BACKGROUND_WINDOW_POSITION");
            if (position && std::sscanf(position, "%d,%d", &requestedX, &requestedY) == 2)
            {
                x = requestedX;
                y = requestedY;
            }
            // Windows holds a framed window to the size of the desktop; a capture may ask for more.
            glfwSetWindowSizeLimits(m_Window, GLFW_DONT_CARE, GLFW_DONT_CARE,
                static_cast<int>(m_Data.Width), static_cast<int>(m_Data.Height));
            glfwSetWindowSize(m_Window, static_cast<int>(m_Data.Width), static_cast<int>(m_Data.Height));
            glfwSetWindowSizeLimits(m_Window, GLFW_DONT_CARE, GLFW_DONT_CARE, 16384, 16384);
            SetWindowPos(handle, HWND_BOTTOM, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
#endif

        if (m_UsesOpenGLContext)
        {
            glfwMakeContextCurrent(m_Window);
            glfwSwapInterval(1);
        }

        glfwSetWindowUserPointer(m_Window, &m_Data);
#if defined(_WIN32)
        SetPropW(glfwGetWin32Window(m_Window), kEventCallbackProperty, &m_Data.EventCallback);
        s_GLFWWindowProcedure = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(glfwGetWin32Window(m_Window),
            GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(SessionEndProcedure)));
#endif

        glfwSetWindowCloseCallback(m_Window, [](GLFWwindow* window)
        {
            WindowData& data = *static_cast<WindowData*>(glfwGetWindowUserPointer(window));
            WindowCloseEvent event;
            if (data.EventCallback)
                data.EventCallback(event);
        });

        glfwSetWindowSizeCallback(m_Window, [](GLFWwindow* window, int width, int height)
        {
            WindowData& data = *static_cast<WindowData*>(glfwGetWindowUserPointer(window));
            data.Width = static_cast<u32>(width);
            data.Height = static_cast<u32>(height);

            WindowResizeEvent event(data.Width, data.Height);
            if (data.EventCallback)
                data.EventCallback(event);
        });

        glfwSetWindowFocusCallback(m_Window, [](GLFWwindow* window, int focused)
        {
            WindowData& data = *static_cast<WindowData*>(glfwGetWindowUserPointer(window));
            WindowFocusEvent event(focused == GLFW_TRUE);
            if (data.EventCallback)
                data.EventCallback(event);
        });

        glfwSetDropCallback(m_Window, [](GLFWwindow* window, int pathCount, const char* paths[])
        {
            WindowData& data = *static_cast<WindowData*>(glfwGetWindowUserPointer(window));
            if (!data.EventCallback)
                return;

            std::vector<std::string> droppedPaths;
            droppedPaths.reserve(static_cast<size_t>(pathCount));
            for (int pathIndex = 0; pathIndex < pathCount; ++pathIndex)
                droppedPaths.emplace_back(paths[pathIndex]);

            FileDropEvent event(std::move(droppedPaths));
            data.EventCallback(event);
        });

        glfwSetKeyCallback(m_Window, [](GLFWwindow* window, int key, int scancode, int action, int mods)
        {
            WindowData& data = *static_cast<WindowData*>(glfwGetWindowUserPointer(window));
            DispatchGlfwKey(key, scancode, action, mods, data.EventCallback);
        });

        glfwSetMouseButtonCallback(m_Window, [](GLFWwindow* window, int button, int action, int mods)
        {
            WindowData& data = *static_cast<WindowData*>(glfwGetWindowUserPointer(window));
            DispatchGlfwMouseButton(button, action, mods, data.EventCallback);
        });

        glfwSetScrollCallback(m_Window, [](GLFWwindow* window, double xOffset, double yOffset)
        {
            WindowData& data = *static_cast<WindowData*>(glfwGetWindowUserPointer(window));
            MouseScrolledEvent event(static_cast<float>(xOffset), static_cast<float>(yOffset));
            if (data.EventCallback)
                data.EventCallback(event);
        });

        glfwSetCursorPosCallback(m_Window, [](GLFWwindow* window, double x, double y)
        {
            WindowData& data = *static_cast<WindowData*>(glfwGetWindowUserPointer(window));
            MouseMovedEvent event(static_cast<float>(x), static_cast<float>(y));
            if (data.EventCallback)
                data.EventCallback(event);
        });

        glfwSetCharCallback(m_Window, [](GLFWwindow* window, unsigned int codePoint)
        {
            WindowData& data = *static_cast<WindowData*>(glfwGetWindowUserPointer(window));
            DispatchGlfwChar(codePoint, data.EventCallback);
        });

        glfwSetCursorEnterCallback(m_Window, [](GLFWwindow* window, int entered)
        {
            WindowData& data = *static_cast<WindowData*>(glfwGetWindowUserPointer(window));
            DispatchGlfwCursorEnter(entered, data.EventCallback);
        });

        glfwSetWindowContentScaleCallback(m_Window, [](GLFWwindow* window, float xScale, float yScale)
        {
            WindowData& data = *static_cast<WindowData*>(glfwGetWindowUserPointer(window));
            if (!IsValidContentScale(xScale, yScale))
                return;

            data.ContentScale = { xScale, yScale };
            DispatchGlfwContentScale(xScale, yScale, data.EventCallback);
        });

        // Without this GLFW omits Caps Lock and Num Lock from the key and mouse-button mods.
        glfwSetInputMode(m_Window, GLFW_LOCK_KEY_MODS, GLFW_TRUE);

        float contentScaleX = 1.0f;
        float contentScaleY = 1.0f;
        glfwGetWindowContentScale(m_Window, &contentScaleX, &contentScaleY);
        if (IsValidContentScale(contentScaleX, contentScaleY))
            m_Data.ContentScale = { contentScaleX, contentScaleY };

        Log::Info("Created GLFW window: ", m_Data.Title, " (", m_Data.Width, "x", m_Data.Height, ")");
    }

    void GLFWWindow::Shutdown()
    {
        if (!m_Window)
            return;

        glfwDestroyWindow(m_Window);
        m_Window = nullptr;

        if (s_GLFWWindowCount == 0)
        {
            Log::Error("GLFW window count underflow during shutdown");
            return;
        }

        --s_GLFWWindowCount;
        if (s_GLFWWindowCount == 0)
            glfwTerminate();

        Log::Info("Destroyed GLFW window: ", m_Data.Title);
    }

    void GLFWWindow::PollEvents()
    {
        glfwPollEvents();
    }

    void GLFWWindow::WaitEvents(double timeoutSeconds)
    {
        if (timeoutSeconds > 0.0)
            glfwWaitEventsTimeout(timeoutSeconds);
        else
            glfwPollEvents();
    }

    void GLFWWindow::CancelClose()
    {
        if (!m_Window)
            return;
        glfwSetWindowShouldClose(m_Window, GLFW_FALSE);
        // The question must be visible: a close from the taskbar can hit a minimized window.
        if (!glfwGetWindowAttrib(m_Window, GLFW_ICONIFIED))
            return;
#if defined(_WIN32)
        if (m_Specification.Background)
        {
            ShowWindow(glfwGetWin32Window(m_Window), SW_SHOWNOACTIVATE);
            return;
        }
#endif
        glfwRestoreWindow(m_Window);
    }

    void GLFWWindow::SetTitle(const std::string& title)
    {
        m_Data.Title = title;
        if (m_Window)
            glfwSetWindowTitle(m_Window, title.c_str());
    }

    bool GLFWWindow::ShouldClose() const
    {
        return m_Window && glfwWindowShouldClose(m_Window);
    }

    void GLFWWindow::RequestClose()
    {
        if (m_Window)
            glfwSetWindowShouldClose(m_Window, GLFW_TRUE);
    }

    void GLFWWindow::SetSize(u32 width, u32 height)
    {
        if (m_Window)
            glfwSetWindowSize(m_Window, static_cast<int>(width), static_cast<int>(height));
    }

    void GLFWWindow::SwapBuffers()
    {
        if (m_Window && m_UsesOpenGLContext)
            glfwSwapBuffers(m_Window);
    }

    void GLFWWindow::SetCursorMode(CursorMode mode)
    {
        // An automated window never grabs or moves the person's cursor.
        if (m_Window && !m_Specification.Background)
            glfwSetInputMode(m_Window, GLFW_CURSOR, mode == CursorMode::Disabled ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    }

    void GLFWWindow::GetCursorPosition(double& outX, double& outY) const
    {
        outX = 0.0;
        outY = 0.0;
        if (m_Window)
            glfwGetCursorPos(m_Window, &outX, &outY);
    }

    void GLFWWindow::SetCursorPosition(double x, double y)
    {
        if (m_Window && !m_Specification.Background)
            glfwSetCursorPos(m_Window, x, y);
    }
}
