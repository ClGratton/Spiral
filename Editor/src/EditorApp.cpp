#include "EditorLayer.h"

#include <Engine.h>
#include <Engine/Core/EntryPoint.h>
#include <Engine/Renderer/FramePacingBenchmark.h>

#include <algorithm>
#include <cstdlib>
#include <string>

class EditorApplication final : public Engine::Application
{
public:
    explicit EditorApplication(const Engine::ApplicationSpecification& specification)
        : Engine::Application(specification)
    {
        if (!specification.Window.Headless)
            SetImGuiLayer(static_cast<Engine::ImGuiLayer*>(PushOverlay(Engine::CreateScope<Engine::ImGuiLayer>())));

        PushLayer(Engine::CreateScope<EditorLayer>());
    }
};

Engine::Application* Engine::CreateApplication(ApplicationCommandLineArgs args)
{
    ApplicationSpecification specification;
    specification.Name = "Spiral Editor";
    specification.CommandLineArgs = args;
    specification.Window.Width = 1600;
    specification.Window.Height = 900;
    specification.Window.Headless = args.HasFlag("--headless");
    if (args.HasFlag("--renderer-vulkan") || args.HasFlag("--vulkan-render-smoke"))
        specification.Window.GraphicsAPI = WindowGraphicsAPI::None;
    const bool extendedSmoke = args.HasFlag("--asset-watch-smoke")
        || args.HasFlag("--gltf-import-smoke")
        || args.HasFlag("--material-asset-smoke")
        || args.HasFlag("--project-save-smoke")
        || args.HasFlag("--undo-redo-smoke")
        || args.HasFlag("--frame-task-graph-smoke")
        || args.HasFlag("--frame-lifecycle-telemetry-smoke")
        || args.HasFlag("--smooth-frametime-candidate-smoke")
        || args.HasFlag("--optical-input-correlation-smoke")
        || args.HasFlag("--frame-pacing-benchmark")
        || args.HasFlag("--editor-settings-smoke")
        || args.HasFlag("--color-pipeline-settings-smoke")
        || args.HasFlag("--scene-authoring-smoke")
        || args.HasFlag("--scene-render-snapshot-smoke")
        || args.HasFlag("--scene-origin-raster-smoke")
        || args.HasFlag("--editor-control-mailbox-smoke")
        || args.HasFlag("--editor-control-durability-smoke")
        || args.HasFlag("--editor-control-rollback-failure-smoke")
        || args.HasFlag("--editor-control-postcommit-rollback-failure-smoke")
        || args.HasFlag("--live-d3d12-pipeline-rebuild-smoke");
    const size_t benchmarkSamples = Engine::ResolveFramePacingBenchmarkSampleCount(
        args.GetOptionValue("--frame-pacing-benchmark-frames"));
    specification.MaxFrames = args.HasFlag("--live-d3d12-pipeline-rebuild-smoke") ? 900 : (args.HasFlag("--vulkan-render-smoke")
        ? 60
        : (args.HasFlag("--frame-pacing-benchmark") ? static_cast<Engine::u32>(benchmarkSamples + 30) : ((args.HasFlag("--presentation-policy-smoke") || args.HasFlag("--frame-lifecycle-telemetry-smoke") || args.HasFlag("--smooth-frametime-candidate-smoke")) ? 12
            : (args.HasFlag("--scene-origin-raster-smoke") ? 5 : (args.HasFlag("--editor-control-mailbox-smoke") ? 5 : (extendedSmoke ? 4 : (args.HasFlag("--smoke-test") ? 2 : 0)))))));

    // "--capture-viewport-frame=N" captures after the panel layout has settled and then closes.
    if (const std::string_view captureFrame = args.GetOptionValue("--capture-viewport-frame"); !captureFrame.empty())
        specification.MaxFrames = static_cast<Engine::u32>(std::clamp(std::atoi(std::string(captureFrame).c_str()), 2, 600));

    return new EditorApplication(specification);
}
