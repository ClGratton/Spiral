#include "Engine/Renderer/SceneRenderingSettings.h"

#include "Engine/Core/Application.h"
#include "Engine/Renderer/Renderer.h"
#include "Engine/Renderer/SceneMultisampling.h"

#include <bit>

namespace Engine
{
    namespace
    {
        SceneRenderingSettings s_SceneRenderingSettings;
        SceneRenderingStatus s_SceneRenderingStatus;
    }

    const char* ToString(SceneEdgeCleanup cleanup)
    {
        switch (cleanup)
        {
            case SceneEdgeCleanup::None: return "none";
            case SceneEdgeCleanup::Cmaa2: return "cmaa2";
            case SceneEdgeCleanup::Fxaa: return "fxaa";
        }
        return "unknown";
    }

    bool ParseSceneEdgeCleanup(std::string_view text, SceneEdgeCleanup& outCleanup)
    {
        for (const SceneEdgeCleanup cleanup :
            { SceneEdgeCleanup::None, SceneEdgeCleanup::Cmaa2, SceneEdgeCleanup::Fxaa })
            if (text == ToString(cleanup))
            {
                outCleanup = cleanup;
                return true;
            }
        return false;
    }

    const char* ToString(SceneAmbientOcclusion quality)
    {
        switch (quality)
        {
            case SceneAmbientOcclusion::Off: return "off";
            case SceneAmbientOcclusion::Low: return "low";
            case SceneAmbientOcclusion::Medium: return "medium";
            case SceneAmbientOcclusion::High: return "high";
        }
        return "unknown";
    }

    bool ParseSceneAmbientOcclusion(std::string_view text, SceneAmbientOcclusion& outQuality)
    {
        for (const SceneAmbientOcclusion quality : { SceneAmbientOcclusion::Off, SceneAmbientOcclusion::Low,
                 SceneAmbientOcclusion::Medium, SceneAmbientOcclusion::High })
            if (text == ToString(quality))
            {
                outQuality = quality;
                return true;
            }
        return false;
    }

    bool IsValidSceneRenderingSettings(const SceneRenderingSettings& settings)
    {
        return std::has_single_bit(settings.SampleCount) && settings.SampleCount <= 8
            && (settings.Cleanup == SceneEdgeCleanup::None || settings.Cleanup == SceneEdgeCleanup::Cmaa2
                || settings.Cleanup == SceneEdgeCleanup::Fxaa)
            && std::has_single_bit(settings.ShadowResolution)
            && settings.ShadowResolution >= 512 && settings.ShadowResolution <= 4096
            && (settings.ShadowFilterTexels == 1 || settings.ShadowFilterTexels == 3
                || settings.ShadowFilterTexels == 5)
            && settings.AmbientOcclusion <= SceneAmbientOcclusion::High
            && settings.AmbientOcclusionRadius >= 0.05 && settings.AmbientOcclusionRadius <= 10.0
            && settings.AmbientOcclusionStrength >= 0.0 && settings.AmbientOcclusionStrength <= 4.0;
    }

    SceneRenderingStatus ResolveSceneRenderingSettings(const SceneRenderingSettings& requested,
        const RHI::DeviceCapabilities& capabilities, std::string_view sampleCountOverride,
        std::string_view cleanupOverride)
    {
        SceneRenderingStatus status;
        status.Active = requested;
        status.Active.SampleCount = SelectSceneSampleCount(
            capabilities, sampleCountOverride, requested.SampleCount);
        if (!sampleCountOverride.empty())
            status.Fallback = "Multisampling is set by --scene-sample-count.";
        else if (status.Active.SampleCount != requested.SampleCount)
            status.Fallback = "This GPU does not support "
                + std::to_string(requested.SampleCount) + "x multisampling.";
        if (ParseSceneEdgeCleanup(cleanupOverride, status.Active.Cleanup))
            status.Fallback += std::string(status.Fallback.empty() ? "" : " ")
                + "Edge cleanup is set by --scene-edge-cleanup.";
        return status;
    }

    SceneRenderingStatus ResolveSceneRenderingSettings(const RHI::DeviceCapabilities& capabilities)
    {
        const ApplicationCommandLineArgs& args = Application::Get().GetSpecification().CommandLineArgs;
        return ResolveSceneRenderingSettings(s_SceneRenderingSettings, capabilities,
            args.GetOptionValue("--scene-sample-count"), args.GetOptionValue("--scene-edge-cleanup"));
    }

    bool Renderer::SetSceneRenderingSettings(const SceneRenderingSettings& settings)
    {
        if (!IsValidSceneRenderingSettings(settings))
            return false;
        s_SceneRenderingSettings = settings;
        return true;
    }

    SceneRenderingSettings Renderer::GetSceneRenderingSettings()
    {
        return s_SceneRenderingSettings;
    }

    void Renderer::PublishSceneRenderingStatus(SceneRenderingStatus status)
    {
        s_SceneRenderingStatus = std::move(status);
    }

    const SceneRenderingStatus& Renderer::GetSceneRenderingStatus()
    {
        return s_SceneRenderingStatus;
    }
}
