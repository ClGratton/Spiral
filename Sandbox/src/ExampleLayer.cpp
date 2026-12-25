#include "ExampleLayer.h"

ExampleLayer::ExampleLayer()
    : Engine::Layer("ExampleLayer")
{
}

void ExampleLayer::OnAttach()
{
    Engine::Log::Info("Sandbox example layer attached");
    // The Sandbox draws no text, so its window title carries the notice.
    if (const Engine::RendererStartFallback* fallback = Engine::Renderer::GetStartFallback())
    {
        Engine::Window& window = Engine::Application::Get().GetWindow();
        window.SetTitle(window.GetTitle() + " - running on " + fallback->RunningName + ": " + fallback->FailedName
            + " could not start (" + fallback->Reason + ")");
        Engine::Log::Info("Window title: ", window.GetTitle());
    }
}

void ExampleLayer::OnDetach()
{
    Engine::Log::Info("Sandbox example layer detached");
}

void ExampleLayer::OnUpdate(Engine::Timestep timestep)
{
    ++m_FrameCounter;
    Engine::Log::Info("Sandbox frame ", m_FrameCounter, " dt=", timestep.GetMilliseconds(), "ms");
}
