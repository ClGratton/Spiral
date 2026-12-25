#include "Engine/Renderer/SceneExposurePass.h"

#include "Engine/Core/Log.h"
#include "Engine/Renderer/Renderer.h"
#include "Engine/Renderer/ShaderLibrary.h"
#include "Engine/Renderer/SlangShaderCompiler.h"
#include "Engine/Scene/SceneRenderSnapshot.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <utility>

namespace Engine
{
    namespace
    {
        constexpr u64 kHistogramBytes = (SceneExposureHistogram::BinCount + 1) * sizeof(u32);
        // One group reads 16x16 of every other column and row.
        constexpr u32 kGroupPixels = 32;
        // A view that was not lit for this long starts over instead of fading.
        constexpr double kLongestPauseSeconds = 1.0;
        // A frame that is not shown yet is right within this.
        constexpr double kSettledFrameStops = 0.02;
        constexpr u32 kMostRenders = 5;
        constexpr u32 kLongestWaitMilliseconds = 5000;
        // Stores everything from the darkest metered light to a sunlit scene, so a frame can be
        // corrected afterwards whatever its first light is.
        constexpr double kFirstLightStorageEV100 = 4.0;
        constexpr u64 kFirstLightBytes = 256;
        constexpr u64 kShownOffset = 15 * sizeof(float);
        static_assert(sizeof(SceneExposureHistogram) == kHistogramBytes);
    }

    PortableShaderRequest MakeSceneExposureShaderRequest(
        const ShaderSourceFile& source, const char* entryPoint, u32 sampleCount)
    {
        constexpr RHI::ShaderStage stage = RHI::ShaderStage::Compute;
        const bool firstLight = std::string_view(entryPoint) == "FirstLightCS";
        PortableShaderRequest request;
        request.SourceName = source.ResolvedPath.string();
        request.Source = source.Source;
        request.EntryPoint = entryPoint;
        request.Stage = stage;
#ifdef _WIN32
        request.Targets = { PortableShaderTarget::Dxil, PortableShaderTarget::Spirv };
        request.DownstreamCompilerPackageHash = GE_DXC_PACKAGE_SHA256;
#else
        request.Targets = { PortableShaderTarget::Spirv };
#endif
        request.CompilerIdentity = "Slang";
        request.CompilerVersion = "2026.13.1";
        request.CompilerPackageHash = GE_SLANG_PACKAGE_SHA256;
        request.Options = { "-O3" };
        request.Defines = { "GE_SCENE_SAMPLE_COUNT=" + std::to_string(sampleCount) };
        const auto histogram = decltype(request.ExpectedLayout)::value_type {
            "Histogram", 'u', 0, 0, stage, "RWStructuredBuffer", "uint32", 1, 0, 1, 1 };
        if (firstLight)
        {
            request.Defines.push_back("GE_EXPOSURE_FIRST_LIGHT=1");
            request.ExpectedLayout = { histogram,
                { "FirstLight", 'u', 1, 0, stage, "RWStructuredBuffer", "float32x4", 1, 0, 1, 4 } };
            return request;
        }
        request.ExpectedLayout = {
            { "HdrScene", 't', 0, 0, stage, sampleCount > 1 ? "Texture2DMS" : "Texture2D", "float32x4", 1, 0, 1, 4 },
            histogram
        };
        return request;
    }

    bool SceneExposurePass::Initialize(RHI::Device& device, u32 sampleCount)
    {
        const ShaderSourceFile source = ShaderLibrary::LoadSource(
            "Engine/Shaders/ExposureHistogram.hlsl", "Scene exposure meter");
        if (source.Status != ShaderSourceStatus::Loaded)
            return false;
        const bool d3d12 = device.GetCapabilities().ActiveBackend == RHI::Backend::NVRHID3D12;
        SlangShaderCompiler compiler(std::filesystem::path("output") / "cache" / "shaders");
        for (size_t index = 0; index < kSceneExposureEntryPoints.size(); ++index)
        {
            const PortableShaderRequest request =
                MakeSceneExposureShaderRequest(source, kSceneExposureEntryPoints[index], sampleCount);
            const PortableShaderPackage package = compiler.Compile(request);
            std::string error;
            if (!PortableShaderContract::ValidatePackage(request, package, error))
            {
                Log::Error("Scene exposure shader failed validation: ", error);
                return false;
            }
            RHI::ShaderDescription shader;
            shader.DebugName = std::string("Scene Exposure ") + kSceneExposureEntryPoints[index];
            shader.SourceName = request.SourceName;
            shader.EntryPoint = "main";
            shader.Stage = RHI::ShaderStage::Compute;
            shader.BinaryFormat = d3d12 ? RHI::ShaderBinaryFormat::Dxil : RHI::ShaderBinaryFormat::Spirv;
            shader.Binary = d3d12 ? package.Dxil : package.Spirv;
            shader.Reflection = package.Reflection;
            m_Shaders[index] = device.CreateShader(shader);
            RHI::PipelineDescription pipeline;
            pipeline.DebugName = shader.DebugName;
            pipeline.Type = RHI::PipelineType::Compute;
            pipeline.ComputeShader = m_Shaders[index].get();
            m_Pipelines[index] = m_Shaders[index] ? device.CreatePipeline(pipeline) : nullptr;
            if (!m_Pipelines[index])
                return false;
        }
        RHI::BufferDescription histogram;
        histogram.DebugName = "Scene Exposure Histogram";
        histogram.SizeBytes = kHistogramBytes;
        histogram.StrideBytes = sizeof(u32);
        histogram.Usage = static_cast<RHI::BufferUsage>(static_cast<u32>(RHI::BufferUsage::Storage)
            | static_cast<u32>(RHI::BufferUsage::CopySource));
        m_Histogram = device.CreateBuffer(histogram);
        RHI::BufferDescription firstLight;
        firstLight.DebugName = "Scene Exposure First Light";
        firstLight.SizeBytes = kFirstLightBytes;
        firstLight.StrideBytes = 4 * sizeof(float);
        firstLight.Usage = static_cast<RHI::BufferUsage>(static_cast<u32>(RHI::BufferUsage::Storage)
            | static_cast<u32>(RHI::BufferUsage::Constant) | static_cast<u32>(RHI::BufferUsage::CopySource)
            | static_cast<u32>(RHI::BufferUsage::CopyDest));
        m_FirstLight = device.CreateBuffer(firstLight);
        return m_Histogram && m_FirstLight;
    }

    Scope<RHI::Buffer> SceneExposurePass::CreateReadback(RHI::Device& device)
    {
        RHI::BufferDescription readback;
        readback.DebugName = "Scene Exposure Histogram Readback";
        readback.SizeBytes = kHistogramBytes + sizeof(float);
        readback.Usage = RHI::BufferUsage::CopyDest;
        readback.CpuAccess = RHI::BufferCpuAccess::Read;
        return device.CreateBuffer(readback);
    }

    bool SceneExposurePass::Read(RHI::Buffer& readback, SceneExposureHistogram& outHistogram)
    {
        const void* mapped = readback.Map();
        if (!mapped)
            return false;
        std::memcpy(&outHistogram, mapped, kHistogramBytes);
        readback.Unmap();
        return true;
    }

    bool SceneExposurePass::Record(
        RHI::CommandList& commands, RHI::Texture& sceneColor, RHI::Buffer& readback) const
    {
        const RHI::Extent2D extent = sceneColor.GetDescription().Extent;
        RHI::ComputeDispatch dispatch;
        dispatch.SampledTextures = { &sceneColor };
        dispatch.Storage = {{ nullptr, m_Histogram.get() }};
        dispatch.ComputePipeline = m_Pipelines[0].get();
        if (!commands.TransitionBuffer(*m_Histogram, RHI::ResourceState::UnorderedAccess)
            || !commands.Dispatch(dispatch))
            return false;
        dispatch.ComputePipeline = m_Pipelines[1].get();
        dispatch.GroupCount[0] = (extent.Width + kGroupPixels - 1) / kGroupPixels;
        dispatch.GroupCount[1] = (extent.Height + kGroupPixels - 1) / kGroupPixels;
        return commands.Dispatch(dispatch)
            && commands.TransitionBuffer(*m_Histogram, RHI::ResourceState::CopySource)
            && commands.CopyBuffer(readback, 0, *m_Histogram, 0, kHistogramBytes);
    }

    SceneExposurePass::FirstLightConstants SceneExposurePass::MakeFirstLightConstants(
        const RendererColorPipelineSettings& project, double storedEV100, double blackEV100, const Math::Vec3& background)
    {
        // The first eight are what ToneMapPass gives a lit view.
        return { 0.0f, 1.0f, static_cast<float>(project.PostToneMapSaturation), static_cast<float>(project.PostToneMapContrast),
            background.X, background.Y, background.Z, 0.0f,
            static_cast<float>(storedEV100), static_cast<float>(blackEV100),
            static_cast<float>(project.AutomaticMinimumEV100), static_cast<float>(project.AutomaticMaximumEV100),
            static_cast<float>(project.ExposureCompensation), static_cast<float>(kMinimumManualExposureEV100),
            static_cast<float>(kMaximumManualExposureEV100), 0.0f };
    }

    Scope<RHI::Buffer> SceneExposurePass::CreateFirstLightUpload(RHI::Device& device)
    {
        RHI::BufferDescription upload;
        upload.DebugName = "Scene Exposure First Light Upload";
        upload.SizeBytes = sizeof(FirstLightConstants);
        upload.Usage = RHI::BufferUsage::CopySource;
        upload.CpuAccess = RHI::BufferCpuAccess::Write;
        return device.CreateBuffer(upload);
    }

    bool SceneExposurePass::Write(RHI::Buffer& upload, const FirstLightConstants& constants)
    {
        void* mapped = upload.Map();
        if (!mapped)
            return false;
        std::memcpy(mapped, constants.data(), sizeof(constants));
        upload.Unmap();
        return true;
    }

    bool SceneExposurePass::RecordFirstLight(
        RHI::CommandList& commands, RHI::Buffer& upload, RHI::Buffer& readback) const
    {
        RHI::ComputeDispatch dispatch;
        dispatch.Storage = {{ nullptr, m_Histogram.get() }, { nullptr, m_FirstLight.get() }};
        dispatch.ComputePipeline = m_Pipelines[2].get();
        return commands.TransitionBuffer(*m_FirstLight, RHI::ResourceState::CopyDest)
            && commands.CopyBuffer(*m_FirstLight, 0, upload, 0, sizeof(FirstLightConstants))
            && commands.TransitionBuffer(*m_FirstLight, RHI::ResourceState::UnorderedAccess)
            && commands.TransitionBuffer(*m_Histogram, RHI::ResourceState::UnorderedAccess)
            && commands.Dispatch(dispatch)
            && commands.TransitionBuffer(*m_FirstLight, RHI::ResourceState::CopySource)
            && commands.CopyBuffer(readback, kHistogramBytes, *m_FirstLight, kShownOffset, sizeof(float))
            && commands.TransitionBuffer(*m_FirstLight, RHI::ResourceState::ShaderResource);
    }

    bool SceneExposurePass::ReadShownEV100(RHI::Buffer& readback, float& outEV100)
    {
        const void* mapped = readback.Map();
        if (!mapped)
            return false;
        std::memcpy(&outEV100, static_cast<const u8*>(mapped) + kHistogramBytes, sizeof(float));
        readback.Unmap();
        return true;
    }

    void SceneExposurePass::PublishShown() const
    {
        float shown = 0.0f;
        if (m_Corrected && ReadShownEV100(*m_Corrected->Readback, shown))
            Renderer::PublishSceneExposureEV100(shown);
    }

    bool SceneExposurePass::Record(RHI::CommandList& commands, RHI::Texture& sceneColor) const
    {
        return m_Recording && Record(commands, sceneColor, *m_Recording->Readback)
            && (!m_Correcting || RecordFirstLight(commands, *m_Recording->Upload, *m_Recording->Readback));
    }

    void SceneExposurePass::Collect(RHI::Device& device)
    {
        // Oldest first, so the newest finished frame wins.
        std::array<Slot*, SubmittedRenderGraphFrameOwner::Capacity + 1> pending {};
        size_t count = 0;
        for (Slot& slot : m_Slots)
            if (slot.Token.IsValid())
                pending[count++] = &slot;
        std::sort(pending.begin(), pending.begin() + count, [](const Slot* left, const Slot* right)
            { return left->Token.SubmissionId < right->Token.SubmissionId; });
        for (size_t index = 0; index < count; ++index)
        {
            Slot& slot = *pending[index];
            const RHI::CompletionStatus status = device.QueryCompletion(slot.Token);
            if (status == RHI::CompletionStatus::Incomplete)
                break;
            SceneExposureHistogram histogram;
            if (status == RHI::CompletionStatus::Complete && Read(*slot.Readback, histogram))
            {
                const SceneExposureMeasurement measurement = MeterSceneExposure(histogram, slot.EV100);
                if (m_Exposure.Observe(measurement, slot.Cut))
                    Log::Info("SceneExposureV1 cut=", slot.Cut, " meteredEV100=", measurement.EV100);
            }
            slot.Token = {};
        }
    }

    RendererColorPipelineSettings SceneExposurePass::BeginFrame(RHI::Device& device,
        const RendererColorPipelineSettings& project, const SceneRenderSnapshot* snapshot,
        const SceneRasterFrame* prepared, const Math::Vec3& background, u32 sampleCount, bool surfaces)
    {
        m_Recording = nullptr;
        m_Correcting = false;
        m_Corrected = nullptr;
        m_Background = {};
        Collect(device);
        const bool again = std::exchange(m_Again, false);
        if (project.ExposureMode != RendererExposureMode::Automatic)
        {
            // The GPU objects stay until the device is idle.
            m_Exposure.Reset();
            m_LastAdapted.reset();
            m_CutPending = true;
            m_Settling = false;
            Renderer::PublishSceneExposureEV100(EffectiveExposureEV100(project));
            return project;
        }
        if (snapshot)
        {
            const u64 cutCount = Renderer::GetSceneCutCount();
            m_CutPending = m_CutPending || cutCount != m_LastCutCount
                || snapshot->MainCameraEntity != m_LastCamera || surfaces != m_LastSurfaces;
            // Another shape shows other parts of the scene, for example when a panel
            // opens. The outputs of that size are new, so the GPU was idle anyway.
            if (!snapshot->Views.empty())
            {
                const Math::Mat4& projection = snapshot->Views.front().Camera.Projection;
                const float aspect = projection.Values[5] / projection.Values[0];
                m_CutPending = m_CutPending || !(std::abs(aspect - m_LastAspect) <= m_LastAspect * 1.0e-4f);
                m_LastAspect = aspect;
            }
            m_LastCutCount = cutCount;
            m_LastCamera = snapshot->MainCameraEntity;
            m_LastSurfaces = surfaces;
        }

        const bool scene = snapshot && prepared && prepared->HasValidView;
        m_Project = project;
        m_FrameLit = scene && prepared->DebugVisualization.View == SceneDebugView::Lit;
        if (!again)
        {
            const auto now = std::chrono::steady_clock::now();
            const double elapsed = m_LastAdapted
                ? std::chrono::duration<double>(now - *m_LastAdapted).count() : 0.0;
            const bool cut = scene && (m_CutPending || (m_FrameLit && elapsed > kLongestPauseSeconds));
            if (cut || m_FrameLit)
            {
                m_Exposure.Advance(project, cut, elapsed);
                m_LastAdapted = now;
            }
            m_CutPending = m_CutPending && !scene;
            m_Settling = cut;
            m_Renders = 0;
            m_SettleStart = now;
        }
        m_FrameEV100 = m_Exposure.Hold(project);
        if (m_FrameLit || m_Settling)
        {
            if (!m_Histogram && !m_Failed && !Initialize(device, sampleCount))
            {
                m_Failed = true;
                m_Histogram.reset();
                Log::Error("Automatic exposure could not start on this GPU; the exposure stays at EV100 ", m_FrameEV100);
            }
            const auto free = std::find_if(m_Slots.begin(), m_Slots.end(),
                [](const Slot& slot) { return !slot.Token.IsValid(); });
            if (m_Histogram && free != m_Slots.end())
            {
                if (!free->Readback)
                    free->Readback = CreateReadback(device);
                if (free->Readback)
                {
                    if (snapshot && !snapshot->Environment.SkyEnabled)
                        m_Background = background;
                    if (!m_Settling && m_Exposure.AwaitsFirst())
                    {
                        if (!free->Upload)
                            free->Upload = CreateFirstLightUpload(device);
                        m_Correcting = free->Upload && Write(*free->Upload,
                            MakeFirstLightConstants(project, kFirstLightStorageEV100, m_FrameEV100, m_Background));
                    }
                    if (m_Correcting)
                    {
                        m_Corrected = &*free;
                        m_FrameEV100 = kFirstLightStorageEV100;
                    }
                    free->EV100 = m_FrameEV100;
                    free->Cut = m_Exposure.GetCut();
                    m_Recording = &*free;
                }
            }
        }
        m_Settling = m_Settling && m_Recording;
        Renderer::PublishSceneExposureEV100(m_Exposure.Hold(project));
        return ColorPipelineSettingsAtEV100(project, m_FrameEV100);
    }

    bool SceneExposurePass::SettleFrame(RHI::Device& device)
    {
        if (!m_Settling)
            return false;
        // All of the frame, so that it can be rendered again with the resources it
        // just used. An idle device is not enough: a token can complete after it.
        for (const RHI::CompletionToken& token : m_FrameTokens)
            if (!device.WaitForCompletion(token, kLongestWaitMilliseconds))
            {
                Log::Error("Automatic exposure could not wait for its frame");
                m_Settling = false;
                return false;
            }
        Collect(device);
        ++m_Renders;
        const double wanted = m_Exposure.Settle(m_Project);
        // The metered value does not depend on the exposure unless the light left the
        // range a half float stores. Each render then moves the range by that much.
        const bool right = std::abs(wanted - m_FrameEV100) <= kSettledFrameStops
            || m_Renders == kMostRenders;
        if (right)
        {
            m_Settling = false;
            // Once per cut: TestExposure.ps1 counts these to prove that no other frame waits.
            Log::Info("SceneExposureCutV1 cut=", m_Exposure.GetCut(), " EV100=", wanted, " renders=", m_Renders,
                " milliseconds=", std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - m_SettleStart).count());
        }
        // A diagnostic view was replaced by the lit one for the meter.
        m_Again = !right || !m_FrameLit;
        return m_Again;
    }

    void SceneExposurePass::Submitted(const RenderGraph::CompileResult& compiled,
        const RenderGraph::ExecuteResult& executed, RenderGraph::PassHandle pass)
    {
        for (size_t index = 0; m_Recording && index < compiled.Passes.size(); ++index)
            if (compiled.Passes[index].Pass.Index == pass.Index && index < executed.Completions.size())
                m_Recording->Token = executed.Completions[index];
        m_Recording = nullptr;
        if (m_Settling)
            m_FrameTokens = executed.Completions;
    }

    void SceneExposurePass::ReleaseAfterDeviceIdle()
    {
        m_Recording = nullptr;
        m_Correcting = false;
        m_Corrected = nullptr;
        m_Slots = {};
        m_Histogram.reset();
        m_FirstLight.reset();
        m_Pipelines = {};
        m_Shaders = {};
        m_Failed = false;
    }
}
