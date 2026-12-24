#include "Engine/Renderer/SceneExposurePass.h"

#include "Engine/Core/Log.h"
#include "Engine/Renderer/Renderer.h"
#include "Engine/Renderer/ShaderLibrary.h"
#include "Engine/Renderer/SlangShaderCompiler.h"
#include "Engine/Scene/SceneRenderSnapshot.h"

#include <algorithm>
#include <cstring>
#include <filesystem>

namespace Engine
{
    namespace
    {
        constexpr u64 kHistogramBytes = (SceneExposureHistogram::BinCount + 1) * sizeof(u32);
        // One group reads 16x16 of every other column and row.
        constexpr u32 kGroupPixels = 32;
        // A view that was not lit for this long starts over instead of fading.
        constexpr double kLongestPauseSeconds = 1.0;
        static_assert(sizeof(SceneExposureHistogram) == kHistogramBytes);
    }

    PortableShaderRequest MakeSceneExposureShaderRequest(
        const ShaderSourceFile& source, const char* entryPoint, u32 sampleCount)
    {
        constexpr RHI::ShaderStage stage = RHI::ShaderStage::Compute;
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
        request.ExpectedLayout = {
            { "HdrScene", 't', 0, 0, stage, sampleCount > 1 ? "Texture2DMS" : "Texture2D", "float32x4", 1, 0, 1, 4 },
            { "Histogram", 'u', 0, 0, stage, "RWStructuredBuffer", "uint32", 1, 0, 1, 1 }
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
        return m_Histogram != nullptr;
    }

    Scope<RHI::Buffer> SceneExposurePass::CreateReadback(RHI::Device& device)
    {
        RHI::BufferDescription readback;
        readback.DebugName = "Scene Exposure Histogram Readback";
        readback.SizeBytes = kHistogramBytes;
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

    bool SceneExposurePass::Record(RHI::CommandList& commands, RHI::Texture& sceneColor) const
    {
        return m_Recording && Record(commands, sceneColor, *m_Recording->Readback);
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
        u32 sampleCount, bool meter)
    {
        m_Recording = nullptr;
        Collect(device);
        if (project.ExposureMode != RendererExposureMode::Automatic)
        {
            // The GPU objects stay until the device is idle.
            m_Exposure.Reset();
            m_LastAdapted.reset();
            m_CutPending = true;
            Renderer::PublishSceneExposureEV100(EffectiveExposureEV100(project));
            return project;
        }
        if (snapshot && snapshot->FrameIndex != m_LastFrameIndex)
        {
            const bool jumped = !snapshot->Views.empty()
                && snapshot->Views.front().Camera.TemporalHistoryInvalidated;
            m_CutPending = m_CutPending || jumped || snapshot->MainCameraEntity != m_LastCamera;
            m_LastFrameIndex = snapshot->FrameIndex;
            m_LastCamera = snapshot->MainCameraEntity;
        }

        double exposure = 0.0;
        if (!meter)
            exposure = m_Exposure.Hold(project);
        else
        {
            const auto now = std::chrono::steady_clock::now();
            const double elapsed = m_LastAdapted
                ? std::chrono::duration<double>(now - *m_LastAdapted).count() : 0.0;
            exposure = m_Exposure.Advance(
                project, m_CutPending || elapsed > kLongestPauseSeconds, elapsed);
            m_LastAdapted = now;
            m_CutPending = false;
            if (!m_Histogram && !m_Failed && !Initialize(device, sampleCount))
            {
                m_Failed = true;
                m_Histogram.reset();
                Log::Error("Automatic exposure could not start on this GPU; the exposure stays at EV100 ", exposure);
            }
            const auto free = std::find_if(m_Slots.begin(), m_Slots.end(),
                [](const Slot& slot) { return !slot.Token.IsValid(); });
            if (m_Histogram && free != m_Slots.end())
            {
                if (!free->Readback)
                    free->Readback = CreateReadback(device);
                if (free->Readback)
                {
                    free->EV100 = exposure;
                    free->Cut = m_Exposure.GetCut();
                    m_Recording = &*free;
                }
            }
        }
        Renderer::PublishSceneExposureEV100(exposure);
        return ColorPipelineSettingsAtEV100(project, exposure);
    }

    void SceneExposurePass::Submitted(const RenderGraph::CompileResult& compiled,
        const RenderGraph::ExecuteResult& executed, RenderGraph::PassHandle pass)
    {
        for (size_t index = 0; m_Recording && index < compiled.Passes.size(); ++index)
            if (compiled.Passes[index].Pass.Index == pass.Index && index < executed.Completions.size())
                m_Recording->Token = executed.Completions[index];
        m_Recording = nullptr;
    }

    void SceneExposurePass::ReleaseAfterDeviceIdle()
    {
        m_Recording = nullptr;
        m_Slots = {};
        m_Histogram.reset();
        m_Pipelines = {};
        m_Shaders = {};
        m_Failed = false;
    }
}
