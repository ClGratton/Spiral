#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Renderer/ColorPipelineSettings.h"
#include "Engine/RHI/Device.h"

namespace Engine
{
    struct ToneMapPassConstants
    {
        RendererColorPipelineSettings Settings;
        bool ExactColors = false;
        Math::Vec3 Background;
        Scope<RHI::Buffer> Buffer;
        u64 Generation = 0;
    };

    struct ToneMapPassConstantCacheDiagnostics
    {
        bool HasCurrent = false;
        RendererColorPipelineSettings CurrentSettings;
        u64 CurrentGeneration = 0;
        u64 AllocationCount = 0;
        u64 ReuseCount = 0;
    };

    // Portable scene-linear HDR to display-encoded RGBA8 pass. The first
    // version intentionally owns a small fixed resource set and exposes no
    // backend handles.
    class ToneMapPass final
    {
    public:
        bool Initialize(RHI::Device& device, u32 sceneSampleCount);
        void Shutdown();

        // Exact colors take one sample per pixel instead of the average, so a
        // diagnostic view shows no color that the scene did not write.
        // `background` fills what the scene's alpha leaves open.
        Ref<ToneMapPassConstants> AcquireConstants(
            const RendererColorPipelineSettings& settings, bool exactColors = false,
            const Math::Vec3& background = {}) const;
        ToneMapPassConstantCacheDiagnostics GetConstantCacheDiagnostics() const;
        // `gpuConstants` holds the same constants, but written by an earlier pass of the frame.
        bool Record(RHI::CommandList& commands, RHI::Texture& hdrScene,
            RHI::Texture& output, u32 width, u32 height,
            const ToneMapPassConstants& constants, RHI::Buffer* gpuConstants = nullptr) const;
        bool IsInitialized() const { return m_Pipeline != nullptr; }

    private:
        RHI::Device* m_Device = nullptr;
        Scope<RHI::Shader> m_VertexShader;
        Scope<RHI::Shader> m_PixelShader;
        Scope<RHI::Pipeline> m_Pipeline;
        Scope<RHI::Buffer> m_VertexBuffer;
        Scope<RHI::Buffer> m_IndexBuffer;
        mutable Ref<ToneMapPassConstants> m_CurrentConstants;
        mutable u64 m_ConstantGeneration = 0;
        mutable u64 m_ConstantAllocationCount = 0;
        mutable u64 m_ConstantReuseCount = 0;
    };
}
