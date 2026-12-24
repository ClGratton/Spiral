// `--exposure-cut-smoke`: reads back every scene image the way it is shown and checks that
// automatic exposure never shows one at the wrong brightness after a cut.
//
// Each case changes the scene, looks at the next frames, and compares the first of them with
// the exposure the view settles at. The pixel oracle does not use the meter: the same view
// is rendered with a fixed exposure 0.1 EV above and below the settled value, and the first
// image must lie between the two.
#include "EditorLayer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
    constexpr double kToleranceEV = 0.1;
    constexpr Engine::u32 kSettleFrames = 12;


    struct Shown
    {
        double EV100 = 0.0;
        double Brightness = 0.0;
        Engine::u32 Width = 0;
        Engine::u32 Height = 0;
        // Of the view in the image. It follows a resized panel one frame later.
        float Aspect = 0.0f;
        // False while the pipelines compile: only the sky is drawn.
        bool Surfaces = false;

        bool SameView(const Shown& other) const { return Aspect == other.Aspect && Surfaces == other.Surfaces; }
    };

    Shown ReadShown()
    {
        Engine::RHI::TextureReadback image;
        if (!Engine::Renderer::ReadbackViewportColor(image) || image.Extent.Width == 0 || image.Extent.Height == 0)
            throw std::runtime_error("exposure cut smoke could not read the shown image");
        Shown shown;
        shown.EV100 = Engine::Renderer::GetSceneExposureEV100();
        shown.Width = image.Extent.Width;
        shown.Height = image.Extent.Height;
        const Engine::Math::Mat4& projection =
            Engine::Renderer::GetSceneRenderSnapshot()->Views.front().Camera.Projection;
        shown.Aspect = projection.Values[5] / projection.Values[0];
        const std::shared_ptr<const Engine::SceneRasterFrame> raster = Engine::Renderer::GetLastSceneRasterFrame();
        shown.Surfaces = raster && raster->RasterAvailability == Engine::SceneRasterFrame::Availability::Ready;
        double sum = 0.0;
        for (Engine::u32 y = 0; y < image.Extent.Height; ++y)
            for (Engine::u32 x = 0; x < image.Extent.Width; ++x)
            {
                const Engine::u8* pixel = image.Data.data()
                    + static_cast<size_t>(y) * image.RowPitchBytes + static_cast<size_t>(x) * 4;
                sum += pixel[0] + pixel[1] + pixel[2];
            }
        shown.Brightness = sum / (3.0 * image.Extent.Width * image.Extent.Height);
        return shown;
    }

    struct State
    {
        size_t Case = 0;
        Engine::u32 Step = 0;
        std::vector<Shown> Frames;
        Shown Brighter;
        Shown Darker;
        Engine::RendererColorPipelineSettings Automatic;
        Engine::u32 Failed = 0;
    };
}

void EditorLayer::RunExposureCutSmoke()
{
    static const bool requested = Engine::Application::Get().GetSpecification()
        .CommandLineArgs.HasFlag("--exposure-cut-smoke");
    static State state;
    if (!requested)
        return;

    const auto interior = [this](double lumens)
    {
        Engine::LightComponent lamp;
        lamp.Type = Engine::LightType::Point;
        lamp.PhotometricUnit = Engine::LightPhotometricUnit::Lumens;
        lamp.PhotometricValue = lumens;
        lamp.Range = 25.0f;
        m_ActiveScene.SetLightComponent(m_DirectionalLightEntity, lamp);
        m_ActiveScene.SetEntityWorldPosition(m_DirectionalLightEntity, { 0.0, 2.4, -1.5 });
    };
    const auto sky = [this](bool enabled)
    {
        for (const Engine::SceneEntity& entity : m_ActiveScene.GetEntities())
            if (entity.Environment)
            {
                Engine::SceneEnvironmentComponent environment = *entity.Environment;
                environment.SkyEnabled = enabled;
                m_ActiveScene.AddEnvironmentComponent(entity.EntityHandle, environment);
                return;
            }
        throw std::runtime_error("exposure cut smoke needs an environment");
    };
    const auto daylight = [&]
    {
        Engine::LightComponent sun;
        sun.Type = Engine::LightType::Directional;
        sun.PhotometricUnit = Engine::LightPhotometricUnit::Lux;
        sun.PhotometricValue = 100000.0;
        m_ActiveScene.SetLightComponent(m_DirectionalLightEntity, sun);
        sky(true);
    };
    const auto moveCamera = [this](const Engine::Math::DVec3& position, const Engine::Math::Vec3& rotation)
    {
        const Engine::Entity camera = m_ActiveScene.GetMainCameraEntity();
        m_ActiveScene.SetEntityWorldPosition(camera, position);
        m_ActiveScene.TryGetTransform(camera)->RotationDegrees = rotation;
        // What a project load, an undone camera edit and a typed pose call.
        SyncEditorCameraStateFromMainCamera(true);
    };
    const auto overview = [&] { moveCamera({ 0.3, 1.6, -4.4 }, { 11.0f, -6.0f, 0.0f }); };
    const auto manual = [this](double ev100)
    {
        Engine::RendererColorPipelineSettings settings = state.Automatic;
        settings.ExposureMode = Engine::RendererExposureMode::ManualEV100;
        settings.ManualExposureEV100 = ev100;
        m_ProjectColorPipelineSettings = settings;
        PublishColorPipelineSettings();
    };
    const auto automatic = [this]
    {
        m_ProjectColorPipelineSettings = state.Automatic;
        PublishColorPipelineSettings();
    };

    struct Case
    {
        const char* Name;
        // Frames before the change that is tested, and what sets them up.
        Engine::u32 LeadFrames;
        std::function<void()> Lead;
        std::function<void()> Change;
        // The view that comes after the settled frames, before the fixed exposures.
        std::function<void()> After;
    };
    const Case cases[] = {
        { "project-opens-in-dark-interior", 0, {}, [&] { sky(false); interior(800.0); }, {} },
        { "loads-daylight", 0, {}, [&] { daylight(); overview(); }, {} },
        { "loads-dark-interior", 0, {}, [&] { sky(false); interior(20.0); overview(); }, {} },
        { "camera-cut-to-sky", 6, [&] { daylight(); moveCamera({ -1.2, 0.75, -0.8 }, { 0.0f, 10.0f, 0.0f }); },
            [&] { moveCamera({ 0.3, 1.6, -4.4 }, { -60.0f, 180.0f, 0.0f }); }, {} },
        { "camera-cut-to-shade", 0, {}, [&] { moveCamera({ -1.2, 0.75, 2.2 }, { 0.0f, 190.0f, 0.0f }); }, {} },
        { "manual-to-automatic-interior", 4, [&] { sky(false); interior(800.0); overview(); manual(13.0); }, automatic, {} },
        { "manual-to-automatic-daylight", 4, [&] { daylight(); overview(); manual(-4.0); }, automatic, {} },
        { "long-pause", 8, [&] { sky(false); interior(800.0); overview(); },
            [&] { std::this_thread::sleep_for(std::chrono::milliseconds(1200)); interior(40000.0); }, {} },
        { "light-after-black", 6, [&]
            {
                interior(800.0);
                overview();
                m_ActiveScene.SetEntityWorldPosition(m_DirectionalLightEntity, { 0.0, -900.0, 0.0 });
            },
            [&] { interior(800.0); }, {} },
        // The view before the black one was dark, so nothing hints at daylight.
        { "daylight-after-black", 6, [&]
            {
                sky(false);
                interior(20.0);
                overview();
                m_ActiveScene.SetEntityWorldPosition(m_DirectionalLightEntity, { 0.0, -900.0, 0.0 });
            },
            daylight, {} },
        { "cut-in-diagnostic-view", 6, [&] { overview(); m_SceneDebugView = Engine::SceneDebugView::GeometricNormal; },
            [&] { daylight(); overview(); }, [&] { m_SceneDebugView = Engine::SceneDebugView::Lit; } },
        { "back-to-lit", 6, [&] { sky(false); interior(800.0); overview(); m_SceneDebugView = Engine::SceneDebugView::MaterialId; },
            [&] { m_SceneDebugView = Engine::SceneDebugView::Lit; }, {} }
    };

    if (state.Case == 0 && state.Step == 0)
    {
        state.Automatic = m_ProjectColorPipelineSettings;
        state.Automatic.ExposureMode = Engine::RendererExposureMode::Automatic;
        automatic();
        m_SelectedEntity = {};
        m_ShowSelectedBounds = false;
    }
    if (state.Case >= std::size(cases))
        return;

    const Case& test = cases[state.Case];
    const Engine::u32 step = state.Step++;
    const Engine::u32 change = test.LeadFrames;
    if (step == 0 && test.Lead)
        test.Lead();
    if (step == change)
        test.Change();
    // An image is read in the frame after the one that showed it.
    if (step > change && step <= change + kSettleFrames)
        state.Frames.push_back(ReadShown());
    const Engine::u32 settled = change + kSettleFrames;
    if (step < settled)
        return;
    if (step == settled && !state.Frames[state.Frames.size() - kSettleFrames].SameView(state.Frames.back()))
    {
        state.Step = step;
        return;
    }
    if (step == settled)
        manual(state.Frames.back().EV100 - kToleranceEV);
    else if (step == settled + 1)
    {
        state.Brighter = ReadShown();
        manual(state.Frames.back().EV100 + kToleranceEV);
    }
    else if (step == settled + 2)
    {
        state.Darker = ReadShown();
        // The panel layout changes the view while the Editor opens, and the surfaces come
        // when their pipelines are compiled. Every image is compared with the last one of
        // its own view.
        const Shown& last = state.Frames.back();
        const Shown& first = *std::find_if(state.Frames.begin(), state.Frames.end(),
            [&](const Shown& frame) { return frame.SameView(last); });
        double worst = 0.0;
        for (const Shown& frame : state.Frames)
        {
            const auto settledFrame = std::find_if(state.Frames.rbegin(), state.Frames.rend(),
                [&](const Shown& other) { return other.SameView(frame); });
            worst = std::max(worst, std::abs(frame.EV100 - settledFrame->EV100));
        }
        const bool pixels = first.Brightness < state.Brighter.Brightness && first.Brightness > state.Darker.Brightness;
        const bool pass = worst <= kToleranceEV && pixels;
        state.Failed += pass ? 0 : 1;
        Engine::Log::Info("ExposureCutCaseV1 backend=", Engine::Renderer::GetActiveBackendName(), " case=", test.Name,
            " firstEV100=", state.Frames[0].EV100, " secondEV100=", state.Frames[1].EV100, " thirdEV100=", state.Frames[2].EV100,
            " settledEV100=", last.EV100, " worstErrorEV=", worst,
            " openingBrightness=", state.Frames[0].Brightness, " firstBrightness=", first.Brightness, " settledBrightness=", last.Brightness,
            " allowedBrightness=", state.Darker.Brightness, "..", state.Brighter.Brightness,
            " size=", first.Width, "x", first.Height, " settledSize=", last.Width, "x", last.Height,
            " result=", pass ? "pass" : "fail");
        if (test.After)
            test.After();
        automatic();
        state.Frames.clear();
    }
    else if (step >= settled + 6)
    {
        ++state.Case;
        state.Step = 0;
        if (state.Case == std::size(cases))
        {
            Engine::Log::Info("ExposureCutSmokeV1 cases=", std::size(cases), " failed=", state.Failed,
                " toleranceEV=", kToleranceEV, " result=", state.Failed == 0 ? "pass" : "fail");
            Engine::Application::Get().Close();
            if (state.Failed != 0)
                throw std::runtime_error("automatic exposure showed a frame at the wrong brightness");
        }
    }
}
