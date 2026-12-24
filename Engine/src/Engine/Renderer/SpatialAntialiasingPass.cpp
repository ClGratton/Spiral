#include "Engine/Renderer/SpatialAntialiasingPass.h"

#include "Engine/Core/Log.h"
#include "Engine/Renderer/ShaderLibrary.h"
#include "Engine/Renderer/SlangShaderCompiler.h"

#include <filesystem>

namespace Engine
{
    namespace
    {
        enum Cmaa2Stage : size_t { Reset, Edges, DispatchArguments, Candidates, Apply };
        constexpr const char* kCmaa2EntryPoints[] {
            "ResetCS", "EdgesColor2x2CS", "ComputeDispatchArgsCS", "ProcessCandidatesCS", "DeferredColorApply2x2CS" };
        constexpr const char* kFxaaEntryPoints[] { "FilterCS" };
        // A 16x16 group covers 14x14 quads of 2x2 pixels.
        constexpr u32 kCmaa2GroupPixels = 28;
        constexpr u32 kFxaaGroupPixels = 8;

        u32 DivideRoundingUp(u32 value, u32 divisor)
        {
            return (value + divisor - 1) / divisor;
        }
    }

    std::span<const char* const> GetSpatialAntialiasingEntryPoints(SceneEdgeCleanup method)
    {
        if (method == SceneEdgeCleanup::Cmaa2)
            return kCmaa2EntryPoints;
        if (method == SceneEdgeCleanup::Fxaa)
            return kFxaaEntryPoints;
        return {};
    }

    const char* GetSpatialAntialiasingShaderPath(SceneEdgeCleanup method)
    {
        return method == SceneEdgeCleanup::Cmaa2 ? "Engine/Shaders/CMAA2.hlsl" : "Engine/Shaders/FXAA.hlsl";
    }

    PortableShaderRequest MakeSpatialAntialiasingShaderRequest(
        const ShaderSourceFile& source, SceneEdgeCleanup method, const char* entryPoint)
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
        if (method == SceneEdgeCleanup::Fxaa)
        {
            request.ExpectedLayout = {
                { "SourceColor", 't', 0, 0, stage, "Texture2D", "float32x4", 1, 0, 1, 4 },
                { "OutputColor", 'u', 0, 0, stage, "RWTexture2D", "float32x4", 1, 0, 1, 4 }
            };
            return request;
        }
        request.ExpectedLayout = {
            { "g_inoutColorReadonly", 't', 0, 0, stage, "Texture2D", "float32x4", 1, 0, 1, 4 },
            { "g_inoutColorWriteonly", 'u', 0, 0, stage, "RWTexture2D", "float32x4", 1, 0, 1, 4 },
            { "g_workingEdges", 'u', 1, 0, stage, "RWTexture2D", "uint32", 1, 0, 1, 1 },
            { "g_workingShapeCandidates", 'u', 2, 0, stage, "RWStructuredBuffer", "uint32", 1, 0, 1, 1 },
            { "g_workingDeferredBlendLocationList", 'u', 3, 0, stage, "RWStructuredBuffer", "uint32", 1, 0, 1, 1 },
            { "g_workingDeferredBlendItemList", 'u', 4, 0, stage, "RWStructuredBuffer", "uint32x2", 1, 0, 1, 2 },
            { "g_workingDeferredBlendItemListHeads", 'u', 5, 0, stage, "RWTexture2D", "uint32", 1, 0, 1, 1 },
            { "g_workingControlBuffer", 'u', 6, 0, stage, "RWByteAddressBuffer", "unknown", 1, 0, 0, 0 },
            { "g_workingExecuteIndirectBuffer", 'u', 7, 0, stage, "RWByteAddressBuffer", "unknown", 1, 0, 0, 0 }
        };
        return request;
    }

    bool SpatialAntialiasingPass::Initialize(RHI::Device& device, SceneEdgeCleanup method)
    {
        Shutdown();
        const ShaderSourceFile source = ShaderLibrary::LoadSource(
            GetSpatialAntialiasingShaderPath(method), "Scene spatial antialiasing");
        if (source.Status != ShaderSourceStatus::Loaded)
            return false;
        const bool d3d12 = device.GetCapabilities().ActiveBackend == RHI::Backend::NVRHID3D12;
        SlangShaderCompiler compiler(std::filesystem::path("output") / "cache" / "shaders");
        std::vector<Stage> stages;
        for (const char* entryPoint : GetSpatialAntialiasingEntryPoints(method))
        {
            const PortableShaderRequest request = MakeSpatialAntialiasingShaderRequest(source, method, entryPoint);
            const PortableShaderPackage package = compiler.Compile(request);
            std::string error;
            if (!PortableShaderContract::ValidatePackage(request, package, error))
            {
                Log::Error("Spatial antialiasing shader ", entryPoint, " failed validation: ", error);
                return false;
            }
            RHI::ShaderDescription shader;
            shader.DebugName = std::string("Spatial Antialiasing ") + entryPoint;
            shader.SourceName = request.SourceName;
            shader.EntryPoint = "main";
            shader.Stage = RHI::ShaderStage::Compute;
            shader.BinaryFormat = d3d12 ? RHI::ShaderBinaryFormat::Dxil : RHI::ShaderBinaryFormat::Spirv;
            shader.Binary = d3d12 ? package.Dxil : package.Spirv;
            shader.Reflection = package.Reflection;
            Stage stage;
            stage.Shader = device.CreateShader(shader);
            RHI::PipelineDescription pipeline;
            pipeline.DebugName = shader.DebugName;
            pipeline.Type = RHI::PipelineType::Compute;
            pipeline.ComputeShader = stage.Shader.get();
            stage.Pipeline = stage.Shader ? device.CreatePipeline(pipeline) : nullptr;
            if (!stage.Pipeline)
                return false;
            stages.push_back(std::move(stage));
        }
        m_Device = &device;
        m_Method = method;
        m_Stages = std::move(stages);
        return IsInitialized();
    }

    void SpatialAntialiasingPass::Shutdown()
    {
        m_Stages.clear();
        m_Input.reset();
        m_Edges.reset();
        m_ItemHeads.reset();
        m_Candidates.reset();
        m_Locations.reset();
        m_Items.reset();
        m_Control.reset();
        m_Indirect.reset();
        m_Method = SceneEdgeCleanup::None;
        m_Device = nullptr;
    }

    bool SpatialAntialiasingPass::Resize(u32 width, u32 height)
    {
        if (!IsInitialized() || width == 0 || height == 0)
            return false;
        if (m_Input && m_Input->GetDescription().Extent.Width == width
            && m_Input->GetDescription().Extent.Height == height)
            return true;

        const auto texture = [this](const char* name, u32 textureWidth, u32 textureHeight,
            RHI::Format format, RHI::TextureUsage first, RHI::TextureUsage second)
        {
            RHI::TextureDescription description;
            description.DebugName = name;
            description.Extent = { textureWidth, textureHeight };
            description.TextureFormat = format;
            description.Usage = static_cast<RHI::TextureUsage>(
                static_cast<u32>(first) | static_cast<u32>(second));
            Scope<RHI::Texture> created = m_Device->CreateTexture(description);
            if (!created)
                Log::Error("Could not create ", name);
            return created;
        };
        const auto buffer = [this](const char* name, u64 count, u32 stride,
            RHI::BufferUsage extraUsage = RHI::BufferUsage::None)
        {
            RHI::BufferDescription description;
            description.DebugName = name;
            // Stride zero makes a byte-address buffer of 32-bit words.
            description.SizeBytes = count * (stride != 0 ? stride : sizeof(u32));
            description.StrideBytes = stride;
            description.Usage = static_cast<RHI::BufferUsage>(
                static_cast<u32>(RHI::BufferUsage::Storage) | static_cast<u32>(extraUsage));
            Scope<RHI::Buffer> created = m_Device->CreateBuffer(description);
            if (!created)
                Log::Error("Could not create ", name);
            return created;
        };
        m_Input = texture("Scene Display Color Before Cleanup", width, height, RHI::Format::R8G8B8A8Unorm,
            RHI::TextureUsage::RenderTarget, RHI::TextureUsage::ShaderResource);
        if (!m_Input || m_Method != SceneEdgeCleanup::Cmaa2)
            return m_Input != nullptr;

        // Sizes follow Intel's sample. The shader drops appends past them.
        const u64 pixels = static_cast<u64>(width) * height;
        const u32 quadWidth = DivideRoundingUp(width, 2);
        const u32 quadHeight = DivideRoundingUp(height, 2);
        m_Edges = texture("CMAA2 Edges", quadWidth, quadHeight * 2, RHI::Format::R32Uint,
            RHI::TextureUsage::UnorderedAccess, RHI::TextureUsage::None);
        m_ItemHeads = texture("CMAA2 Blend Item Heads", quadWidth, quadHeight, RHI::Format::R32Uint,
            RHI::TextureUsage::UnorderedAccess, RHI::TextureUsage::None);
        m_Candidates = buffer("CMAA2 Shape Candidates", pixels / 4 + 1, sizeof(u32));
        m_Locations = buffer("CMAA2 Blend Locations", (pixels + 3) / 6 + 1, sizeof(u32));
        m_Items = buffer("CMAA2 Blend Items", pixels / 2 + 1, 2 * sizeof(u32));
        m_Control = buffer("CMAA2 Counters", 16, 0);
        m_Indirect = buffer("CMAA2 Dispatch Arguments", 4, 0, RHI::BufferUsage::IndirectArgs);
        if (m_Edges && m_ItemHeads && m_Candidates && m_Locations && m_Items && m_Control && m_Indirect)
            return true;
        m_Input.reset();
        return false;
    }

    bool SpatialAntialiasingPass::Record(RHI::CommandList& commands, RHI::Texture& output) const
    {
        if (!m_Input)
            return false;
        const u32 width = m_Input->GetDescription().Extent.Width;
        const u32 height = m_Input->GetDescription().Extent.Height;
        RHI::ComputeDispatch dispatch;
        dispatch.SampledTextures = { m_Input.get() };
        if (m_Method == SceneEdgeCleanup::Fxaa)
        {
            dispatch.ComputePipeline = m_Stages.front().Pipeline.get();
            dispatch.Storage = {{ &output, nullptr }};
            dispatch.GroupCount[0] = DivideRoundingUp(width, kFxaaGroupPixels);
            dispatch.GroupCount[1] = DivideRoundingUp(height, kFxaaGroupPixels);
            return commands.Dispatch(dispatch);
        }

        for (RHI::Texture* texture : { m_Edges.get(), m_ItemHeads.get() })
            if (!commands.TransitionTexture(*texture, RHI::ResourceState::UnorderedAccess))
                return false;
        for (RHI::Buffer* buffer : { m_Candidates.get(), m_Locations.get(), m_Items.get(),
            m_Control.get(), m_Indirect.get() })
            if (!commands.TransitionBuffer(*buffer, RHI::ResourceState::UnorderedAccess))
                return false;
        dispatch.Storage = {
            { &output, nullptr }, { m_Edges.get(), nullptr }, { nullptr, m_Candidates.get() },
            { nullptr, m_Locations.get() }, { nullptr, m_Items.get() }, { m_ItemHeads.get(), nullptr },
            { nullptr, m_Control.get() }, { nullptr, m_Indirect.get() } };
        const auto run = [&](Cmaa2Stage stage, u32 x, u32 y)
        {
            dispatch.ComputePipeline = m_Stages[stage].Pipeline.get();
            dispatch.GroupCount[0] = x;
            dispatch.GroupCount[1] = y;
            dispatch.IndirectArguments = nullptr;
            dispatch.Storage[7].StorageBuffer = m_Indirect.get();
            return commands.Dispatch(dispatch);
        };
        const auto runIndirect = [&](Cmaa2Stage stage)
        {
            dispatch.ComputePipeline = m_Stages[stage].Pipeline.get();
            dispatch.IndirectArguments = m_Indirect.get();
            // These stages never touch u7, which still needs a buffer.
            dispatch.Storage[7].StorageBuffer = m_Control.get();
            return commands.Dispatch(dispatch);
        };
        // The argument stage reads which list to size from its group count.
        return run(Reset, 1, 1)
            && run(Edges, DivideRoundingUp(width, kCmaa2GroupPixels), DivideRoundingUp(height, kCmaa2GroupPixels))
            && run(DispatchArguments, 2, 1) && runIndirect(Candidates)
            && run(DispatchArguments, 1, 2) && runIndirect(Apply);
    }
}
