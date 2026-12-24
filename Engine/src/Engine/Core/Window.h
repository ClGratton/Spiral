#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Events/Event.h"

#include <functional>
#include <string>

namespace Engine
{
    enum class WindowGraphicsAPI
    {
        Default,
        OpenGL,
        None
    };

    enum class CursorMode
    {
        Normal,
        Disabled
    };

    // Ratio of pixel density to the platform default; 1.0 when unscaled or unknown.
    struct WindowContentScale
    {
        float X = 1.0f;
        float Y = 1.0f;
    };

    struct WindowSpecification
    {
        std::string Title = "Spiral";
        u32 Width = 1280;
        u32 Height = 720;
        bool Headless = false;
        WindowGraphicsAPI GraphicsAPI = WindowGraphicsAPI::Default;
        // Automated runs: never take keyboard focus or come in front of the user's window.
        bool Background = false;
    };

    class Window
    {
    public:
        using EventCallbackFn = std::function<void(Event&)>;

        virtual ~Window() = default;

        virtual void PollEvents() = 0;
        // Dispatches pending events like PollEvents, but first blocks for at most
        // timeoutSeconds when none are queued, so an idle loop sleeps.
        virtual void WaitEvents(double timeoutSeconds) = 0;
        virtual u32 GetWidth() const = 0;
        virtual u32 GetHeight() const = 0;
        virtual const std::string& GetTitle() const = 0;
        virtual void SetTitle(const std::string& title) = 0;
        // Withdraws a close request that a layer refused.
        virtual void CancelClose() = 0;
        virtual bool ShouldClose() const = 0;
        // A window kept off screen and unfocused, for a run nobody is watching.
        virtual bool IsBackground() const { return false; }
        virtual void RequestClose() = 0;
        virtual void SetSize(u32 width, u32 height) = 0;
        virtual void SwapBuffers() = 0;
        virtual void SetCursorMode(CursorMode mode) = 0;
        virtual void GetCursorPosition(double& outX, double& outY) const = 0;
        virtual void SetCursorPosition(double x, double y) = 0;
        virtual WindowContentScale GetContentScale() const = 0;
        virtual void* GetNativeWindow() const = 0;
        virtual void SetEventCallback(EventCallbackFn callback) = 0;

        static Scope<Window> Create(const WindowSpecification& specification);
    };
}
