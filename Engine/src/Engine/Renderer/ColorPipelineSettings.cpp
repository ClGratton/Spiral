#include "Engine/Renderer/Renderer.h"

namespace Engine
{
    namespace
    {
        RendererColorPipelineSettings s_ColorPipelineSettings;
        double s_SceneExposureEV100 = 0.0;
    }

    bool Renderer::SetColorPipelineSettings(const RendererColorPipelineSettings& settings)
    {
        if (!IsValidRendererColorPipelineSettings(settings))
            return false;
        s_ColorPipelineSettings = settings;
        return true;
    }

    RendererColorPipelineSettings Renderer::GetColorPipelineSettings()
    {
        return s_ColorPipelineSettings;
    }

    void Renderer::PublishSceneExposureEV100(double ev100)
    {
        s_SceneExposureEV100 = ev100;
    }

    double Renderer::GetSceneExposureEV100()
    {
        return s_SceneExposureEV100;
    }
}
