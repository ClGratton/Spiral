#pragma once

#include "Engine/RHI/RHICommon.h"
#include "Engine/RHI/Shader.h"

#include <algorithm>
#include <bit>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Engine::RHI
{
    enum class PipelineType
    {
        Graphics,
        Compute,
        RayTracing
    };

    enum class PrimitiveTopology
    {
        TriangleList
    };

    enum class CullMode
    {
        None,
        Front,
        Back
    };

    // How a fragment's depth must relate to the stored one to pass the depth test.
    enum class DepthCompare
    {
        LessOrEqual,
        Less,
        Equal,
        Greater
    };

    enum class VertexInputRate
    {
        PerVertex,
        PerInstance
    };

    struct VertexInputAttribute
    {
        std::string SemanticName;
        u32 SemanticIndex = 0;
        Format AttributeFormat = Format::Unknown;
        u32 InputSlot = 0;
        u32 OffsetBytes = 0;
        VertexInputRate InputRate = VertexInputRate::PerVertex;
        u32 InstanceStepRate = 0;
    };

    struct RootConstantBufferBinding
    {
        u32 ShaderRegister = 0;
        u32 RegisterSpace = 0;
        ShaderStage Visibility = ShaderStage::AllGraphics;
    };

    // The sampled read-only texture table has one portable declaration even
    // while native descriptor realization remains deferred. Space one keeps it
    // separate from the current per-draw b0,space0 constant-buffer contract;
    // the Vulkan offsets reserve distinct bindings when a native consumer is
    // admitted.
    struct SampledTextureTableBinding
    {
        // The bounded shader arrays and the bound logical table must have this
        // identical compile-time capacity, including error slot zero.
        u32 Capacity = 0;
        u32 TextureRegister = 0;
        u32 SamplerRegister = 0;
        u32 RegisterSpace = 1;
        u32 VulkanTextureBindingOffset = 100;
        u32 VulkanSamplerBindingOffset = 300;
    };

    // One or two explicitly-declared sampled textures, in consecutive registers with one
    // sampler, for renderer-internal passes such as tone mapping. Space two keeps writable
    // graph resources separate from the immutable material table in space one.
    struct FixedSampledTextureBinding
    {
        u32 TextureRegister = 0;
        u32 TextureCount = 1;
        u32 SamplerRegister = 0;
        u32 RegisterSpace = 2;
        u32 VulkanTextureBindingOffset = 100;
        u32 VulkanSamplerBindingOffset = 300;
        // Tone mapping uses linear clamp; raw shadow-depth PCF uses explicit
        // point taps so the filter kernel remains shader-defined.
        bool PointSampling = false;
        // The shader declares Texture2DMS and loads individual samples; the bound
        // texture must then be multisampled, and single-sampled otherwise.
        bool Multisampled = false;
    };

    // The first read-only structured-buffer consumer is fixed rather than a
    // general SRV table: one uint4 element shape in t0,space3, visible only to
    // the pixel stage. The stride is part of pipeline/resource compatibility.
    struct FixedReadOnlyStructuredBufferBinding
    {
        u32 ShaderRegister = 0;
        u32 RegisterSpace = 3;
        u32 ElementStrideBytes = 16;
    };

    struct PipelineDescription;

    inline bool IsValidSampledTextureTableBinding(const SampledTextureTableBinding& binding,
        const std::vector<RootConstantBufferBinding>& constantBuffers)
    {
        if (binding.Capacity < 2 || binding.Capacity > kMaximumReadOnlyTextureTableCapacity
            || binding.TextureRegister != 0 || binding.SamplerRegister != 0 || binding.RegisterSpace != 1
            || binding.VulkanTextureBindingOffset != 100 || binding.VulkanSamplerBindingOffset != 300) return false;
        for (const RootConstantBufferBinding& constantBuffer : constantBuffers)
            if (constantBuffer.RegisterSpace == binding.RegisterSpace) return false;
        return true;
    }

    inline bool ShaderDeclaresSampledTextureTableArray(const Shader* shader, char kind,
        std::string_view resourceKind, const SampledTextureTableBinding& binding)
    {
        if (!shader) return false;
        for (const ShaderReflectionBinding& reflected : shader->GetDescription().Reflection)
            if (reflected.Kind == kind && reflected.Register == 0 && reflected.Space == binding.RegisterSpace
                && reflected.ResourceKind == resourceKind && reflected.Count == binding.Capacity)
                return true;
        return false;
    }

    inline bool HasValidSampledTextureTableReflection(const SampledTextureTableBinding& binding,
        const Shader* vertexShader, const Shader* pixelShader)
    {
        // A table may be consumed by either graphics stage. Both independent
        // arrays must still be present in the linked graphics interface.
        return (ShaderDeclaresSampledTextureTableArray(vertexShader, 't', "Texture2D", binding)
                    || ShaderDeclaresSampledTextureTableArray(pixelShader, 't', "Texture2D", binding))
            && (ShaderDeclaresSampledTextureTableArray(vertexShader, 's', "SamplerState", binding)
                    || ShaderDeclaresSampledTextureTableArray(pixelShader, 's', "SamplerState", binding));
    }

    inline bool IsValidSampledTextureTablePipeline(const PipelineDescription& description);

    inline bool IsValidFixedSampledTextureBinding(const FixedSampledTextureBinding& binding,
        const std::vector<RootConstantBufferBinding>& constantBuffers)
    {
        if (binding.TextureRegister != 0 || binding.SamplerRegister != 0 || binding.RegisterSpace != 2
            || binding.TextureCount < 1 || binding.TextureCount > 2
            || binding.VulkanTextureBindingOffset != 100 || binding.VulkanSamplerBindingOffset != 300)
            return false;
        for (const RootConstantBufferBinding& constantBuffer : constantBuffers)
            if (constantBuffer.RegisterSpace == binding.RegisterSpace) return false;
        return true;
    }

    inline bool ShaderDeclaresFixedSampledTexture(const Shader* shader, char kind,
        std::string_view resourceKind, const FixedSampledTextureBinding& binding, u32 shaderRegister = 0)
    {
        if (!shader) return false;
        for (const ShaderReflectionBinding& reflected : shader->GetDescription().Reflection)
            if (reflected.Kind == kind && reflected.Register == shaderRegister && reflected.Space == binding.RegisterSpace
                && reflected.ResourceKind == resourceKind && reflected.Count == 1)
                return true;
        return false;
    }

    inline bool HasValidFixedSampledTextureReflection(const FixedSampledTextureBinding& binding,
        const Shader* vertexShader, const Shader* pixelShader)
    {
        const std::string_view textureKind = binding.Multisampled ? "Texture2DMS" : "Texture2D";
        for (u32 index = 0; index < binding.TextureCount; ++index)
            if (!ShaderDeclaresFixedSampledTexture(vertexShader, 't', textureKind, binding, index)
                && !ShaderDeclaresFixedSampledTexture(pixelShader, 't', textureKind, binding, index))
                return false;
        return (ShaderDeclaresFixedSampledTexture(vertexShader, 's', "SamplerState", binding)
                    || ShaderDeclaresFixedSampledTexture(pixelShader, 's', "SamplerState", binding));
    }

    inline bool IsValidFixedSampledTexturePipeline(const PipelineDescription& description);

    inline bool IsValidFixedReadOnlyStructuredBufferBinding(
        const FixedReadOnlyStructuredBufferBinding& binding,
        const std::vector<RootConstantBufferBinding>& constantBuffers)
    {
        if (binding.ShaderRegister != 0 || binding.RegisterSpace != 3
            || binding.ElementStrideBytes != 16)
            return false;
        for (const RootConstantBufferBinding& constantBuffer : constantBuffers)
            if (constantBuffer.RegisterSpace == binding.RegisterSpace) return false;
        return true;
    }

    inline bool IsFixedStructuredBufferReflectionCandidate(const ShaderReflectionBinding& reflected)
    {
        return reflected.Space == 3
            || reflected.ResourceKind.find("StructuredBuffer") != std::string::npos;
    }

    inline bool IsExactFixedReadOnlyStructuredBufferReflection(
        const ShaderReflectionBinding& reflected)
    {
        return reflected.Kind == 't' && reflected.Register == 0 && reflected.Space == 3
            && reflected.Stages == ShaderStage::Pixel
            && reflected.ResourceKind == "StructuredBuffer"
            && reflected.TypeShape == "uint32x4" && reflected.Count == 1
            && reflected.ByteSize == 0 && reflected.Rows == 1 && reflected.Columns == 4;
    }

    inline bool HasValidFixedReadOnlyStructuredBufferReflection(
        const Shader* vertexShader, const Shader* pixelShader)
    {
        if (!vertexShader || !pixelShader
            || vertexShader->GetDescription().Stage != ShaderStage::Vertex
            || pixelShader->GetDescription().Stage != ShaderStage::Pixel)
            return false;

        u32 candidateCount = 0;
        for (const ShaderReflectionBinding& reflected : vertexShader->GetDescription().Reflection)
        {
            if (!IsFixedStructuredBufferReflectionCandidate(reflected)) continue;
            ++candidateCount;
            if (!IsExactFixedReadOnlyStructuredBufferReflection(reflected)) return false;
            // Even forged stage metadata cannot make a vertex-owned declaration
            // satisfy the fixed pixel-only contract.
            return false;
        }
        for (const ShaderReflectionBinding& reflected : pixelShader->GetDescription().Reflection)
        {
            if (!IsFixedStructuredBufferReflectionCandidate(reflected)) continue;
            ++candidateCount;
            if (!IsExactFixedReadOnlyStructuredBufferReflection(reflected)) return false;
        }
        return candidateCount == 1;
    }

    inline bool HasFixedStructuredBufferReflectionCandidate(
        const Shader* vertexShader, const Shader* pixelShader)
    {
        const auto containsCandidate = [](const Shader* shader)
        {
            return shader && std::any_of(shader->GetDescription().Reflection.begin(),
                shader->GetDescription().Reflection.end(), IsFixedStructuredBufferReflectionCandidate);
        };
        return containsCandidate(vertexShader) || containsCandidate(pixelShader);
    }

    inline bool IsValidFixedReadOnlyStructuredBufferPipeline(const PipelineDescription& description);

    inline bool IsValidFixedReadOnlyStructuredBufferPipelineContract(const PipelineDescription& description);

    struct PipelineDescription
    {
        std::string DebugName;
        PipelineType Type = PipelineType::Graphics;
        Shader* VertexShader = nullptr;
        Shader* PixelShader = nullptr;
        // Compute pipelines use only this shader; the graphics fields stay at their defaults.
        Shader* ComputeShader = nullptr;
        std::vector<VertexInputAttribute> VertexInputs;
        // The currently admitted portable layout is one interleaved per-vertex
        // stream in slot zero. Empty-input pipelines use zero; every nonempty
        // layout declares the exact bound-buffer stride explicitly.
        u32 VertexStrideBytes = 0;
        std::vector<RootConstantBufferBinding> ConstantBufferBindings;
        std::optional<SampledTextureTableBinding> SampledTextureTable;
        std::optional<FixedSampledTextureBinding> FixedSampledTexture;
        std::optional<FixedReadOnlyStructuredBufferBinding> FixedReadOnlyStructuredBuffer;
        PrimitiveTopology Topology = PrimitiveTopology::TriangleList;
        CullMode RasterCullMode = CullMode::Back;
        Format ColorFormat = Format::R8G8B8A8Unorm;
        Format DepthFormat = Format::Unknown;
        // Must equal the sample count of the bound color and depth targets.
        u32 SampleCount = 1;
        // Runs the pixel shader once per sample with that sample's position and depth. The shader
        // must also read SV_SampleIndex: D3D12 decides by the shader, Vulkan needs both.
        bool PerSampleShading = false;
        bool DepthTestEnable = false;
        bool DepthWriteEnable = false;
        DepthCompare DepthTest = DepthCompare::LessOrEqual;
        // Straight-alpha "over" blend into color target zero:
        // color = source.rgb * source.a + destination.rgb * (1 - source.a).
        // Destination alpha is preserved. Used by post-tone-map overlays that
        // read depth as a sampled texture rather than binding it as an attachment.
        bool AlphaBlendEnable = false;
        // With AlphaBlendEnable, source.rgb is already weighted and is added as it is:
        // color = source.rgb + destination.rgb * (1 - source.a), and alpha follows the same rule.
        bool PremultipliedAlpha = false;
    };

    inline bool TryGetVertexInputFormatWidth(Format format, u32& widthBytes)
    {
        switch (format)
        {
            case Format::R32G32Float: widthBytes = 8; return true;
            case Format::R32G32B32Float: widthBytes = 12; return true;
            case Format::R32G32B32A32Float: widthBytes = 16; return true;
            default: return false;
        }
    }

    inline bool IsValidVertexInputLayout(const PipelineDescription& description)
    {
        if (description.VertexInputs.empty())
            return description.VertexStrideBytes == 0;
        if (description.VertexStrideBytes == 0)
            return false;

        for (const VertexInputAttribute& input : description.VertexInputs)
        {
            u32 widthBytes = 0;
            if (input.InputSlot != 0 || input.InputRate != VertexInputRate::PerVertex
                || input.InstanceStepRate != 0 || !TryGetVertexInputFormatWidth(input.AttributeFormat, widthBytes)
                || input.OffsetBytes > std::numeric_limits<u32>::max() - widthBytes
                || input.OffsetBytes + widthBytes > description.VertexStrideBytes)
                return false;
        }
        return true;
    }

    inline bool IsVertexBufferStrideCompatible(const PipelineDescription& description,
        u32 inputSlot, u32 bufferStrideBytes)
    {
        return IsValidVertexInputLayout(description) && !description.VertexInputs.empty()
            && inputSlot == 0 && bufferStrideBytes == description.VertexStrideBytes;
    }

    inline bool IsValidSampledTextureTablePipeline(const PipelineDescription& description)
    {
        return description.SampledTextureTable
            && IsValidSampledTextureTableBinding(*description.SampledTextureTable, description.ConstantBufferBindings)
            && HasValidSampledTextureTableReflection(*description.SampledTextureTable,
                description.VertexShader, description.PixelShader);
    }

    inline bool IsValidFixedSampledTexturePipeline(const PipelineDescription& description)
    {
        return description.FixedSampledTexture
            && IsValidFixedSampledTextureBinding(*description.FixedSampledTexture,
                description.ConstantBufferBindings)
            && HasValidFixedSampledTextureReflection(*description.FixedSampledTexture,
                description.VertexShader, description.PixelShader);
    }

    inline bool IsValidGraphicsOutputContract(const PipelineDescription& description)
    {
        // Colorless graphics pipelines are admitted only for a real writable
        // depth target. This keeps accidental target-less draws fail-closed.
        return std::has_single_bit(description.SampleCount) && description.SampleCount <= 8
            && (description.ColorFormat != Format::Unknown
                || (description.DepthFormat != Format::Unknown
                    && description.DepthTestEnable && description.DepthWriteEnable));
    }

    inline bool IsValidFixedReadOnlyStructuredBufferPipeline(const PipelineDescription& description)
    {
        return description.FixedReadOnlyStructuredBuffer
            && IsValidFixedReadOnlyStructuredBufferBinding(
                *description.FixedReadOnlyStructuredBuffer, description.ConstantBufferBindings)
            && HasValidFixedReadOnlyStructuredBufferReflection(
                description.VertexShader, description.PixelShader);
    }

    inline bool IsValidFixedReadOnlyStructuredBufferPipelineContract(
        const PipelineDescription& description)
    {
        return description.FixedReadOnlyStructuredBuffer
            ? IsValidFixedReadOnlyStructuredBufferPipeline(description)
            : !HasFixedStructuredBufferReflectionCandidate(
                description.VertexShader, description.PixelShader);
    }

    // The shader's reflected 't' (sampled texture) or 'u' (storage) register, if declared.
    inline const ShaderReflectionBinding* FindComputeBinding(const Shader* shader, char kind, u32 shaderRegister)
    {
        if (shader)
            for (const ShaderReflectionBinding& binding : shader->GetDescription().Reflection)
                if (binding.Kind == kind && binding.Register == shaderRegister)
                    return &binding;
        return nullptr;
    }

    inline u32 CountComputeBindings(const Shader* shader, char kind)
    {
        u32 count = 0;
        while (FindComputeBinding(shader, kind, count))
            ++count;
        return count;
    }

    inline bool IsStorageTextureBinding(const ShaderReflectionBinding& binding)
    {
        return binding.Kind == 'u' && binding.ResourceKind.find("Texture") != std::string::npos;
    }

    inline bool IsMultisampledTextureBinding(const ShaderReflectionBinding& binding)
    {
        return binding.Kind == 't' && binding.ResourceKind.find("Texture2DMS") != std::string::npos;
    }

    // Compute layouts come from reflection: single resources in space zero, with
    // consecutive t and u registers from zero, and no constant buffers or samplers.
    inline bool IsValidComputePipeline(const PipelineDescription& description)
    {
        const Shader* shader = description.ComputeShader;
        if (description.Type != PipelineType::Compute || !shader || description.VertexShader || description.PixelShader
            || shader->GetDescription().Stage != ShaderStage::Compute || CountComputeBindings(shader, 'u') == 0)
            return false;
        for (const ShaderReflectionBinding& binding : shader->GetDescription().Reflection)
            if ((binding.Kind != 't' && binding.Kind != 'u') || binding.Space != 0 || binding.Count != 1)
                return false;
        return CountComputeBindings(shader, 't') + CountComputeBindings(shader, 'u')
            == shader->GetDescription().Reflection.size();
    }

    class Pipeline
    {
    public:
        virtual ~Pipeline() = default;

        virtual const PipelineDescription& GetDescription() const = 0;
    };
}
