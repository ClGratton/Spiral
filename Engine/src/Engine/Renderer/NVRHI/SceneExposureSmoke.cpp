#include "Engine/Renderer/NVRHI/SceneExposureSmoke.h"

#include "Engine/Core/Log.h"
#include "Engine/Renderer/SceneExposurePass.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

namespace Engine
{
    namespace
    {
        // Odd, and not a multiple of the shader's group: 19 x 11 pixels are read.
        constexpr RHI::Extent2D kExtent { 37, 21 };
        constexpr u64 kReadPixels = 19 * 11;
        constexpr double kToleranceStops = 0.03;
    }

    bool RunSceneExposureSmoke(RHI::Device& device, std::string_view backendName)
    {
        using Kind = SceneExposureMeasurement::Kind;
        const auto fail = [&](std::string_view reason)
        {
            Log::Error("SceneExposureReadbackV1 backend=", backendName, " result=fail reason=", reason);
            return false;
        };
        SceneExposurePass pass;
        const Scope<RHI::Buffer> readback = SceneExposurePass::CreateReadback(device);
        const Scope<RHI::Buffer> firstLight = SceneExposurePass::CreateFirstLightUpload(device);
        // The GPU's own exposure of a view that waits for its first light. The CPU meter
        // is the oracle; the limits cut the daylight case off.
        RendererColorPipelineSettings project;
        project.AutomaticMinimumEV100 = -5.0;
        project.AutomaticMaximumEV100 = 10.0;
        project.ExposureCompensation = 0.75;
        constexpr double blackEV100 = -2.5;
        float shownEV100 = 0.0f;
        const auto firstLightMatches = [&](const SceneExposureMeasurement& expected)
        {
            const double wanted = expected.Result == Kind::Light
                ? std::clamp(expected.EV100, project.AutomaticMinimumEV100, project.AutomaticMaximumEV100)
                    - project.ExposureCompensation : blackEV100;
            return std::abs(shownEV100 - wanted) <= kToleranceStops;
        };
        const auto meter = [&](RHI::Texture& image, const RHI::ViewportClear* clear, double frameEV100, SceneExposureHistogram& histogram)
        {
            const Scope<RHI::CommandList> list =
                device.CreateCommandList(RHI::QueueType::Graphics, "SceneExposureReadbackV1");
            return list && list->Begin()
                && SceneExposurePass::Write(*firstLight, SceneExposurePass::MakeFirstLightConstants(project, frameEV100, blackEV100))
                && (!clear || (list->BindViewportOutputs(image, nullptr)
                    && list->TransitionTexture(image, RHI::ResourceState::RenderTarget)
                    && list->ClearViewportOutputs(*clear)))
                && list->TransitionTexture(image, RHI::ResourceState::ShaderResource)
                && pass.Record(*list, image, *readback) && pass.RecordFirstLight(*list, *firstLight, *readback) && list->End()
                && device.SubmitAndWait(*list) && SceneExposurePass::Read(*readback, histogram)
                && SceneExposurePass::ReadShownEV100(*readback, shownEV100);
        };
        const auto countOf = [](const SceneExposureHistogram& histogram)
        {
            return std::accumulate(histogram.Bins.begin(), histogram.Bins.end(), u64 { histogram.Black });
        };

        struct Flat { const char* Name; std::array<float, 4> Stored; double FrameEV100; Kind Result; double EV100; };
        const float infinity = std::numeric_limits<float>::infinity();
        // The expected values are log2(luminance / 0.18) + the frame's exposure.
        const std::array<Flat, 7> flats {{
            { "grey", { 0.18f, 0.18f, 0.18f, 1.0f }, 0.0, Kind::Light, 0.0 },
            { "grey-daylight", { 0.18f, 0.18f, 0.18f, 1.0f }, 13.0, Kind::Light, 13.0 },
            { "red", { 4.0f, 0.0f, 0.0f, 1.0f }, 2.0, Kind::Light, 4.240 },
            { "dim", { 0.001f, 0.001f, 0.001f, 1.0f }, 13.0, Kind::Light, 5.508 },
            { "black", { 0.0f, 0.0f, 0.0f, 1.0f }, 0.0, Kind::Black, 0.0 },
            { "background", { 0.5f, 0.5f, 0.5f, 0.0f }, 0.0, Kind::Nothing, 0.0 },
            { "infinite", { infinity, infinity, infinity, 1.0f }, 0.0, Kind::Nothing, 0.0 }
        }};
        bool passed = true;
        for (const u32 samples : { 4u, 1u })
        {
            if (!readback || !firstLight || !pass.Initialize(device, samples))
                return fail("pipelines");
            RHI::TextureDescription description;
            description.DebugName = "SceneExposureReadbackV1 Image";
            description.Extent = kExtent;
            description.SampleCount = samples;
            description.TextureFormat = RHI::Format::R16G16B16A16Float;
            description.Usage = static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::RenderTarget)
                | static_cast<u32>(RHI::TextureUsage::ShaderResource));
            const Scope<RHI::Texture> image = device.CreateTexture(description);
            if (!image)
                return fail("image");
            for (const Flat& flat : flats)
            {
                RHI::ViewportClear clear;
                std::copy(flat.Stored.begin(), flat.Stored.end(), clear.Color);
                clear.ClearDepth = false;
                SceneExposureHistogram histogram;
                if (!meter(*image, &clear, flat.FrameEV100, histogram))
                    return fail(flat.Name);
                const SceneExposureMeasurement measured = MeterSceneExposure(histogram, flat.FrameEV100);
                const u64 expectedCount = flat.Result == Kind::Nothing ? 0 : kReadPixels * 32;
                const bool matches = measured.Result == flat.Result && countOf(histogram) == expectedCount
                    && std::abs(measured.EV100 - flat.EV100) <= kToleranceStops
                    && firstLightMatches(measured);
                Log::Info("SceneExposureCaseV1 backend=", backendName, " samples=", samples, " case=", flat.Name,
                    " measuredEV100=", measured.EV100, " expectedEV100=", flat.EV100, " gpuShownEV100=", shownEV100,
                    " count=", countOf(histogram), matches ? " result=pass" : " result=fail");
                passed &= matches;
            }
        }

        // Stripes along x. Read columns are 0, 2, ..: 6 of 19 at 0.2, 12 at 0.8, the last of them
        // half there like glass in front of nothing, and one invisible. The middle 80% of 17.5
        // holds 4.25 dark and 9.75 light parts.
        std::vector<u8> bytes(static_cast<size_t>(kExtent.Width) * kExtent.Height * 4);
        for (u32 y = 0; y < kExtent.Height; ++y)
            for (u32 x = 0; x < kExtent.Width; ++x)
            {
                const size_t offset = (static_cast<size_t>(y) * kExtent.Width + x) * 4;
                bytes[offset] = bytes[offset + 1] = bytes[offset + 2] = x < 12 ? 51 : 204;
                bytes[offset + 3] = x == 36 ? 0 : x == 34 ? 128 : 255;
            }
        RHI::TextureDescription description;
        description.DebugName = "SceneExposureReadbackV1 Stripes";
        description.Extent = kExtent;
        description.TextureFormat = RHI::Format::R8G8B8A8Unorm;
        description.Usage = static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::ShaderResource)
            | static_cast<u32>(RHI::TextureUsage::CopyDest));
        description.InitialState = RHI::ResourceState::CopyDest;
        const Scope<RHI::Texture> stripes = device.CreateTexture(description);
        RHI::TextureUpload upload;
        upload.Extent = kExtent;
        upload.TextureFormat = description.TextureFormat;
        upload.RowPitchBytes = kExtent.Width * 4;
        upload.Bytes = CreateRef<const std::vector<u8>>(std::move(bytes));
        SceneExposureHistogram histogram;
        if (!stripes || !device.UploadTexture(*stripes, upload) || !meter(*stripes, nullptr, 0.0, histogram))
            return fail("stripes");
        const double expected = (4.25 * std::log2(0.2) + 9.75 * std::log2(0.8)) / 14.0 - std::log2(0.18);
        const SceneExposureMeasurement measured = MeterSceneExposure(histogram, 0.0);
        passed &= measured.Result == Kind::Light && std::abs(measured.EV100 - expected) <= kToleranceStops
            && countOf(histogram) == 35 * 11 * 16 && firstLightMatches(measured);
        Log::Info("SceneExposureReadbackV1 backend=", backendName, " samples=4,1 flats=", flats.size(),
            " stripesEV100=", measured.EV100, " expectedEV100=", expected,
            " gpuShownEV100=", shownEV100, " oracle=log2-luminance-over-grey", passed ? " result=pass" : " result=fail");
        return passed;
    }
}
