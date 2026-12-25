#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/LayerStack.h"
#include "Engine/Core/Timestep.h"
#include "Engine/Core/Window.h"
#include "Engine/Events/ApplicationEvent.h"

#include <string>
#include <string_view>

int main(int argc, char** argv);

namespace Engine
{
    class ImGuiLayer;

    struct ApplicationCommandLineArgs
    {
        int Count = 0;
        char** Args = nullptr;

        const char* operator[](int index) const;
        bool HasFlag(std::string_view flag) const;
        std::string_view GetOptionValue(std::string_view option) const;
    };

    struct ApplicationSpecification
    {
        std::string Name = "Spiral Application";
        std::string WorkingDirectory;
        ApplicationCommandLineArgs CommandLineArgs;
        WindowSpecification Window;
        u32 MaxFrames = 3;
    };

    class Application
    {
    public:
        explicit Application(ApplicationSpecification specification);
        virtual ~Application();

        void OnEvent(Event& event);
        Layer* PushLayer(Scope<Layer> layer);
        Layer* PushOverlay(Scope<Layer> layer);
        void SetImGuiLayer(ImGuiLayer* layer);
        void Close();

        Window& GetWindow() { return *m_Window; }
        const ApplicationSpecification& GetSpecification() const { return m_Specification; }
        u64 GetFrameIndex() const { return m_FrameIndex; }

        static Application& Get();
        // Nobody is there to answer a question or to read a message. Set before the window and
        // the renderer start, and kept when they fail and no Application exists.
        static bool IsUnattended();

    private:
        void Run();
        bool OnWindowClose(WindowCloseEvent& event);
        bool OnWindowResize(WindowResizeEvent& event);

    private:
        ApplicationSpecification m_Specification;
        Scope<Window> m_Window;
        LayerStack m_LayerStack;
        ImGuiLayer* m_ImGuiLayer = nullptr;
        bool m_Running = true;
        bool m_Minimized = false;
        u64 m_FrameIndex = 0;
        bool m_FrameLifecycleTelemetrySmokeComplete = false;
        bool m_SmoothFrametimeTargetChangeApplied = false;
        double m_SmoothFrametimeOldTargetFramesPerSecond = 0.0;
        double m_SmoothFrametimeNewTargetFramesPerSecond = 0.0;
        bool m_FramePacingBenchmarkStarted = false;
        bool m_FramePacingAttachmentCheckResolved = false;
        bool m_FramePacingAttachmentReleased = false;
        std::string m_FramePacingAttachmentRunId;
        u32 m_FramePacingAttachmentProcessId = 0;
        std::string m_FramePacingAttachmentExecutablePath;
        u64 m_FramePacingAttachmentQpcFrequency = 0;
        bool m_OpticalTriggerArmed = false;
        bool m_OpticalTriggerSynthetic = false;
        bool m_OpticalCapturePublished = false;
        std::string m_OpticalTriggerId;
        u64 m_OpticalTriggerSequence = 0;

        static Application* s_Instance;

        friend int ::main(int argc, char** argv);
        // Test-facing seam: lets a deterministic test drive Run() on a headless
        // Application. Production code never names it.
        friend struct ApplicationTestAccess;
    };

    Application* CreateApplication(ApplicationCommandLineArgs args);

    // A run without a window, one for a smoke, capture or benchmark, and one whose window
    // stays in the background (scripts, agent shells) have nobody in front of them. An automated
    // run is known by its arguments, also when GE_BACKGROUND_WINDOW=0 shows its window.
    bool IsUnattendedLaunch(const ApplicationSpecification& specification, bool backgroundWindow);

    // Creates the application. When its graphics API cannot start and the renderer allows it,
    // everything of the first try is gone before the second one starts with the other API.
    Application* StartApplication(ApplicationCommandLineArgs args, Application* (*create)(ApplicationCommandLineArgs));

    // Puts the reason of a failed run in front of the person: a native message window on
    // Windows. Elsewhere it is the last line on standard error, which main() writes anyway.
    void ShowFailureToPerson(std::string_view reason, bool started);

    // Process teardown order owned by main(). Layers raise their job
    // cancellation in OnDetach (Fab import, project validation), so the
    // application must be destroyed before the job system joins its workers:
    // the reverse order blocks shutdown until every uncancelled job has run to
    // completion and cancels it only after it finished.
    void DestroyApplicationThenShutdownJobs(Application* application);
}
