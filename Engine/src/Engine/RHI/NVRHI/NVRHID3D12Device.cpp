#include "Engine/RHI/NVRHI/NVRHID3D12Device.h"

#include "Engine/Core/Log.h"
#include "Engine/RHI/SubmissionDependency.h"
#include "Engine/RHI/TextureBindingTable.h"

#if defined(GE_HAS_NVRHI_D3D12)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif

    #include <Windows.h>
    #include <dxgi1_6.h>
    #include <wrl/client.h>

    #include <directx/d3d12.h>
    #include <directx/d3d12sdklayers.h>
    #include <nvrhi/d3d12.h>
    #include <nvrhi/validation.h>
    #include <pix.h>

    #if defined(DeviceCapabilities)
        #undef DeviceCapabilities
    #endif

    #include <cstring>
    #include <algorithm>
    #include <atomic>
    #include <array>
    #include <functional>
    #include <iomanip>
    #include <iterator>
    #include <limits>
    #include <optional>
    #include <sstream>
    #include <string>
    #include <unordered_map>
    #include <unordered_set>
    #include <vector>
#endif

namespace Engine::RHI
{
#if defined(GE_HAS_NVRHI_D3D12)
    namespace
    {
        using Microsoft::WRL::ComPtr;

        std::atomic<u64> s_NextCompletionDeviceId { 1 };
        std::atomic<u64> s_NextResourceOwnerId { 1 };

        D3D12_RESOURCE_STATES ConvertResourceState(ResourceState state)
        {
            switch (state)
            {
                case ResourceState::Common: return D3D12_RESOURCE_STATE_COMMON;
                case ResourceState::RenderTarget: return D3D12_RESOURCE_STATE_RENDER_TARGET;
                case ResourceState::DepthWrite: return D3D12_RESOURCE_STATE_DEPTH_WRITE;
                case ResourceState::ShaderResource: return D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                case ResourceState::UnorderedAccess: return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                case ResourceState::CopySource: return D3D12_RESOURCE_STATE_COPY_SOURCE;
                case ResourceState::CopyDest: return D3D12_RESOURCE_STATE_COPY_DEST;
                case ResourceState::Present: return D3D12_RESOURCE_STATE_PRESENT;
                case ResourceState::Unknown:
                default: return D3D12_RESOURCE_STATE_COMMON;
            }
        }

        bool HasBufferUsage(BufferUsage usage, BufferUsage flag)
        {
            return (static_cast<u32>(usage) & static_cast<u32>(flag)) != 0;
        }

        bool HasTextureUsage(TextureUsage usage, TextureUsage flag)
        {
            return (static_cast<u32>(usage) & static_cast<u32>(flag)) != 0;
        }

        DXGI_FORMAT ConvertFormat(Format format)
        {
            switch (format)
            {
                case Format::R8Unorm: return DXGI_FORMAT_R8_UNORM;
                case Format::R8G8B8A8Unorm: return DXGI_FORMAT_R8G8B8A8_UNORM;
                case Format::R8G8B8A8UnormSrgb: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                case Format::BC5Unorm: return DXGI_FORMAT_BC5_UNORM;
                case Format::BC7Unorm: return DXGI_FORMAT_BC7_UNORM;
                case Format::BC7UnormSrgb: return DXGI_FORMAT_BC7_UNORM_SRGB;
                case Format::R11G11B10Float: return DXGI_FORMAT_R11G11B10_FLOAT;
                case Format::R16G16B16A16Float: return DXGI_FORMAT_R16G16B16A16_FLOAT;
                case Format::R16G16Float: return DXGI_FORMAT_R16G16_FLOAT;
                case Format::R32G32Float: return DXGI_FORMAT_R32G32_FLOAT;
                case Format::R32G32B32Float: return DXGI_FORMAT_R32G32B32_FLOAT;
                case Format::R32G32B32A32Float: return DXGI_FORMAT_R32G32B32A32_FLOAT;
                case Format::R32Uint: return DXGI_FORMAT_R32_UINT;
                case Format::D24UnormS8Uint: return DXGI_FORMAT_D24_UNORM_S8_UINT;
                case Format::D32Float: return DXGI_FORMAT_D32_FLOAT;
                case Format::ASTC4x4Unorm:
                case Format::ASTC4x4UnormSrgb:
                case Format::Unknown:
                default: return DXGI_FORMAT_UNKNOWN;
            }
        }

        DXGI_FORMAT TextureResourceFormat(const TextureDescription& description)
        {
            // A D32 resource sampled as R32 must be typeless at creation while
            // retaining typed DSV/SRV views.
            return description.TextureFormat == Format::D32Float
                    && HasTextureUsage(description.Usage, TextureUsage::DepthStencil)
                    && HasTextureUsage(description.Usage, TextureUsage::ShaderResource)
                ? DXGI_FORMAT_R32_TYPELESS : ConvertFormat(description.TextureFormat);
        }

        DXGI_FORMAT TextureShaderResourceFormat(Format format)
        {
            return format == Format::D32Float
                ? DXGI_FORMAT_R32_FLOAT : ConvertFormat(format);
        }

        D3D12_RESOURCE_FLAGS ConvertTextureFlags(TextureUsage usage)
        {
            D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE;
            if (HasTextureUsage(usage, TextureUsage::RenderTarget))
                flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            if (HasTextureUsage(usage, TextureUsage::DepthStencil))
                flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            if (HasTextureUsage(usage, TextureUsage::UnorderedAccess))
                flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

            return flags;
        }

        D3D12_SHADER_VISIBILITY ConvertShaderVisibility(ShaderStage stage)
        {
            switch (stage)
            {
                case ShaderStage::Vertex: return D3D12_SHADER_VISIBILITY_VERTEX;
                case ShaderStage::Pixel: return D3D12_SHADER_VISIBILITY_PIXEL;
                case ShaderStage::AllGraphics:
                case ShaderStage::All: return D3D12_SHADER_VISIBILITY_ALL;
                default: return D3D12_SHADER_VISIBILITY_ALL;
            }
        }

        D3D12_CULL_MODE ConvertCullMode(CullMode cullMode)
        {
            switch (cullMode)
            {
                case CullMode::None: return D3D12_CULL_MODE_NONE;
                case CullMode::Front: return D3D12_CULL_MODE_FRONT;
                case CullMode::Back: return D3D12_CULL_MODE_BACK;
            }

            return D3D12_CULL_MODE_BACK;
        }

        D3D12_PRIMITIVE_TOPOLOGY_TYPE ConvertPrimitiveTopologyType(PrimitiveTopology topology)
        {
            switch (topology)
            {
                case PrimitiveTopology::TriangleList: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            }

            return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        }

        D3D_PRIMITIVE_TOPOLOGY ConvertPrimitiveTopology(PrimitiveTopology topology)
        {
            switch (topology)
            {
                case PrimitiveTopology::TriangleList: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            }

            return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        }

        D3D12_INPUT_CLASSIFICATION ConvertVertexInputRate(VertexInputRate rate)
        {
            switch (rate)
            {
                case VertexInputRate::PerVertex: return D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
                case VertexInputRate::PerInstance: return D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA;
            }

            return D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        }

        D3D12_COMMAND_LIST_TYPE ConvertCommandListType(QueueType queueType)
        {
            switch (queueType)
            {
                case QueueType::Graphics: return D3D12_COMMAND_LIST_TYPE_DIRECT;
                case QueueType::Compute: return D3D12_COMMAND_LIST_TYPE_COMPUTE;
                case QueueType::Copy: return D3D12_COMMAND_LIST_TYPE_COPY;
            }

            return D3D12_COMMAND_LIST_TYPE_DIRECT;
        }

        DXGI_FORMAT ConvertIndexFormat(IndexFormat format)
        {
            switch (format)
            {
                case IndexFormat::Uint16: return DXGI_FORMAT_R16_UINT;
                case IndexFormat::Uint32: return DXGI_FORMAT_R32_UINT;
            }

            return DXGI_FORMAT_R16_UINT;
        }

        std::string HResultToString(HRESULT result)
        {
            std::ostringstream stream;
            stream << "0x" << std::hex << std::uppercase << static_cast<unsigned long>(result);
            return stream.str();
        }

        std::string WideToUtf8(const wchar_t* value)
        {
            if (!value || value[0] == L'\0')
                return {};

            const int requiredSize = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
            if (requiredSize <= 0)
                return {};

            std::string result(static_cast<size_t>(requiredSize), '\0');
            WideCharToMultiByte(CP_UTF8, 0, value, -1, result.data(), requiredSize, nullptr, nullptr);
            if (!result.empty() && result.back() == '\0')
                result.pop_back();

            return result;
        }

        std::wstring Utf8ToWide(const std::string& value)
        {
            if (value.empty())
                return {};

            const int requiredSize = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
            if (requiredSize <= 0)
                return {};

            std::wstring result(static_cast<size_t>(requiredSize), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, result.data(), requiredSize);
            if (!result.empty() && result.back() == L'\0')
                result.pop_back();

            return result;
        }

        class NVRHIMessageCallback final : public nvrhi::IMessageCallback
        {
        public:
            void message(nvrhi::MessageSeverity severity, const char* messageText) override
            {
                switch (severity)
                {
                    case nvrhi::MessageSeverity::Info:
                        Log::Info("[NVRHI] ", messageText);
                        break;
                    case nvrhi::MessageSeverity::Warning:
                        Log::Warn("[NVRHI] ", messageText);
                        break;
                    case nvrhi::MessageSeverity::Error:
                    case nvrhi::MessageSeverity::Fatal:
                        Log::Error("[NVRHI] ", messageText);
                        break;
                }
            }
        };

        class NVRHID3D12Buffer final : public Buffer
        {
        public:
            NVRHID3D12Buffer(BufferDescription description, u64 ownerId)
                : m_Description(std::move(description)), m_OwnerId(ownerId)
            {
            }

            ~NVRHID3D12Buffer() override
            {
                if (m_MappedData)
                    Unmap();
                if (m_OwnershipTracker && !m_OwnershipTracker->Unregister(*this))
                {
                    Log::Error("D3D12 RHI buffer destruction rejected while queue ownership is pending: ", m_Description.DebugName);
                    std::terminate();
                }
            }

            void SetOwnershipTracker(BufferOwnershipTracker* tracker) { m_OwnershipTracker = tracker; }

            bool Initialize(ID3D12Device* device)
            {
                if (!device || m_Description.SizeBytes == 0)
                    return false;

                D3D12_HEAP_PROPERTIES heapProperties {};
                heapProperties.Type = GetHeapType();
                heapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
                heapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
                heapProperties.CreationNodeMask = 1;
                heapProperties.VisibleNodeMask = 1;

                D3D12_RESOURCE_DESC bufferDesc {};
                bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                bufferDesc.Width = m_Description.SizeBytes;
                bufferDesc.Height = 1;
                bufferDesc.DepthOrArraySize = 1;
                bufferDesc.MipLevels = 1;
                bufferDesc.Format = DXGI_FORMAT_UNKNOWN;
                bufferDesc.SampleDesc.Count = 1;
                bufferDesc.SampleDesc.Quality = 0;
                bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                const bool storage = m_Description.CpuAccess == BufferCpuAccess::None
                    && HasBufferUsage(m_Description.Usage, BufferUsage::Storage);
                bufferDesc.Flags = storage ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;

                const HRESULT result = device->CreateCommittedResource(
                    &heapProperties,
                    D3D12_HEAP_FLAG_NONE,
                    &bufferDesc,
                    // D3D12 creates default-heap buffers in COMMON and promotes them on first use.
                    storage ? D3D12_RESOURCE_STATE_COMMON : GetInitialState(),
                    nullptr,
                    IID_PPV_ARGS(&m_Resource));

                if (FAILED(result))
                {
                    Log::Error("Could not create D3D12 RHI buffer '", m_Description.DebugName, "': ", HResultToString(result));
                    return false;
                }

                const std::wstring name = Utf8ToWide(m_Description.DebugName);
                if (!name.empty())
                    m_Resource->SetName(name.c_str());

                m_CurrentState = GetInitialState();
                m_TrackedState = m_Description.InitialState;
                return true;
            }

            const BufferDescription& GetDescription() const override
            {
                return m_Description;
            }

            void* Map() override
            {
                if (!m_Resource || m_Description.CpuAccess == BufferCpuAccess::None)
                    return nullptr;

                if (m_MappedData)
                    return m_MappedData;

                D3D12_RANGE readRange {};
                if (m_Description.CpuAccess == BufferCpuAccess::Read)
                    readRange.End = static_cast<SIZE_T>(m_Description.SizeBytes);

                const HRESULT result = m_Resource->Map(0, &readRange, &m_MappedData);
                if (FAILED(result))
                {
                    Log::Error("Could not map D3D12 RHI buffer '", m_Description.DebugName, "': ", HResultToString(result));
                    return nullptr;
                }

                return m_MappedData;
            }

            void Unmap() override
            {
                if (!m_Resource || !m_MappedData)
                    return;

                D3D12_RANGE writtenRange {};
                if (m_Description.CpuAccess == BufferCpuAccess::Write)
                    writtenRange.End = static_cast<SIZE_T>(m_Description.SizeBytes);

                m_Resource->Unmap(0, &writtenRange);
                m_MappedData = nullptr;
            }

            ID3D12Resource* GetResource() const
            {
                return m_Resource.Get();
            }

            D3D12_RESOURCE_STATES GetCurrentState() const
            {
                return m_CurrentState;
            }

            void SetCurrentState(D3D12_RESOURCE_STATES state)
            {
                m_CurrentState = state;
            }

            ResourceState GetTrackedState() const { return m_TrackedState; }
            void SetTrackedState(ResourceState state) { m_TrackedState = state; }

            u64 GetOwnerId() const { return m_OwnerId; }

        private:
            D3D12_HEAP_TYPE GetHeapType() const
            {
                switch (m_Description.CpuAccess)
                {
                    case BufferCpuAccess::Write: return D3D12_HEAP_TYPE_UPLOAD;
                    case BufferCpuAccess::Read: return D3D12_HEAP_TYPE_READBACK;
                    case BufferCpuAccess::None:
                    default: return D3D12_HEAP_TYPE_DEFAULT;
                }
            }

            D3D12_RESOURCE_STATES GetInitialState() const
            {
                switch (m_Description.CpuAccess)
                {
                    case BufferCpuAccess::Write: return D3D12_RESOURCE_STATE_GENERIC_READ;
                    case BufferCpuAccess::Read: return D3D12_RESOURCE_STATE_COPY_DEST;
                    case BufferCpuAccess::None:
                    default: return ConvertResourceState(m_Description.InitialState);
                }
            }

        private:
            BufferDescription m_Description;
            const u64 m_OwnerId;
            ComPtr<ID3D12Resource> m_Resource;
            void* m_MappedData = nullptr;
            D3D12_RESOURCE_STATES m_CurrentState = D3D12_RESOURCE_STATE_COMMON;
            ResourceState m_TrackedState = ResourceState::Common;
            BufferOwnershipTracker* m_OwnershipTracker = nullptr;
        };

        class NVRHID3D12Texture final : public Texture
        {
        public:
            NVRHID3D12Texture(TextureDescription description, u64 ownerId)
                : m_Description(std::move(description)), m_OwnerId(ownerId)
            {
            }

            ~NVRHID3D12Texture() override
            {
                if (m_OwnershipTracker && !m_OwnershipTracker->Unregister(*this))
                {
                    Log::Error("D3D12 RHI texture destruction rejected while queue ownership is pending: ", m_Description.DebugName);
                    std::terminate();
                }
            }

            bool Initialize(ID3D12Device* device)
            {
                if (!device || m_Description.Extent.Width == 0 || m_Description.Extent.Height == 0)
                    return false;

                const DXGI_FORMAT viewFormat = ConvertFormat(m_Description.TextureFormat);
                const DXGI_FORMAT resourceFormat = TextureResourceFormat(m_Description);
                if (viewFormat == DXGI_FORMAT_UNKNOWN || resourceFormat == DXGI_FORMAT_UNKNOWN)
                {
                    Log::Error("Could not create D3D12 RHI texture '", m_Description.DebugName, "': unsupported format");
                    return false;
                }

                D3D12_HEAP_PROPERTIES heapProperties {};
                heapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
                heapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
                heapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
                heapProperties.CreationNodeMask = 1;
                heapProperties.VisibleNodeMask = 1;

                D3D12_RESOURCE_DESC textureDesc {};
                textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                textureDesc.Width = m_Description.Extent.Width;
                textureDesc.Height = m_Description.Extent.Height;
                textureDesc.DepthOrArraySize = static_cast<UINT16>(m_Description.ArrayLayers);
                textureDesc.MipLevels = static_cast<UINT16>(m_Description.MipLevels);
                textureDesc.Format = resourceFormat;
                textureDesc.SampleDesc.Count = m_Description.SampleCount == 0 ? 1 : m_Description.SampleCount;
                textureDesc.SampleDesc.Quality = 0;
                textureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                textureDesc.Flags = ConvertTextureFlags(m_Description.Usage);

                D3D12_CLEAR_VALUE clearValue {};
                D3D12_CLEAR_VALUE* clearValuePtr = nullptr;
                if (HasTextureUsage(m_Description.Usage, TextureUsage::DepthStencil))
                {
                    clearValue.Format = viewFormat;
                    clearValue.DepthStencil.Depth = m_Description.ExpectedClearDepth;
                    clearValue.DepthStencil.Stencil = 0;
                    clearValuePtr = &clearValue;
                }
                else if (HasTextureUsage(m_Description.Usage, TextureUsage::RenderTarget))
                {
                    clearValue.Format = viewFormat;
                    clearValue.Color[0] = 0.0f;
                    clearValue.Color[1] = 0.0f;
                    clearValue.Color[2] = 0.0f;
                    clearValue.Color[3] = 1.0f;
                    clearValuePtr = &clearValue;
                }

                const HRESULT result = device->CreateCommittedResource(
                    &heapProperties,
                    D3D12_HEAP_FLAG_NONE,
                    &textureDesc,
                    ConvertResourceState(m_Description.InitialState),
                    clearValuePtr,
                    IID_PPV_ARGS(&m_Resource));

                if (FAILED(result))
                {
                    Log::Error("Could not create D3D12 RHI texture '", m_Description.DebugName, "': ", HResultToString(result));
                    return false;
                }

                const std::wstring name = Utf8ToWide(m_Description.DebugName);
                if (!name.empty())
                    m_Resource->SetName(name.c_str());

                if (HasTextureUsage(m_Description.Usage, TextureUsage::RenderTarget)
                    && !CreateOutputView(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV))
                    return false;
                if (HasTextureUsage(m_Description.Usage, TextureUsage::DepthStencil)
                    && !CreateOutputView(device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV))
                    return false;

                m_CurrentState = ConvertResourceState(m_Description.InitialState);
                m_TrackedState = m_Description.InitialState;

                return true;
            }

            const TextureDescription& GetDescription() const override
            {
                return m_Description;
            }

            ID3D12Resource* GetResource() const
            {
                return m_Resource.Get();
            }

            D3D12_CPU_DESCRIPTOR_HANDLE GetRenderTargetView() const { return m_RenderTargetView; }
            D3D12_CPU_DESCRIPTOR_HANDLE GetDepthStencilView() const { return m_DepthStencilView; }
            D3D12_RESOURCE_STATES GetCurrentState() const { return m_CurrentState; }
            void SetCurrentState(D3D12_RESOURCE_STATES state) { m_CurrentState = state; }
            ResourceState GetTrackedState() const { return m_TrackedState; }
            void SetTrackedState(ResourceState state) { m_TrackedState = state; }
            u64 GetOwnerId() const { return m_OwnerId; }
            void SetOwnershipTracker(TextureOwnershipTracker* tracker) { m_OwnershipTracker = tracker; }

        private:
            bool CreateOutputView(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type)
            {
                D3D12_DESCRIPTOR_HEAP_DESC descriptorHeapDesc {};
                descriptorHeapDesc.Type = type;
                descriptorHeapDesc.NumDescriptors = 1;
                ComPtr<ID3D12DescriptorHeap> descriptorHeap;
                if (FAILED(device->CreateDescriptorHeap(&descriptorHeapDesc, IID_PPV_ARGS(&descriptorHeap))))
                {
                    Log::Error("Could not create D3D12 RHI output descriptor for texture '", m_Description.DebugName, "'");
                    return false;
                }

                const D3D12_CPU_DESCRIPTOR_HANDLE handle = descriptorHeap->GetCPUDescriptorHandleForHeapStart();
                if (type == D3D12_DESCRIPTOR_HEAP_TYPE_RTV)
                {
                    device->CreateRenderTargetView(m_Resource.Get(), nullptr, handle);
                    m_RenderTargetDescriptorHeap = std::move(descriptorHeap);
                    m_RenderTargetView = handle;
                }
                else
                {
                    D3D12_DEPTH_STENCIL_VIEW_DESC description {};
                    description.Format = ConvertFormat(m_Description.TextureFormat);
                    description.ViewDimension = m_Description.SampleCount > 1
                        ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
                    description.Flags = D3D12_DSV_FLAG_NONE;
                    device->CreateDepthStencilView(m_Resource.Get(), &description, handle);
                    m_DepthStencilDescriptorHeap = std::move(descriptorHeap);
                    m_DepthStencilView = handle;
                }
                return true;
            }

            TextureDescription m_Description;
            const u64 m_OwnerId;
            ComPtr<ID3D12Resource> m_Resource;
            ComPtr<ID3D12DescriptorHeap> m_RenderTargetDescriptorHeap;
            ComPtr<ID3D12DescriptorHeap> m_DepthStencilDescriptorHeap;
            D3D12_CPU_DESCRIPTOR_HANDLE m_RenderTargetView {};
            D3D12_CPU_DESCRIPTOR_HANDLE m_DepthStencilView {};
            D3D12_RESOURCE_STATES m_CurrentState = D3D12_RESOURCE_STATE_COMMON;
            ResourceState m_TrackedState = ResourceState::Common;
            TextureOwnershipTracker* m_OwnershipTracker = nullptr;
        };

        class NVRHID3D12Shader final : public Shader
        {
        public:
            explicit NVRHID3D12Shader(ShaderDescription description)
                : m_Description(std::move(description))
            {
            }

            bool Initialize()
            {
                if (m_Description.Stage == ShaderStage::None
                    || m_Description.BinaryFormat != ShaderBinaryFormat::Dxil
                    || m_Description.Binary.empty())
                {
                    Log::Error("D3D12 RHI shader '", m_Description.DebugName,
                        "' requires engine-owned precompiled DXIL; runtime D3DCompile is not available");
                    return false;
                }
                m_Bytecode = m_Description.Binary;
                return true;
            }

            const ShaderDescription& GetDescription() const override
            {
                return m_Description;
            }

            const void* GetBytecode() const
            {
                return m_Bytecode.empty() ? nullptr : m_Bytecode.data();
            }

            u64 GetBytecodeSize() const
            {
                return static_cast<u64>(m_Bytecode.size());
            }

        private:
            ShaderDescription m_Description;
            std::vector<u8> m_Bytecode;
        };

        class NVRHID3D12Pipeline final : public Pipeline
        {
        public:
            explicit NVRHID3D12Pipeline(PipelineDescription description)
                : m_Description(std::move(description))
            {
            }

            // Descriptors of the last dispatch. The resources are held so that a later
            // allocation at the same address cannot match a stale descriptor.
            struct ComputeDescriptors
            {
                std::vector<ComPtr<ID3D12Resource>> Resources;
                ComPtr<ID3D12DescriptorHeap> Heap;
            };
            ComputeDescriptors& GetComputeDescriptors() { return m_ComputeDescriptors; }
            ID3D12CommandSignature* GetDispatchSignature() const { return m_DispatchSignature.Get(); }

            bool InitializeCompute(ID3D12Device* device)
            {
                const NVRHID3D12ShaderNativeHandles shader = GetNVRHID3D12ShaderNativeHandles(*m_Description.ComputeShader);
                if (!device || !shader.Bytecode || shader.BytecodeSize == 0)
                    return false;
                std::vector<D3D12_DESCRIPTOR_RANGE> ranges;
                UINT offset = 0;
                for (const char kind : { 't', 'u' })
                {
                    const UINT count = CountComputeBindings(m_Description.ComputeShader, kind);
                    if (count == 0)
                        continue;
                    D3D12_DESCRIPTOR_RANGE range {};
                    range.RangeType = kind == 't' ? D3D12_DESCRIPTOR_RANGE_TYPE_SRV : D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
                    range.NumDescriptors = count;
                    range.OffsetInDescriptorsFromTableStart = offset;
                    ranges.push_back(range);
                    offset += count;
                }
                D3D12_ROOT_PARAMETER table {};
                table.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                table.DescriptorTable = { static_cast<UINT>(ranges.size()), ranges.data() };
                table.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                D3D12_ROOT_SIGNATURE_DESC rootDescription {};
                rootDescription.NumParameters = 1;
                rootDescription.pParameters = &table;
                ComPtr<ID3DBlob> blob;
                ComPtr<ID3DBlob> errors;
                HRESULT result = D3D12SerializeRootSignature(&rootDescription, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
                if (SUCCEEDED(result))
                    result = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&m_RootSignature));
                if (SUCCEEDED(result))
                {
                    D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline {};
                    pipeline.pRootSignature = m_RootSignature.Get();
                    pipeline.CS = { shader.Bytecode, static_cast<SIZE_T>(shader.BytecodeSize) };
                    result = device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&m_PipelineState));
                }
                if (SUCCEEDED(result))
                {
                    D3D12_INDIRECT_ARGUMENT_DESC argument {};
                    argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
                    D3D12_COMMAND_SIGNATURE_DESC signature {};
                    signature.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
                    signature.NumArgumentDescs = 1;
                    signature.pArgumentDescs = &argument;
                    result = device->CreateCommandSignature(&signature, nullptr, IID_PPV_ARGS(&m_DispatchSignature));
                }
                if (FAILED(result))
                {
                    Log::Error("Could not create D3D12 RHI compute pipeline '", m_Description.DebugName, "': ", HResultToString(result));
                    return false;
                }
                m_PipelineState->SetName(Utf8ToWide(m_Description.DebugName).c_str());
                return true;
            }

            bool Initialize(ID3D12Device* device)
            {
                if (!device || m_Description.Type != PipelineType::Graphics || !m_Description.VertexShader || !m_Description.PixelShader)
                    return false;

                if (!CreateRootSignature(device))
                    return false;

                return CreateGraphicsPipelineState(device);
            }

            const PipelineDescription& GetDescription() const override
            {
                return m_Description;
            }

            ID3D12RootSignature* GetRootSignature() const
            {
                return m_RootSignature.Get();
            }

            ID3D12PipelineState* GetPipelineState() const
            {
                return m_PipelineState.Get();
            }

            u32 GetTextureTableRootParameterIndex() const { return static_cast<u32>(m_Description.ConstantBufferBindings.size()); }
            u32 GetSamplerTableRootParameterIndex() const { return GetTextureTableRootParameterIndex() + 1; }
            u32 GetFixedTextureRootParameterIndex() const
            {
                return static_cast<u32>(m_Description.ConstantBufferBindings.size())
                    + (m_Description.SampledTextureTable ? 2u : 0u);
            }
            u32 GetFixedStructuredBufferRootParameterIndex() const
            {
                return static_cast<u32>(m_Description.ConstantBufferBindings.size())
                    + (m_Description.SampledTextureTable ? 2u : 0u)
                    + (m_Description.FixedSampledTexture ? 1u : 0u);
            }

        private:
            bool CreateRootSignature(ID3D12Device* device)
            {
                std::vector<D3D12_ROOT_PARAMETER> rootParameters;
                rootParameters.reserve(m_Description.ConstantBufferBindings.size()
                    + (m_Description.SampledTextureTable ? 2u : 0u)
                    + (m_Description.FixedSampledTexture ? 1u : 0u)
                    + (m_Description.FixedReadOnlyStructuredBuffer ? 1u : 0u));
                for (const RootConstantBufferBinding& binding : m_Description.ConstantBufferBindings)
                {
                    D3D12_ROOT_PARAMETER rootParameter {};
                    rootParameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
                    rootParameter.Descriptor.ShaderRegister = binding.ShaderRegister;
                    rootParameter.Descriptor.RegisterSpace = binding.RegisterSpace;
                    rootParameter.ShaderVisibility = ConvertShaderVisibility(binding.Visibility);
                    rootParameters.push_back(rootParameter);
                }

                std::array<D3D12_DESCRIPTOR_RANGE, 3> tableRanges {};
                if (m_Description.SampledTextureTable)
                {
                    tableRanges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                    tableRanges[0].NumDescriptors = m_Description.SampledTextureTable->Capacity;
                    tableRanges[0].BaseShaderRegister = m_Description.SampledTextureTable->TextureRegister;
                    tableRanges[0].RegisterSpace = m_Description.SampledTextureTable->RegisterSpace;
                    tableRanges[0].OffsetInDescriptorsFromTableStart = 0;
                    D3D12_ROOT_PARAMETER textureTable {};
                    textureTable.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                    textureTable.DescriptorTable = { 1, &tableRanges[0] };
                    textureTable.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                    rootParameters.push_back(textureTable);

                    tableRanges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
                    tableRanges[1].NumDescriptors = m_Description.SampledTextureTable->Capacity;
                    tableRanges[1].BaseShaderRegister = m_Description.SampledTextureTable->SamplerRegister;
                    tableRanges[1].RegisterSpace = m_Description.SampledTextureTable->RegisterSpace;
                    tableRanges[1].OffsetInDescriptorsFromTableStart = 0;
                    D3D12_ROOT_PARAMETER samplerTable {};
                    samplerTable.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                    samplerTable.DescriptorTable = { 1, &tableRanges[1] };
                    samplerTable.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                    rootParameters.push_back(samplerTable);
                }

                if (m_Description.FixedSampledTexture)
                {
                    tableRanges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                    tableRanges[2].NumDescriptors = m_Description.FixedSampledTexture->TextureCount;
                    tableRanges[2].BaseShaderRegister = m_Description.FixedSampledTexture->TextureRegister;
                    tableRanges[2].RegisterSpace = m_Description.FixedSampledTexture->RegisterSpace;
                    tableRanges[2].OffsetInDescriptorsFromTableStart = 0;
                    D3D12_ROOT_PARAMETER texture {};
                    texture.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                    texture.DescriptorTable = { 1, &tableRanges[2] };
                    texture.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                    rootParameters.push_back(texture);
                }

                if (m_Description.FixedReadOnlyStructuredBuffer)
                {
                    D3D12_ROOT_PARAMETER structuredBuffer {};
                    structuredBuffer.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
                    structuredBuffer.Descriptor.ShaderRegister =
                        m_Description.FixedReadOnlyStructuredBuffer->ShaderRegister;
                    structuredBuffer.Descriptor.RegisterSpace =
                        m_Description.FixedReadOnlyStructuredBuffer->RegisterSpace;
                    structuredBuffer.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                    rootParameters.push_back(structuredBuffer);
                }

                D3D12_ROOT_SIGNATURE_DESC rootSignatureDesc {};
                rootSignatureDesc.NumParameters = static_cast<UINT>(rootParameters.size());
                rootSignatureDesc.pParameters = rootParameters.empty() ? nullptr : rootParameters.data();
                D3D12_STATIC_SAMPLER_DESC fixedSampler {};
                if (m_Description.FixedSampledTexture)
                {
                    fixedSampler.Filter = m_Description.FixedSampledTexture->PointSampling
                        ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
                    fixedSampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                    fixedSampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                    fixedSampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                    fixedSampler.MipLODBias = 0.0f;
                    fixedSampler.MaxAnisotropy = 1;
                    fixedSampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
                    fixedSampler.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
                    fixedSampler.MinLOD = 0.0f;
                    fixedSampler.MaxLOD = D3D12_FLOAT32_MAX;
                    fixedSampler.ShaderRegister = m_Description.FixedSampledTexture->SamplerRegister;
                    fixedSampler.RegisterSpace = m_Description.FixedSampledTexture->RegisterSpace;
                    fixedSampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                    rootSignatureDesc.NumStaticSamplers = 1;
                    rootSignatureDesc.pStaticSamplers = &fixedSampler;
                }
                rootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT
                    | D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS
                    | D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS
                    | D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;

                ComPtr<ID3DBlob> signatureBlob;
                ComPtr<ID3DBlob> signatureErrors;
                const HRESULT serializeResult = D3D12SerializeRootSignature(&rootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signatureBlob, &signatureErrors);
                if (FAILED(serializeResult))
                {
                    if (signatureErrors)
                        Log::Error("Could not serialize D3D12 RHI root signature '", m_Description.DebugName, "': ", static_cast<const char*>(signatureErrors->GetBufferPointer()));
                    else
                        Log::Error("Could not serialize D3D12 RHI root signature '", m_Description.DebugName, "': ", HResultToString(serializeResult));
                    return false;
                }

                const HRESULT createResult = device->CreateRootSignature(
                    0,
                    signatureBlob->GetBufferPointer(),
                    signatureBlob->GetBufferSize(),
                    IID_PPV_ARGS(&m_RootSignature));
                if (FAILED(createResult))
                {
                    Log::Error("Could not create D3D12 RHI root signature '", m_Description.DebugName, "': ", HResultToString(createResult));
                    return false;
                }

                const std::wstring name = Utf8ToWide(m_Description.DebugName + " Root Signature");
                if (!name.empty())
                    m_RootSignature->SetName(name.c_str());

                return true;
            }

            bool CreateGraphicsPipelineState(ID3D12Device* device)
            {
                const NVRHID3D12ShaderNativeHandles vertexShader = GetNVRHID3D12ShaderNativeHandles(*m_Description.VertexShader);
                const NVRHID3D12ShaderNativeHandles pixelShader = GetNVRHID3D12ShaderNativeHandles(*m_Description.PixelShader);
                if (!vertexShader.Bytecode || vertexShader.BytecodeSize == 0 || !pixelShader.Bytecode || pixelShader.BytecodeSize == 0)
                {
                    Log::Error("Could not create D3D12 RHI pipeline '", m_Description.DebugName, "': shader bytecode is missing");
                    return false;
                }

                std::vector<D3D12_INPUT_ELEMENT_DESC> inputElements;
                inputElements.reserve(m_Description.VertexInputs.size());
                for (const VertexInputAttribute& input : m_Description.VertexInputs)
                {
                    const DXGI_FORMAT format = ConvertFormat(input.AttributeFormat);
                    if (format == DXGI_FORMAT_UNKNOWN)
                    {
                        Log::Error("Could not create D3D12 RHI pipeline '", m_Description.DebugName, "': unsupported vertex input format");
                        return false;
                    }

                    D3D12_INPUT_ELEMENT_DESC inputElement {};
                    inputElement.SemanticName = input.SemanticName.c_str();
                    inputElement.SemanticIndex = input.SemanticIndex;
                    inputElement.Format = format;
                    inputElement.InputSlot = input.InputSlot;
                    inputElement.AlignedByteOffset = input.OffsetBytes;
                    inputElement.InputSlotClass = ConvertVertexInputRate(input.InputRate);
                    inputElement.InstanceDataStepRate = input.InstanceStepRate;
                    inputElements.push_back(inputElement);
                }

                D3D12_RENDER_TARGET_BLEND_DESC renderTargetBlend {};
                renderTargetBlend.BlendEnable = m_Description.AlphaBlendEnable ? TRUE : FALSE;
                renderTargetBlend.LogicOpEnable = FALSE;
                renderTargetBlend.SrcBlend = m_Description.AlphaBlendEnable && !m_Description.PremultipliedAlpha ? D3D12_BLEND_SRC_ALPHA : D3D12_BLEND_ONE;
                renderTargetBlend.DestBlend = m_Description.AlphaBlendEnable ? D3D12_BLEND_INV_SRC_ALPHA : D3D12_BLEND_ZERO;
                renderTargetBlend.BlendOp = D3D12_BLEND_OP_ADD;
                renderTargetBlend.SrcBlendAlpha = m_Description.AlphaBlendEnable && !m_Description.PremultipliedAlpha ? D3D12_BLEND_ZERO : D3D12_BLEND_ONE;
                renderTargetBlend.DestBlendAlpha = !m_Description.AlphaBlendEnable ? D3D12_BLEND_ZERO
                    : m_Description.PremultipliedAlpha ? D3D12_BLEND_INV_SRC_ALPHA : D3D12_BLEND_ONE;
                renderTargetBlend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                renderTargetBlend.LogicOp = D3D12_LOGIC_OP_NOOP;
                renderTargetBlend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

                D3D12_GRAPHICS_PIPELINE_STATE_DESC pipelineDesc {};
                pipelineDesc.pRootSignature = m_RootSignature.Get();
                pipelineDesc.VS = { vertexShader.Bytecode, static_cast<SIZE_T>(vertexShader.BytecodeSize) };
                pipelineDesc.PS = { pixelShader.Bytecode, static_cast<SIZE_T>(pixelShader.BytecodeSize) };
                pipelineDesc.BlendState.AlphaToCoverageEnable = FALSE;
                pipelineDesc.BlendState.IndependentBlendEnable = FALSE;
                pipelineDesc.BlendState.RenderTarget[0] = renderTargetBlend;
                pipelineDesc.SampleMask = std::numeric_limits<unsigned int>::max();
                pipelineDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
                pipelineDesc.RasterizerState.CullMode = ConvertCullMode(m_Description.RasterCullMode);
                pipelineDesc.RasterizerState.FrontCounterClockwise = FALSE;
                pipelineDesc.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
                pipelineDesc.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
                pipelineDesc.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
                pipelineDesc.RasterizerState.DepthClipEnable = TRUE;
                pipelineDesc.RasterizerState.MultisampleEnable = m_Description.SampleCount > 1 ? TRUE : FALSE;
                pipelineDesc.RasterizerState.AntialiasedLineEnable = FALSE;
                pipelineDesc.RasterizerState.ForcedSampleCount = 0;
                pipelineDesc.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
                pipelineDesc.DepthStencilState.DepthEnable = m_Description.DepthTestEnable ? TRUE : FALSE;
                pipelineDesc.DepthStencilState.DepthWriteMask = m_Description.DepthWriteEnable ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
                pipelineDesc.DepthStencilState.DepthFunc =
                    m_Description.DepthTest == DepthCompare::Less ? D3D12_COMPARISON_FUNC_LESS
                    : m_Description.DepthTest == DepthCompare::Equal ? D3D12_COMPARISON_FUNC_EQUAL
                    : m_Description.DepthTest == DepthCompare::Greater ? D3D12_COMPARISON_FUNC_GREATER
                    : D3D12_COMPARISON_FUNC_LESS_EQUAL;
                pipelineDesc.DepthStencilState.StencilEnable = FALSE;
                pipelineDesc.InputLayout = { inputElements.empty() ? nullptr : inputElements.data(), static_cast<UINT>(inputElements.size()) };
                pipelineDesc.PrimitiveTopologyType = ConvertPrimitiveTopologyType(m_Description.Topology);
                pipelineDesc.NumRenderTargets = m_Description.ColorFormat == Format::Unknown ? 0 : 1;
                if (pipelineDesc.NumRenderTargets != 0)
                    pipelineDesc.RTVFormats[0] = ConvertFormat(m_Description.ColorFormat);
                pipelineDesc.DSVFormat = ConvertFormat(m_Description.DepthFormat);
                pipelineDesc.SampleDesc.Count = m_Description.SampleCount;
                pipelineDesc.SampleDesc.Quality = 0;

                const HRESULT result = device->CreateGraphicsPipelineState(&pipelineDesc, IID_PPV_ARGS(&m_PipelineState));
                if (FAILED(result))
                {
                    Log::Error("Could not create D3D12 RHI graphics pipeline '", m_Description.DebugName, "': ", HResultToString(result));
                    return false;
                }

                const std::wstring name = Utf8ToWide(m_Description.DebugName);
                if (!name.empty())
                    m_PipelineState->SetName(name.c_str());

                return true;
            }

        private:
            PipelineDescription m_Description;
            ComputeDescriptors m_ComputeDescriptors;
            ComPtr<ID3D12CommandSignature> m_DispatchSignature;
            ComPtr<ID3D12RootSignature> m_RootSignature;
            ComPtr<ID3D12PipelineState> m_PipelineState;
        };

        // Native query objects remain an implementation detail of the D3D12 adapter.
        // The public pool owns only the P1 lifecycle state; this shared allocation is
        // retained by the transaction/device until its exact submission retires.
        struct D3D12TimestampQueryState
        {
            ComPtr<ID3D12QueryHeap> Heap;
            ComPtr<ID3D12Resource> Readback;
            u64 Frequency = 0;
            u32 Count = 0;
        };

        class NVRHID3D12TimestampQueryPool final : public QueryPool
        {
        public:
            NVRHID3D12TimestampQueryPool(Scope<TimestampQueryPool> logicalPool, std::shared_ptr<D3D12TimestampQueryState> state)
                : m_LogicalPool(std::move(logicalPool)), m_State(std::move(state)) {}

            const QueryPoolDescription& GetDescription() const override { return m_LogicalPool->GetDescription(); }
            QueryResult ReadResult(u32 queryIndex) const override { return m_LogicalPool->ReadResult(queryIndex); }
            QueryResult ReadResult(u32 queryIndex, u64 generation) const override { return m_LogicalPool->ReadResult(queryIndex, generation); }
            double GetTimestampPeriodNanoseconds() const override
            {
                return m_State->Frequency == 0 ? 0.0 : 1'000'000'000.0 / static_cast<double>(m_State->Frequency);
            }
            u64 GetOwnerDeviceId() const { return m_LogicalPool->GetOwnerDeviceId(); }
            u64 GetGeneration() const { return m_LogicalPool->GetGeneration(); }
            TimestampQueryPool& GetLogicalPool() const { return *m_LogicalPool; }
            NativeQueryState GetNativeState() const { return std::static_pointer_cast<void>(m_State); }
            const std::shared_ptr<D3D12TimestampQueryState>& GetState() const { return m_State; }

        private:
            Scope<TimestampQueryPool> m_LogicalPool;
            std::shared_ptr<D3D12TimestampQueryState> m_State;
        };

        class NVRHID3D12CommandList final : public CommandList
        {
        public:
            enum class State
            {
                Initial,
                Recording,
                Closed,
                Submitted,
                Error
            };

            NVRHID3D12CommandList(QueueType queueType, ID3D12GraphicsCommandList* commandList, ID3D12Device* device, std::string debugName)
                : m_QueueType(queueType)
                , m_EffectiveQueueType(queueType)
                , m_CommandList(commandList)
                , m_Device(device)
                , m_DebugName(std::move(debugName))
                , m_ResolveQueue([](QueueType queue) { return queue; })
            {
            }

            NVRHID3D12CommandList(
                QueueType queueType,
                QueueType effectiveQueueType,
                ComPtr<ID3D12CommandAllocator> commandAllocator,
                ComPtr<ID3D12GraphicsCommandList> commandList,
                ID3D12Device* device,
                std::string debugName,
                std::function<CompletionStatus(const CompletionToken&)> queryCompletion,
                TimestampQueryRetirementQueue* timestampRetirements,
                BufferOwnershipTracker* ownershipTracker,
                TextureOwnershipTracker* textureOwnershipTracker,
                std::function<QueueType(QueueType)> resolveQueue,
                Device* ownerDevice)
                : m_QueueType(queueType)
                , m_EffectiveQueueType(effectiveQueueType)
                , m_CommandAllocator(std::move(commandAllocator))
                , m_OwnedCommandList(std::move(commandList))
                , m_CommandList(m_OwnedCommandList.Get())
                , m_Device(device)
                , m_DebugName(std::move(debugName))
                , m_QueryCompletion(std::move(queryCompletion))
                , m_TimestampRetirements(timestampRetirements)
                , m_OwnershipTracker(ownershipTracker)
                , m_TextureOwnershipTracker(textureOwnershipTracker)
                , m_ResolveQueue(std::move(resolveQueue))
                , m_OwnerDevice(ownerDevice)
            {
            }

            QueueType GetQueueType() const override
            {
                return m_QueueType;
            }

            bool Begin() override
            {
                if (!m_CommandAllocator || !m_OwnedCommandList || m_State == State::Recording)
                    return false;
                if (m_State == State::Submitted
                    && (!m_LastSubmission.IsValid() || !m_QueryCompletion
                        || m_QueryCompletion(m_LastSubmission) != CompletionStatus::Complete))
                    return false;

                HRESULT result = m_CommandAllocator->Reset();
                if (FAILED(result))
                {
                    Log::Error("Could not reset D3D12 RHI command allocator '", m_DebugName, "': ", HResultToString(result));
                    m_State = State::Error;
                    return false;
                }

                result = m_OwnedCommandList->Reset(m_CommandAllocator.Get(), nullptr);
                if (FAILED(result))
                {
                    Log::Error("Could not begin D3D12 RHI command list '", m_DebugName, "': ", HResultToString(result));
                    m_State = State::Error;
                    return false;
                }

                m_State = State::Recording;
                m_TextureStates.clear();
                m_BufferStates.clear();
                m_UsedBuffers.clear();
                m_TimestampTransactions.clear();
                m_PublishedTimestampStates.clear();
                m_OwnershipOperations.clear();
                m_TextureOwnershipOperations.clear();
                m_ActivePipeline = nullptr;
                m_VertexBufferBindingValid = false;
                m_RetainedSrvHeaps.clear();
                m_RetainedSamplerHeaps.clear();
                m_TableHeaps = {};
                m_SrvHeap.Reset();
                m_SamplerHeap.Reset();
                m_BoundTableTextures.clear();
                m_RetainedFixedTextureResources.clear();
                m_TableBindingActive = false;
                m_FixedBindingActive = false;
                m_StructuredBufferResource.Reset();
                m_RetainedStructuredBufferResources.clear();
                m_RetainedTextureWriteResources.clear();
                m_BoundStructuredBuffer = nullptr;
                m_StructuredBufferBindingActive = false;
                m_BoundColorRtv = {};
                m_BoundDepthDsv = {};
                m_DebugMarkerNames.clear();
                return true;
            }

            bool End() override
            {
                if (!m_OwnedCommandList || m_State != State::Recording
                    || !m_DebugMarkerNames.empty())
                    return false;

                for (PendingTimestampTransaction& transaction : m_TimestampTransactions)
                {
                    if (!transaction.Transaction.PrepareForSubmit())
                    {
                        m_State = State::Error;
                        return false;
                    }
                }

                const HRESULT result = m_OwnedCommandList->Close();
                if (FAILED(result))
                {
                    Log::Error("Could not close D3D12 RHI command list '", m_DebugName, "': ", HResultToString(result));
                    m_State = State::Error;
                    return false;
                }

                m_State = State::Closed;
                return true;
            }

            const Device* GetOwnerDevice() const { return m_OwnerDevice; }

            bool IsReadyToSubmit() const
            {
                return m_OwnedCommandList && m_State == State::Closed;
            }

            bool ValidateExpectedStates() const
            {
                for (const TextureState& state : m_TextureStates)
                {
                    ResourceState live = ResourceState::Unknown;
                    if (state.Expected != ResourceState::Unknown && (!m_TextureOwnershipTracker
                        || !m_TextureOwnershipTracker->QueryState(state.Resource, live) || live != state.Expected)) return false;
                }
                for (const BufferState& state : m_BufferStates)
                {
                    ResourceState live = ResourceState::Unknown;
                    if (state.Expected != ResourceState::Unknown && (!m_OwnershipTracker
                        || !m_OwnershipTracker->QueryState(state.Resource, live) || live != state.Expected)) return false;
                }
                return true;
            }

            bool MarkSubmitted(const CompletionToken& token)
            {
                if (!token.IsValid() || !IsReadyToSubmit())
                    return false;
                for (PendingTimestampTransaction& transaction : m_TimestampTransactions)
                {
                    if (!transaction.Transaction.Publish(token))
                    {
                        m_State = State::Error;
                        return false;
                    }
                    m_PublishedTimestampStates.push_back(transaction.State);
                }
                m_LastSubmission = token;
                CommitTrackedStates();
                m_State = State::Submitted;
                return true;
            }

            ID3D12CommandList* GetNativeCommandList() const
            {
                return m_CommandList;
            }

            std::vector<NativeQueryState> TakePublishedTimestampStates()
            {
                return std::move(m_PublishedTimestampStates);
            }

            ID3D12GraphicsCommandList* GetNativeGraphicsCommandList() const
            {
                return m_CommandList;
            }

            void BeginDebugMarker(std::string_view name) override
            {
                if (m_State != State::Recording || !m_CommandList)
                    return;
                m_DebugMarkerNames.emplace_back(name);
                PIXBeginEvent(m_CommandList, PIX_COLOR(60, 170, 220), "%s",
                    m_DebugMarkerNames.back().c_str());
            }

            void EndDebugMarker() override
            {
                if (m_State != State::Recording || !m_CommandList
                    || m_DebugMarkerNames.empty())
                    return;
                PIXEndEvent(m_CommandList);
                m_DebugMarkerNames.pop_back();
            }

            bool BindViewportOutputs(Texture& colorTarget, Texture* depthTarget) override
            {
                if (!m_CommandList)
                    return false;
                auto* color = dynamic_cast<NVRHID3D12Texture*>(&colorTarget);
                auto* depth = depthTarget ? dynamic_cast<NVRHID3D12Texture*>(depthTarget) : nullptr;
                if (!color || !HasTextureUsage(colorTarget.GetDescription().Usage, TextureUsage::RenderTarget)
                    || (depthTarget && (!depth
                        || !HasTextureUsage(depthTarget->GetDescription().Usage, TextureUsage::DepthStencil))))
                    return false;
                if (!TransitionTexture(colorTarget, ResourceState::RenderTarget)
                    || (depthTarget && !TransitionTexture(*depthTarget, ResourceState::DepthWrite)))
                    return false;
                const D3D12_CPU_DESCRIPTOR_HANDLE rtv = color->GetRenderTargetView();
                const D3D12_CPU_DESCRIPTOR_HANDLE dsv = depth ? depth->GetDepthStencilView() : D3D12_CPU_DESCRIPTOR_HANDLE {};
                if (!rtv.ptr || (depth && !dsv.ptr))
                    return false;
                m_CommandList->OMSetRenderTargets(1, &rtv, FALSE, depth ? &dsv : nullptr);
                m_BoundColorRtv = rtv;
                m_BoundDepthDsv = dsv;
                return true;
            }

            bool BindDepthOutput(Texture& depthTarget) override
            {
                auto* depth = dynamic_cast<NVRHID3D12Texture*>(&depthTarget);
                if (!m_CommandList || m_State != State::Recording || !depth
                    || !HasTextureUsage(depthTarget.GetDescription().Usage, TextureUsage::DepthStencil)
                    || !m_TextureOwnershipTracker || !m_TextureOwnershipTracker->CanUse(depth))
                    return false;
                if (!TransitionTexture(depthTarget, ResourceState::DepthWrite))
                    return false;
                const D3D12_CPU_DESCRIPTOR_HANDLE dsv = depth->GetDepthStencilView();
                if (!dsv.ptr)
                    return false;
                m_CommandList->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
                m_BoundColorRtv = {};
                m_BoundDepthDsv = dsv;
                return true;
            }

            bool ClearViewportOutputs(const ViewportClear& clear) override
            {
                if (!m_CommandList || (!m_BoundColorRtv.ptr && !m_BoundDepthDsv.ptr)
                    || (clear.ClearColor && !m_BoundColorRtv.ptr)
                    || (clear.ClearDepth && !m_BoundDepthDsv.ptr))
                    return false;
                if (clear.ClearColor)
                    m_CommandList->ClearRenderTargetView(m_BoundColorRtv, clear.Color, 0, nullptr);
                if (clear.ClearDepth)
                    m_CommandList->ClearDepthStencilView(m_BoundDepthDsv, D3D12_CLEAR_FLAG_DEPTH, clear.Depth, clear.Stencil, 0, nullptr);
                return true;
            }

            bool TransitionTexture(Texture& texture, ResourceState destinationState) override
            {
                auto* nativeTexture = dynamic_cast<NVRHID3D12Texture*>(&texture);
                if ((m_OwnedCommandList && m_State != State::Recording) || !m_CommandList || !nativeTexture || !nativeTexture->GetResource()
                    || destinationState == ResourceState::Unknown
                    || (m_TextureOwnershipTracker && !m_AllowPendingTexture && !m_TextureOwnershipTracker->CanUse(&texture)))
                    return false;
                const D3D12_RESOURCE_STATES destination = ConvertResourceState(destinationState);
                const D3D12_RESOURCE_STATES source = GetTextureState(*nativeTexture);
                if (source != destination)
                {
                    D3D12_RESOURCE_BARRIER barrier {};
                    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    barrier.Transition.pResource = nativeTexture->GetResource();
                    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    barrier.Transition.StateBefore = source;
                    barrier.Transition.StateAfter = destination;
                    m_CommandList->ResourceBarrier(1, &barrier);
                    if (m_OwnedCommandList)
                        StageTextureState(*nativeTexture, destination, destinationState);
                    else
                    {
                        nativeTexture->SetCurrentState(destination);
                        nativeTexture->SetTrackedState(destinationState);
                    }
                }
                return true;
            }
            bool TransitionTexture(Texture& texture, ResourceState expectedBefore, ResourceState destinationState) override
            {
                auto* nativeTexture = dynamic_cast<NVRHID3D12Texture*>(&texture);
                if ((m_OwnedCommandList && m_State != State::Recording) || !m_CommandList || !nativeTexture || !nativeTexture->GetResource()
                    || expectedBefore == ResourceState::Unknown || destinationState == ResourceState::Unknown
                    || (m_TextureOwnershipTracker && !m_AllowPendingTexture && !m_TextureOwnershipTracker->CanUse(&texture))) return false;
                const D3D12_RESOURCE_STATES source = ConvertResourceState(expectedBefore);
                const D3D12_RESOURCE_STATES destination = ConvertResourceState(destinationState);
                if (source != destination)
                {
                    D3D12_RESOURCE_BARRIER barrier {};
                    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    barrier.Transition.pResource = nativeTexture->GetResource();
                    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    barrier.Transition.StateBefore = source;
                    barrier.Transition.StateAfter = destination;
                    m_CommandList->ResourceBarrier(1, &barrier);
                }
                if (m_OwnedCommandList) StageTextureState(*nativeTexture, destination, destinationState, expectedBefore);
                else { nativeTexture->SetCurrentState(destination); nativeTexture->SetTrackedState(destinationState); }
                return true;
            }

            bool WriteTexture(Texture& texture, const TextureWrite& write) override
            {
                auto* nativeTexture = dynamic_cast<NVRHID3D12Texture*>(&texture);
                if (!m_OwnedCommandList || m_State != State::Recording || m_EffectiveQueueType != QueueType::Graphics
                    || !m_Device || !nativeTexture || !nativeTexture->GetResource()
                    || (m_TextureOwnershipTracker && !m_AllowPendingTexture && !m_TextureOwnershipTracker->CanUse(&texture)))
                    return false;
                const ResourceState currentState = GetTextureState(*nativeTexture) == D3D12_RESOURCE_STATE_COPY_DEST
                    ? ResourceState::CopyDest : ResourceState::Unknown;
                TextureWritePlan plan;
                if (ValidateTextureWrite(texture.GetDescription(), currentState, write, &plan) != TextureWriteStatus::Valid)
                    return false;

                // Footprint of the region alone: the private upload buffer holds
                // exactly the written rows at the 256-byte row pitch D3D12 needs.
                D3D12_RESOURCE_DESC regionDescription = nativeTexture->GetResource()->GetDesc();
                if (regionDescription.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D)
                    return false;
                regionDescription.Alignment = 0;
                regionDescription.Width = write.Extent.Width;
                regionDescription.Height = write.Extent.Height;
                regionDescription.DepthOrArraySize = 1;
                regionDescription.MipLevels = 1;
                regionDescription.Flags = D3D12_RESOURCE_FLAG_NONE;
                D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint {};
                UINT rowCount = 0;
                UINT64 rowBytes = 0;
                UINT64 totalBytes = 0;
                m_Device->GetCopyableFootprints(&regionDescription, 0, 1, 0, &footprint, &rowCount, &rowBytes, &totalBytes);
                if (rowCount != write.Extent.Height || rowBytes != static_cast<UINT64>(write.Extent.Width) * 4u || totalBytes == 0)
                    return false;

                D3D12_HEAP_PROPERTIES heapProperties {};
                heapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;
                heapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
                heapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
                heapProperties.CreationNodeMask = 1;
                heapProperties.VisibleNodeMask = 1;
                D3D12_RESOURCE_DESC bufferDescription {};
                bufferDescription.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                bufferDescription.Width = totalBytes;
                bufferDescription.Height = 1;
                bufferDescription.DepthOrArraySize = 1;
                bufferDescription.MipLevels = 1;
                bufferDescription.Format = DXGI_FORMAT_UNKNOWN;
                bufferDescription.SampleDesc.Count = 1;
                bufferDescription.SampleDesc.Quality = 0;
                bufferDescription.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                bufferDescription.Flags = D3D12_RESOURCE_FLAG_NONE;
                ComPtr<ID3D12Resource> staging;
                if (FAILED(m_Device->CreateCommittedResource(&heapProperties, D3D12_HEAP_FLAG_NONE, &bufferDescription,
                        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&staging))))
                    return false;
                void* mapped = nullptr;
                const D3D12_RANGE emptyReadRange { 0, 0 };
                if (FAILED(staging->Map(0, &emptyReadRange, &mapped)) || !mapped)
                    return false;
                const u8* source = static_cast<const u8*>(write.Data);
                for (UINT row = 0; row < rowCount; ++row)
                    std::memcpy(static_cast<u8*>(mapped) + static_cast<size_t>(row) * footprint.Footprint.RowPitch,
                        source + static_cast<size_t>(row) * static_cast<size_t>(plan.RowPitchBytes), static_cast<size_t>(rowBytes));
                staging->Unmap(0, nullptr);

                D3D12_TEXTURE_COPY_LOCATION sourceLocation {};
                sourceLocation.pResource = staging.Get();
                sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                sourceLocation.PlacedFootprint = footprint;
                D3D12_TEXTURE_COPY_LOCATION destinationLocation {};
                destinationLocation.pResource = nativeTexture->GetResource();
                destinationLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                destinationLocation.SubresourceIndex = write.MipLevel + write.ArrayLayer * texture.GetDescription().MipLevels;
                m_CommandList->CopyTextureRegion(&destinationLocation, write.X, write.Y, 0, &sourceLocation, nullptr);
                // Held by the list until Begin() after the submission completes.
                m_RetainedTextureWriteResources.push_back(std::move(staging));
                if (!HasStagedTextureState(*nativeTexture))
                    StageTextureState(*nativeTexture, D3D12_RESOURCE_STATE_COPY_DEST, ResourceState::CopyDest, ResourceState::CopyDest);
                return true;
            }

            bool ReleaseTextureOwnership(const TextureOwnershipRelease& release) override
            {
                if (m_State != State::Recording || !m_TextureOwnershipTracker
                    || !release.Resource) return false;
                if (std::any_of(m_TextureOwnershipOperations.begin(), m_TextureOwnershipOperations.end(), [&](const auto& item) { return item.Resource == release.Resource; })) return false;
                RecordedTextureOwnershipOperation operation;
                ResourceState baseline = ResourceState::Unknown;
                if (!m_TextureOwnershipTracker->QueryState(release.Resource, baseline)) return false;
                if (!m_TextureOwnershipTracker->RecordRelease(release, m_EffectiveQueueType, m_ResolveQueue(release.SourceQueue),
                    m_ResolveQueue(release.DestinationQueue), baseline, operation)
                    || GetNVRHID3D12TextureOwnershipBarrier(operation.Type) != NVRHID3D12TextureOwnershipBarrier::None) return false;
                // A Copy list cannot transition from a graphics-only state;
                // move to the destination portable state on the source list
                // before publishing the accepted release.
                if (!TransitionTexture(*release.Resource, release.After)) return false;
                m_TextureOwnershipOperations.push_back(operation); return true;
            }
            bool AcquireTextureOwnership(const TextureOwnershipAcquire& acquire) override
            {
                if (m_State != State::Recording || !m_TextureOwnershipTracker
                    || !acquire.Resource
                    || std::find(m_UsedTextures.begin(), m_UsedTextures.end(), acquire.Resource) != m_UsedTextures.end()) return false;
                if (std::any_of(m_TextureOwnershipOperations.begin(), m_TextureOwnershipOperations.end(), [&](const auto& item) { return item.Resource == acquire.Resource; })) return false;
                RecordedTextureOwnershipOperation operation;
                if (!m_TextureOwnershipTracker->RecordAcquire(acquire, m_EffectiveQueueType, m_ResolveQueue(acquire.SourceQueue),
                    m_ResolveQueue(acquire.DestinationQueue), operation)
                    || GetNVRHID3D12TextureOwnershipBarrier(operation.Type) != NVRHID3D12TextureOwnershipBarrier::PortableStateTransition) return false;
                m_AllowPendingTexture = true;
                const bool transitioned = TransitionTexture(*acquire.Resource, acquire.After);
                m_AllowPendingTexture = false;
                if (!transitioned) return false;
                m_TextureOwnershipOperations.push_back(operation); return true;
            }

            bool TransitionBuffer(Buffer& buffer, ResourceState destinationState) override
            {
                return TransitionBufferInternal(buffer, destinationState, false);
            }

            bool ReleaseBufferOwnership(const BufferOwnershipRelease& release) override
            {
                if (m_State != State::Recording || !m_OwnershipTracker
                    || !release.Resource)
                    return false;
                if (std::any_of(m_OwnershipOperations.begin(), m_OwnershipOperations.end(), [&](const auto& item) { return item.Resource == release.Resource; })) return false;
                RecordedBufferOwnershipOperation operation;
                ResourceState baseline = ResourceState::Unknown;
                if (!m_OwnershipTracker->QueryState(release.Resource, baseline)) return false;
                if (!m_OwnershipTracker->RecordRelease(release, m_EffectiveQueueType, m_ResolveQueue(release.SourceQueue),
                    m_ResolveQueue(release.DestinationQueue), baseline, operation)
                    || GetNVRHID3D12BufferOwnershipBarrier(operation.Type) != NVRHID3D12BufferOwnershipBarrier::None)
                    return false;
                if (!TransitionBufferInternal(*release.Resource, release.After, false)) return false;
                m_OwnershipOperations.push_back(operation);
                return true;
            }
            bool TransitionBuffer(Buffer& buffer, ResourceState expectedBefore, ResourceState destinationState) override
            {
                auto* nativeBuffer = dynamic_cast<NVRHID3D12Buffer*>(&buffer);
                if (m_State != State::Recording || !nativeBuffer || !nativeBuffer->GetResource()
                    || expectedBefore == ResourceState::Unknown || !IsBufferStateCompatible(buffer.GetDescription().Usage, buffer.GetDescription().CpuAccess, destinationState)
                    || (m_OwnershipTracker && !m_OwnershipTracker->CanUse(&buffer))) return false;
                const D3D12_RESOURCE_STATES source = ConvertResourceState(expectedBefore);
                const D3D12_RESOURCE_STATES destination = ConvertResourceState(destinationState);
                if (source != destination)
                {
                    D3D12_RESOURCE_BARRIER barrier {};
                    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    barrier.Transition.pResource = nativeBuffer->GetResource();
                    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    barrier.Transition.StateBefore = source;
                    barrier.Transition.StateAfter = destination;
                    m_CommandList->ResourceBarrier(1, &barrier);
                }
                StageBufferState(*nativeBuffer, destination, destinationState, expectedBefore);
                return true;
            }

            bool AcquireBufferOwnership(const BufferOwnershipAcquire& acquire) override
            {
                if (m_State != State::Recording || !m_OwnershipTracker
                    || !acquire.Resource
                    || std::find(m_UsedBuffers.begin(), m_UsedBuffers.end(), acquire.Resource) != m_UsedBuffers.end())
                    return false;
                if (std::any_of(m_OwnershipOperations.begin(), m_OwnershipOperations.end(), [&](const auto& item) { return item.Resource == acquire.Resource; })) return false;
                RecordedBufferOwnershipOperation operation;
                const QueueType effectiveSource = m_ResolveQueue(acquire.SourceQueue);
                if (!m_OwnershipTracker->RecordAcquire(acquire, m_EffectiveQueueType, effectiveSource,
                    m_ResolveQueue(acquire.DestinationQueue), operation)
                    || GetNVRHID3D12BufferOwnershipBarrier(operation.Type) != NVRHID3D12BufferOwnershipBarrier::PortableStateTransition
                    || !TransitionBufferInternal(*acquire.Resource, acquire.After, true))
                    return false;
                m_OwnershipOperations.push_back(operation);
                return true;
            }

            const std::vector<RecordedBufferOwnershipOperation>& GetOwnershipOperations() const { return m_OwnershipOperations; }
            const std::vector<RecordedTextureOwnershipOperation>& GetTextureOwnershipOperations() const { return m_TextureOwnershipOperations; }

        private:
            bool TransitionBufferInternal(Buffer& buffer, ResourceState destinationState, bool allowPending)
            {
                auto* nativeBuffer = dynamic_cast<NVRHID3D12Buffer*>(&buffer);
                if (m_State != State::Recording || !m_CommandList || !nativeBuffer || !nativeBuffer->GetResource())
                    return false;
                if (!m_OwnershipTracker || (!allowPending && !m_OwnershipTracker->CanUse(&buffer)))
                    return false;
                if (!IsBufferStateCompatible(buffer.GetDescription().Usage, buffer.GetDescription().CpuAccess, destinationState))
                    return false;
                m_UsedBuffers.push_back(&buffer);

                D3D12_RESOURCE_STATES destination = D3D12_RESOURCE_STATE_COMMON;
                if (destinationState == ResourceState::ShaderResource)
                {
                    const BufferUsage usage = buffer.GetDescription().Usage;
                    destination = HasBufferUsage(usage, BufferUsage::Vertex)
                            || HasBufferUsage(usage, BufferUsage::Index)
                            || HasBufferUsage(usage, BufferUsage::Constant)
                        ? D3D12_RESOURCE_STATE_GENERIC_READ
                        : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                }
                else
                {
                    destination = ConvertResourceState(destinationState);
                }

                const D3D12_RESOURCE_STATES source = GetBufferState(*nativeBuffer);
                if (source == destination)
                    return true;

                D3D12_RESOURCE_BARRIER barrier {};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                barrier.Transition.pResource = nativeBuffer->GetResource();
                barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                barrier.Transition.StateBefore = source;
                barrier.Transition.StateAfter = destination;
                m_CommandList->ResourceBarrier(1, &barrier);
                StageBufferState(*nativeBuffer, destination, destinationState);
                return true;
            }

        public:

            void SetGraphicsPipeline(Pipeline& pipeline) override
            {
                if (!m_CommandList)
                    return;

                // A bind is scoped to one successfully selected pipeline. Clear
                // it before validation so even a rejected pipeline change cannot
                // leave an earlier root SRV eligible for a later draw.
                m_StructuredBufferResource.Reset();
                m_BoundStructuredBuffer = nullptr;
                m_StructuredBufferBindingActive = false;

                auto* nativePipeline = dynamic_cast<NVRHID3D12Pipeline*>(&pipeline);
                if (!nativePipeline || !nativePipeline->GetRootSignature() || !nativePipeline->GetPipelineState())
                {
                    Log::Error("D3D12 RHI command list could not bind graphics pipeline: ", m_DebugName);
                    return;
                }

                m_CommandList->SetGraphicsRootSignature(nativePipeline->GetRootSignature());
                m_CommandList->SetPipelineState(nativePipeline->GetPipelineState());
                m_CommandList->IASetPrimitiveTopology(ConvertPrimitiveTopology(pipeline.GetDescription().Topology));
                m_ActivePipeline = nativePipeline;
                m_VertexBufferBindingValid = pipeline.GetDescription().VertexInputs.empty();
                m_SrvHeap.Reset();
                m_SamplerHeap.Reset();
                m_TableBindingActive = false;
                m_FixedBindingActive = false;
            }

            void SetGraphicsConstantBuffer(u32 rootParameterIndex, Buffer& buffer) override
            {
                if (!m_CommandList)
                    return;

                ID3D12Resource* resource = GetD3D12Resource(buffer);
                if (!resource)
                    return;

                m_CommandList->SetGraphicsRootConstantBufferView(rootParameterIndex, resource->GetGPUVirtualAddress());
            }

            bool BindGraphicsSampledTextureTable(TextureBindingTable& table) override
            {
                if (m_State != State::Recording || !m_CommandList || !m_Device || !m_OwnerDevice || !m_ActivePipeline
                    || !m_ActivePipeline->GetDescription().SampledTextureTable
                    || !IsValidSampledTextureTablePipeline(m_ActivePipeline->GetDescription())
                    || m_ActivePipeline->GetDescription().SampledTextureTable->Capacity != table.GetCapacity()
                    || !table.IsOwnedBy(*m_OwnerDevice))
                    return false;

                // One command list binds the same table many times; its descriptors are written once.
                if (m_TableHeaps.Srv && m_TableHeaps.Identity == table.GetIdentity()
                    && m_TableHeaps.Revision == table.GetRevision()
                    && m_TableHeaps.FixedDescriptorsUsed + (m_ActivePipeline->GetDescription().FixedSampledTexture
                        ? m_ActivePipeline->GetDescription().FixedSampledTexture->TextureCount : 0u) <= kFixedDescriptorsPerTableHeap)
                {
                    BindTableHeaps();
                    return true;
                }

                const u32 capacity = table.GetCapacity();
                const u32 srvDescriptorCount = capacity + kFixedDescriptorsPerTableHeap;
                D3D12_DESCRIPTOR_HEAP_DESC srvHeapDescription {};
                srvHeapDescription.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
                srvHeapDescription.NumDescriptors = srvDescriptorCount;
                srvHeapDescription.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                D3D12_DESCRIPTOR_HEAP_DESC samplerHeapDescription = srvHeapDescription;
                samplerHeapDescription.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
                samplerHeapDescription.NumDescriptors = capacity;
                ComPtr<ID3D12DescriptorHeap> srvHeap;
                ComPtr<ID3D12DescriptorHeap> samplerHeap;
                if (FAILED(m_Device->CreateDescriptorHeap(&srvHeapDescription, IID_PPV_ARGS(&srvHeap)))
                    || FAILED(m_Device->CreateDescriptorHeap(&samplerHeapDescription, IID_PPV_ARGS(&samplerHeap))))
                    return false;

                const UINT srvIncrement = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                const UINT samplerIncrement = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                D3D12_CPU_DESCRIPTOR_HANDLE srv = srvHeap->GetCPUDescriptorHandleForHeapStart();
                D3D12_CPU_DESCRIPTOR_HANDLE sampler = samplerHeap->GetCPUDescriptorHandleForHeapStart();
                std::vector<Ref<Texture>> retained;
                retained.reserve(capacity);
                for (u32 index = 0; index < capacity; ++index)
                {
                    const TextureBindingView view = table.ResolvePublishedSlot(index);
                    auto* texture = dynamic_cast<NVRHID3D12Texture*>(view.TextureResource.get());
                    if (!texture || !texture->GetResource() || !m_TextureOwnershipTracker
                        || !m_TextureOwnershipTracker->CanUse(texture)
                        || texture->GetTrackedState() != ResourceState::ShaderResource)
                        return false;
                    const TextureDescription& description = texture->GetDescription();
                    const DXGI_FORMAT format = TextureShaderResourceFormat(description.TextureFormat);
                    if (format == DXGI_FORMAT_UNKNOWN || description.ArrayLayers != 1 || description.SampleCount != 1)
                        return false;
                    D3D12_SHADER_RESOURCE_VIEW_DESC srvDescription {};
                    srvDescription.Format = format;
                    srvDescription.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                    srvDescription.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    srvDescription.Texture2D.MipLevels = description.MipLevels;
                    m_Device->CreateShaderResourceView(texture->GetResource(), &srvDescription, srv);

                    D3D12_SAMPLER_DESC samplerDescription {};
                    const bool point = view.Sampler == TextureSampler::PointClamp || view.Sampler == TextureSampler::PointWrap;
                    const bool wrap = view.Sampler == TextureSampler::LinearWrap || view.Sampler == TextureSampler::PointWrap;
                    samplerDescription.Filter = point ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
                    samplerDescription.AddressU = samplerDescription.AddressV = samplerDescription.AddressW = wrap ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                    samplerDescription.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
                    samplerDescription.MaxLOD = D3D12_FLOAT32_MAX;
                    samplerDescription.MaxAnisotropy = 1;
                    m_Device->CreateSampler(&samplerDescription, sampler);
                    retained.push_back(view.TextureResource);
                    srv.ptr += srvIncrement;
                    sampler.ptr += samplerIncrement;
                }

                m_RetainedSrvHeaps.push_back(srvHeap);
                m_RetainedSamplerHeaps.push_back(samplerHeap);
                m_BoundTableTextures.insert(m_BoundTableTextures.end(),
                    std::make_move_iterator(retained.begin()), std::make_move_iterator(retained.end()));
                m_TableHeaps = { std::move(srvHeap), std::move(samplerHeap), table.GetIdentity(), table.GetRevision(), 0 };
                BindTableHeaps();
                return true;
            }

            void BindTableHeaps()
            {
                m_SrvHeap = m_TableHeaps.Srv;
                m_SamplerHeap = m_TableHeaps.Sampler;
                ID3D12DescriptorHeap* heaps[] { m_SrvHeap.Get(), m_SamplerHeap.Get() };
                m_CommandList->SetDescriptorHeaps(2, heaps);
                m_CommandList->SetGraphicsRootDescriptorTable(m_ActivePipeline->GetTextureTableRootParameterIndex(), m_SrvHeap->GetGPUDescriptorHandleForHeapStart());
                m_CommandList->SetGraphicsRootDescriptorTable(m_ActivePipeline->GetSamplerTableRootParameterIndex(), m_SamplerHeap->GetGPUDescriptorHandleForHeapStart());
                m_TableBindingActive = true;
                m_FixedBindingActive = false;
            }

            bool BindGraphicsSampledTextures(std::span<Texture* const> textures) override
            {
                if (m_State != State::Recording || !m_CommandList || !m_Device || !m_ActivePipeline
                    || !m_ActivePipeline->GetDescription().FixedSampledTexture
                    || !IsValidFixedSampledTexturePipeline(m_ActivePipeline->GetDescription())
                    || textures.size() != m_ActivePipeline->GetDescription().FixedSampledTexture->TextureCount
                    || !m_TextureOwnershipTracker)
                    return false;
                for (Texture* texture : textures)
                {
                    auto* native = dynamic_cast<NVRHID3D12Texture*>(texture);
                    if (!native || !native->GetResource() || !m_TextureOwnershipTracker->CanUse(native)
                        || GetTextureState(*native) != ConvertResourceState(ResourceState::ShaderResource)
                        || !HasTextureUsage(texture->GetDescription().Usage, TextureUsage::ShaderResource)
                        || texture->GetDescription().ArrayLayers != 1
                        || TextureShaderResourceFormat(texture->GetDescription().TextureFormat) == DXGI_FORMAT_UNKNOWN
                        || (texture->GetDescription().SampleCount > 1)
                            != m_ActivePipeline->GetDescription().FixedSampledTexture->Multisampled)
                        return false;
                }
                const bool combined = m_ActivePipeline->GetDescription().SampledTextureTable.has_value();
                if (combined && (!m_TableBindingActive || !m_SrvHeap || !m_SamplerHeap
                    || m_TableHeaps.FixedDescriptorsUsed + textures.size() > kFixedDescriptorsPerTableHeap))
                    return false;
                if (!combined)
                {
                    D3D12_DESCRIPTOR_HEAP_DESC srvHeapDescription {};
                    srvHeapDescription.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
                    srvHeapDescription.NumDescriptors = static_cast<UINT>(textures.size());
                    srvHeapDescription.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                    ComPtr<ID3D12DescriptorHeap> srvHeap;
                    if (FAILED(m_Device->CreateDescriptorHeap(&srvHeapDescription, IID_PPV_ARGS(&srvHeap))))
                        return false;
                    m_FixedSrvHeap = std::move(srvHeap);
                    m_RetainedSrvHeaps.push_back(m_FixedSrvHeap);
                }

                const UINT srvIncrement = m_Device->GetDescriptorHandleIncrementSize(
                    D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                const u32 descriptorOffset = combined
                    // Earlier draws of this list still read the descriptors before these.
                    ? m_ActivePipeline->GetDescription().SampledTextureTable->Capacity + m_TableHeaps.FixedDescriptorsUsed : 0u;
                if (combined)
                    m_TableHeaps.FixedDescriptorsUsed += static_cast<u32>(textures.size());
                D3D12_CPU_DESCRIPTOR_HANDLE srvCpu = combined
                    ? m_SrvHeap->GetCPUDescriptorHandleForHeapStart()
                    : m_FixedSrvHeap->GetCPUDescriptorHandleForHeapStart();
                srvCpu.ptr += static_cast<SIZE_T>(descriptorOffset) * srvIncrement;
                for (Texture* texture : textures)
                {
                    ID3D12Resource* resource = static_cast<NVRHID3D12Texture*>(texture)->GetResource();
                    D3D12_SHADER_RESOURCE_VIEW_DESC srvDescription {};
                    srvDescription.Format = TextureShaderResourceFormat(texture->GetDescription().TextureFormat);
                    const bool multisampled = texture->GetDescription().SampleCount > 1;
                    srvDescription.ViewDimension = multisampled
                        ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
                    srvDescription.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    if (!multisampled)
                        srvDescription.Texture2D.MipLevels = texture->GetDescription().MipLevels;
                    m_Device->CreateShaderResourceView(resource, &srvDescription, srvCpu);
                    srvCpu.ptr += srvIncrement;
                    m_RetainedFixedTextureResources.push_back(resource);
                }

                ID3D12DescriptorHeap* heaps[] { combined ? m_SrvHeap.Get() : m_FixedSrvHeap.Get() };
                if (!combined)
                    m_CommandList->SetDescriptorHeaps(1, heaps);
                D3D12_GPU_DESCRIPTOR_HANDLE srvGpu = heaps[0]->GetGPUDescriptorHandleForHeapStart();
                srvGpu.ptr += static_cast<UINT64>(descriptorOffset) * srvIncrement;
                m_CommandList->SetGraphicsRootDescriptorTable(m_ActivePipeline->GetFixedTextureRootParameterIndex(),
                    srvGpu);
                m_FixedBindingActive = true;
                return true;
            }

            bool BindGraphicsReadOnlyStructuredBuffer(Buffer& buffer) override
            {
                // Invalidate first so valid->invalid cannot draw through the
                // previous root SRV. Retained resources keep earlier draws live.
                m_StructuredBufferResource.Reset();
                m_BoundStructuredBuffer = nullptr;
                m_StructuredBufferBindingActive = false;
                auto* native = dynamic_cast<NVRHID3D12Buffer*>(&buffer);
                if (m_State != State::Recording || !m_CommandList || !m_OwnerDevice
                    || !m_ActivePipeline || !native || !native->GetResource()
                    || !m_ActivePipeline->GetDescription().FixedReadOnlyStructuredBuffer
                    || !IsValidFixedReadOnlyStructuredBufferPipeline(
                        m_ActivePipeline->GetDescription())
                    || !m_OwnerDevice->OwnsResource(&buffer) || !m_OwnershipTracker
                    || !m_OwnershipTracker->CanUse(&buffer)
                    || GetBufferState(*native) != ConvertResourceState(ResourceState::ShaderResource)
                    || !IsFixedReadOnlyStructuredBufferDescription(buffer.GetDescription()))
                    return false;

                m_CommandList->SetGraphicsRootShaderResourceView(
                    m_ActivePipeline->GetFixedStructuredBufferRootParameterIndex(),
                    native->GetResource()->GetGPUVirtualAddress());
                m_StructuredBufferResource = native->GetResource();
                if (std::none_of(m_RetainedStructuredBufferResources.begin(),
                        m_RetainedStructuredBufferResources.end(), [&](const auto& retained)
                        {
                            return retained.Get() == native->GetResource();
                        }))
                    m_RetainedStructuredBufferResources.push_back(native->GetResource());
                m_BoundStructuredBuffer = native;
                m_StructuredBufferBindingActive = true;
                if (std::find(m_UsedBuffers.begin(), m_UsedBuffers.end(), &buffer) == m_UsedBuffers.end())
                    m_UsedBuffers.push_back(&buffer);
                return true;
            }

            void SetViewport(const Viewport& viewport) override
            {
                if (!m_CommandList)
                    return;

                D3D12_VIEWPORT d3dViewport {};
                d3dViewport.TopLeftX = viewport.X;
                d3dViewport.TopLeftY = viewport.Y;
                d3dViewport.Width = viewport.Width;
                d3dViewport.Height = viewport.Height;
                d3dViewport.MinDepth = viewport.MinDepth;
                d3dViewport.MaxDepth = viewport.MaxDepth;
                m_CommandList->RSSetViewports(1, &d3dViewport);
            }

            void SetScissorRect(const ScissorRect& rect) override
            {
                if (!m_CommandList)
                    return;

                D3D12_RECT d3dRect {};
                d3dRect.left = static_cast<LONG>(rect.Left);
                d3dRect.top = static_cast<LONG>(rect.Top);
                d3dRect.right = static_cast<LONG>(rect.Right);
                d3dRect.bottom = static_cast<LONG>(rect.Bottom);
                m_CommandList->RSSetScissorRects(1, &d3dRect);
            }

            void SetVertexBuffer(u32 slot, Buffer& buffer) override
            {
                if (!m_CommandList)
                    return;

                ID3D12Resource* resource = GetD3D12Resource(buffer);
                if (!resource || !m_ActivePipeline
                    || !IsVertexBufferStrideCompatible(m_ActivePipeline->GetDescription(),
                        slot, buffer.GetDescription().StrideBytes))
                {
                    m_VertexBufferBindingValid = false;
                    return;
                }

                const BufferDescription& description = buffer.GetDescription();
                D3D12_VERTEX_BUFFER_VIEW view {};
                view.BufferLocation = resource->GetGPUVirtualAddress();
                view.SizeInBytes = static_cast<UINT>(description.SizeBytes);
                view.StrideInBytes = description.StrideBytes;
                m_CommandList->IASetVertexBuffers(slot, 1, &view);
                m_VertexBufferBindingValid = true;
            }

            void SetIndexBuffer(Buffer& buffer, IndexFormat format) override
            {
                if (!m_CommandList)
                    return;

                ID3D12Resource* resource = GetD3D12Resource(buffer);
                if (!resource)
                    return;

                const BufferDescription& description = buffer.GetDescription();
                D3D12_INDEX_BUFFER_VIEW view {};
                view.BufferLocation = resource->GetGPUVirtualAddress();
                view.SizeInBytes = static_cast<UINT>(description.SizeBytes);
                view.Format = ConvertIndexFormat(format);
                m_CommandList->IASetIndexBuffer(&view);
            }

            bool CopyBuffer(Buffer& destination, u64 destinationOffset, Buffer& source, u64 sourceOffset, u64 sizeBytes) override
            {
                if (!m_CommandList || m_State != State::Recording || sizeBytes == 0)
                    return false;
                if (!m_OwnershipTracker || !m_OwnershipTracker->CanUse(&destination) || !m_OwnershipTracker->CanUse(&source))
                    return false;

                auto* nativeDestination = dynamic_cast<NVRHID3D12Buffer*>(&destination);
                auto* nativeSource = dynamic_cast<NVRHID3D12Buffer*>(&source);
                if (!nativeDestination || !nativeSource || !HasBufferUsage(destination.GetDescription().Usage, BufferUsage::CopyDest))
                {
                    Log::Error("D3D12 RHI buffer copy requires D3D12 buffers and CopyDest destination usage: ", m_DebugName);
                    return false;
                }

                const BufferDescription& destinationDescription = destination.GetDescription();
                const BufferDescription& sourceDescription = source.GetDescription();
                if (destinationOffset > destinationDescription.SizeBytes
                    || sourceOffset > sourceDescription.SizeBytes
                    || sizeBytes > destinationDescription.SizeBytes - destinationOffset
                    || sizeBytes > sourceDescription.SizeBytes - sourceOffset)
                {
                    Log::Error("D3D12 RHI buffer copy range is outside the source or destination buffer: ", m_DebugName);
                    return false;
                }

                ID3D12Resource* destinationResource = nativeDestination->GetResource();
                ID3D12Resource* sourceResource = nativeSource->GetResource();
                if (!destinationResource || !sourceResource)
                    return false;

                // Barrier StateBefore must be the state this list has already
                // staged (for example by an earlier TransitionBuffer), not the
                // committed wrapper state, and every temporary transition is
                // restored so the staged state stays true after the copy.
                if (nativeDestination == nativeSource)
                {
                    Log::Error("D3D12 RHI buffer copy source and destination must be distinct buffers: ", m_DebugName);
                    return false;
                }
                const D3D12_RESOURCE_STATES previousState = GetBufferState(*nativeDestination);
                const D3D12_RESOURCE_STATES previousSourceState = GetBufferState(*nativeSource);
                // A resource whose state already includes COPY_SOURCE (an upload
                // heap buffer is GENERIC_READ) needs no and admits no transition.
                const bool sourceNeedsTransition = (previousSourceState & D3D12_RESOURCE_STATE_COPY_SOURCE) == 0;
                const auto transition = [&](ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
                {
                    D3D12_RESOURCE_BARRIER barrier {};
                    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    barrier.Transition.pResource = resource;
                    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    barrier.Transition.StateBefore = before;
                    barrier.Transition.StateAfter = after;
                    m_CommandList->ResourceBarrier(1, &barrier);
                };
                if (previousState != D3D12_RESOURCE_STATE_COPY_DEST)
                    transition(destinationResource, previousState, D3D12_RESOURCE_STATE_COPY_DEST);
                if (sourceNeedsTransition)
                    transition(sourceResource, previousSourceState, D3D12_RESOURCE_STATE_COPY_SOURCE);

                m_CommandList->CopyBufferRegion(
                    destinationResource,
                    destinationOffset,
                    sourceResource,
                    sourceOffset,
                    sizeBytes);
                m_UsedBuffers.push_back(&destination);
                m_UsedBuffers.push_back(&source);

                if (previousState != D3D12_RESOURCE_STATE_COPY_DEST)
                    transition(destinationResource, D3D12_RESOURCE_STATE_COPY_DEST, previousState);
                if (sourceNeedsTransition)
                    transition(sourceResource, D3D12_RESOURCE_STATE_COPY_SOURCE, previousSourceState);

                return true;
            }

            bool Dispatch(const ComputeDispatch& dispatch) override
            {
                auto* pipeline = dynamic_cast<NVRHID3D12Pipeline*>(dispatch.ComputePipeline);
                if (!m_CommandList || !m_Device || m_State != State::Recording || !pipeline || !IsValidComputeDispatch(dispatch)
                    || !m_OwnershipTracker || !m_TextureOwnershipTracker)
                    return false;
                std::vector<ComPtr<ID3D12Resource>> resources;
                const auto addTexture = [&](Texture* texture, D3D12_RESOURCE_STATES state)
                {
                    auto* native = dynamic_cast<NVRHID3D12Texture*>(texture);
                    if (!native || !native->GetResource() || !m_TextureOwnershipTracker->CanUse(native) || GetTextureState(*native) != state)
                        return false;
                    resources.emplace_back(native->GetResource());
                    return true;
                };
                const auto findBuffer = [&](Buffer* buffer) -> NVRHID3D12Buffer*
                {
                    auto* native = dynamic_cast<NVRHID3D12Buffer*>(buffer);
                    return native && native->GetResource() && m_OwnershipTracker->CanUse(native)
                        && GetBufferState(*native) == D3D12_RESOURCE_STATE_UNORDERED_ACCESS ? native : nullptr;
                };
                for (Texture* texture : dispatch.SampledTextures)
                    if (!addTexture(texture, ConvertResourceState(ResourceState::ShaderResource)))
                        return false;
                for (const ComputeStorageBinding& binding : dispatch.Storage)
                {
                    if (binding.StorageTexture)
                    {
                        if (!addTexture(binding.StorageTexture, D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                            return false;
                        continue;
                    }
                    NVRHID3D12Buffer* native = findBuffer(binding.StorageBuffer);
                    if (!native)
                        return false;
                    resources.emplace_back(native->GetResource());
                }
                NVRHID3D12Buffer* indirect = dispatch.IndirectArguments ? findBuffer(dispatch.IndirectArguments) : nullptr;
                if (dispatch.IndirectArguments && !indirect)
                    return false;

                auto& descriptors = pipeline->GetComputeDescriptors();
                if (!descriptors.Heap || descriptors.Resources != resources)
                {
                    D3D12_DESCRIPTOR_HEAP_DESC heapDescription {};
                    heapDescription.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
                    heapDescription.NumDescriptors = static_cast<UINT>(resources.size());
                    heapDescription.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                    ComPtr<ID3D12DescriptorHeap> heap;
                    if (FAILED(m_Device->CreateDescriptorHeap(&heapDescription, IID_PPV_ARGS(&heap))))
                        return false;
                    const UINT increment = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                    D3D12_CPU_DESCRIPTOR_HANDLE handle = heap->GetCPUDescriptorHandleForHeapStart();
                    for (Texture* texture : dispatch.SampledTextures)
                    {
                        D3D12_SHADER_RESOURCE_VIEW_DESC view {};
                        view.Format = TextureShaderResourceFormat(texture->GetDescription().TextureFormat);
                        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                        if (texture->GetDescription().SampleCount > 1)
                            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
                        else
                        {
                            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                            view.Texture2D.MipLevels = texture->GetDescription().MipLevels;
                        }
                        m_Device->CreateShaderResourceView(dynamic_cast<NVRHID3D12Texture*>(texture)->GetResource(), &view, handle);
                        handle.ptr += increment;
                    }
                    for (const ComputeStorageBinding& binding : dispatch.Storage)
                    {
                        D3D12_UNORDERED_ACCESS_VIEW_DESC view {};
                        ID3D12Resource* resource = nullptr;
                        if (binding.StorageTexture)
                        {
                            resource = dynamic_cast<NVRHID3D12Texture*>(binding.StorageTexture)->GetResource();
                            view.Format = ConvertFormat(binding.StorageTexture->GetDescription().TextureFormat);
                            view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                        }
                        else
                        {
                            // Stride zero is a byte-address buffer; anything else is structured.
                            const BufferDescription& buffer = binding.StorageBuffer->GetDescription();
                            resource = dynamic_cast<NVRHID3D12Buffer*>(binding.StorageBuffer)->GetResource();
                            const bool raw = buffer.StrideBytes == 0;
                            view.Format = raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN;
                            view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                            view.Buffer.NumElements = static_cast<UINT>(buffer.SizeBytes / (raw ? 4 : buffer.StrideBytes));
                            view.Buffer.StructureByteStride = buffer.StrideBytes;
                            view.Buffer.Flags = raw ? D3D12_BUFFER_UAV_FLAG_RAW : D3D12_BUFFER_UAV_FLAG_NONE;
                        }
                        m_Device->CreateUnorderedAccessView(resource, nullptr, &view, handle);
                        handle.ptr += increment;
                    }
                    descriptors.Resources = resources;
                    descriptors.Heap = std::move(heap);
                }

                D3D12_RESOURCE_BARRIER uavBarrier {};
                uavBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                m_CommandList->ResourceBarrier(1, &uavBarrier);
                ID3D12DescriptorHeap* heaps[] { descriptors.Heap.Get() };
                m_CommandList->SetDescriptorHeaps(1, heaps);
                m_CommandList->SetComputeRootSignature(pipeline->GetRootSignature());
                m_CommandList->SetPipelineState(pipeline->GetPipelineState());
                m_CommandList->SetComputeRootDescriptorTable(0, descriptors.Heap->GetGPUDescriptorHandleForHeapStart());
                if (indirect)
                {
                    D3D12_RESOURCE_BARRIER barrier {};
                    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    barrier.Transition.pResource = indirect->GetResource();
                    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
                    m_CommandList->ResourceBarrier(1, &barrier);
                    m_CommandList->ExecuteIndirect(pipeline->GetDispatchSignature(), 1, indirect->GetResource(), 0, nullptr, 0);
                    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
                    m_CommandList->ResourceBarrier(1, &barrier);
                    resources.emplace_back(indirect->GetResource());
                    m_UsedBuffers.push_back(dispatch.IndirectArguments);
                }
                else
                    m_CommandList->Dispatch(dispatch.GroupCount[0], dispatch.GroupCount[1], dispatch.GroupCount[2]);

                for (const ComputeStorageBinding& binding : dispatch.Storage)
                    if (binding.StorageBuffer)
                        m_UsedBuffers.push_back(binding.StorageBuffer);
                m_RetainedSrvHeaps.push_back(descriptors.Heap);
                m_RetainedFixedTextureResources.insert(m_RetainedFixedTextureResources.end(), resources.begin(), resources.end());
                m_ActivePipeline = nullptr;
                m_TableBindingActive = false;
                m_FixedBindingActive = false;
                m_StructuredBufferBindingActive = false;
                return true;
            }

            void DrawIndexed(u32 indexCount, u32 instanceCount, u32 startIndex, int baseVertex, u32 startInstance) override
            {
                if (m_State == State::Recording && m_CommandList && m_ActivePipeline
                    && m_VertexBufferBindingValid
                    && (!m_ActivePipeline->GetDescription().SampledTextureTable
                        || (m_TableBindingActive && m_SrvHeap && m_SamplerHeap))
                    && (!m_ActivePipeline->GetDescription().FixedSampledTexture
                        || (m_FixedBindingActive
                            && (m_ActivePipeline->GetDescription().SampledTextureTable
                                ? (m_SrvHeap && m_SamplerHeap)
                                : m_FixedSrvHeap)))
                    && (!m_ActivePipeline->GetDescription().FixedReadOnlyStructuredBuffer
                        || (m_StructuredBufferBindingActive && m_StructuredBufferResource
                            && m_BoundStructuredBuffer)))
                    m_CommandList->DrawIndexedInstanced(indexCount, instanceCount, startIndex, baseVertex, startInstance);
            }

            bool ResetQueryPool(QueryPool& queryPool, u32 firstQuery, u32 queryCount) override
            {
                PendingTimestampTransaction* transaction = FindOrBeginTimestampTransaction(queryPool);
                if (!transaction || !transaction->Transaction.Reset(firstQuery, queryCount, [] { return true; }))
                {
                    m_State = State::Error;
                    return false;
                }
                return true;
            }

            bool WriteTimestamp(QueryPool& queryPool, u32 queryIndex) override
            {
                PendingTimestampTransaction* transaction = FindOrBeginTimestampTransaction(queryPool);
                const auto state = transaction ? std::static_pointer_cast<D3D12TimestampQueryState>(transaction->State) : nullptr;
                if (!transaction || !state || !m_CommandList
                    || !transaction->Transaction.Write(queryIndex, [this, state, queryIndex]
                        { m_CommandList->EndQuery(state->Heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, queryIndex); return true; }))
                {
                    m_State = State::Error;
                    return false;
                }
                return true;
            }

            bool ResolveQueryPool(QueryPool& queryPool, u32 firstQuery, u32 queryCount) override
            {
                PendingTimestampTransaction* transaction = FindOrBeginTimestampTransaction(queryPool);
                const auto state = transaction ? std::static_pointer_cast<D3D12TimestampQueryState>(transaction->State) : nullptr;
                if (!transaction || !state || !m_CommandList
                    || !transaction->Transaction.Resolve(firstQuery, queryCount, [this, state, firstQuery, queryCount]
                        {
                            m_CommandList->ResolveQueryData(state->Heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, firstQuery, queryCount,
                                state->Readback.Get(), static_cast<UINT64>(firstQuery) * sizeof(u64));
                            return true;
                        }))
                {
                    m_State = State::Error;
                    return false;
                }
                return true;
            }

        private:
            struct PendingTimestampTransaction
            {
                QueryPool* PublicPool = nullptr;
                NativeQueryState State;
                TimestampQueryTransaction Transaction;

                PendingTimestampTransaction(QueryPool& publicPool, NativeQueryState state, TimestampQueryTransaction transaction)
                    : PublicPool(&publicPool), State(std::move(state)), Transaction(std::move(transaction)) {}
            };

            PendingTimestampTransaction* FindOrBeginTimestampTransaction(QueryPool& queryPool)
            {
                if (m_State != State::Recording || m_EffectiveQueueType != QueueType::Graphics || !m_TimestampRetirements)
                    return nullptr;
                for (PendingTimestampTransaction& transaction : m_TimestampTransactions)
                    if (transaction.PublicPool == &queryPool)
                        return &transaction;

                auto* pool = dynamic_cast<NVRHID3D12TimestampQueryPool*>(&queryPool);
                if (!pool || pool->GetOwnerDeviceId() != m_TimestampRetirements->GetOwnerDeviceId())
                    return nullptr;
                NativeQueryState state = pool->GetNativeState();
                auto transaction = TimestampQueryTransaction::Begin(pool->GetLogicalPool(), *m_TimestampRetirements, state);
                if (!transaction)
                    return nullptr;
                m_TimestampTransactions.emplace_back(queryPool, std::move(state), std::move(*transaction));
                return &m_TimestampTransactions.back();
            }

            struct TextureState
            {
                NVRHID3D12Texture* Resource = nullptr;
                D3D12_RESOURCE_STATES Native = D3D12_RESOURCE_STATE_COMMON;
                ResourceState Tracked = ResourceState::Common;
                ResourceState Expected = ResourceState::Unknown;
            };

            struct BufferState
            {
                NVRHID3D12Buffer* Resource = nullptr;
                D3D12_RESOURCE_STATES Native = D3D12_RESOURCE_STATE_COMMON;
                ResourceState Tracked = ResourceState::Common;
                ResourceState Expected = ResourceState::Unknown;
            };

            bool HasStagedTextureState(const NVRHID3D12Texture& resource) const
            {
                return std::any_of(m_TextureStates.begin(), m_TextureStates.end(),
                    [&](const TextureState& state) { return state.Resource == &resource; });
            }

            D3D12_RESOURCE_STATES GetTextureState(const NVRHID3D12Texture& resource) const
            {
                for (const TextureState& state : m_TextureStates)
                    if (state.Resource == &resource)
                        return state.Native;
                return resource.GetCurrentState();
            }

            D3D12_RESOURCE_STATES GetBufferState(const NVRHID3D12Buffer& resource) const
            {
                for (const BufferState& state : m_BufferStates)
                    if (state.Resource == &resource)
                        return state.Native;
                return resource.GetCurrentState();
            }

            void StageTextureState(NVRHID3D12Texture& resource, D3D12_RESOURCE_STATES native, ResourceState tracked, ResourceState expected = ResourceState::Unknown)
            {
                for (TextureState& state : m_TextureStates)
                    if (state.Resource == &resource) { state.Native = native; state.Tracked = tracked; if (state.Expected == ResourceState::Unknown) state.Expected = expected; return; }
                m_TextureStates.push_back({ &resource, native, tracked, expected });
                m_UsedTextures.push_back(&resource);
            }

            void StageBufferState(NVRHID3D12Buffer& resource, D3D12_RESOURCE_STATES native, ResourceState tracked, ResourceState expected = ResourceState::Unknown)
            {
                for (BufferState& state : m_BufferStates)
                    if (state.Resource == &resource) { state.Native = native; state.Tracked = tracked; if (state.Expected == ResourceState::Unknown) state.Expected = expected; return; }
                m_BufferStates.push_back({ &resource, native, tracked, expected });
            }

            void CommitTrackedStates()
            {
                for (const TextureState& state : m_TextureStates)
                {
                    state.Resource->SetCurrentState(state.Native);
                    state.Resource->SetTrackedState(state.Tracked);
                    if (m_TextureOwnershipTracker) m_TextureOwnershipTracker->PublishOrdinaryState(*state.Resource, state.Tracked);
                }
                for (const BufferState& state : m_BufferStates)
                {
                    state.Resource->SetCurrentState(state.Native);
                    state.Resource->SetTrackedState(state.Tracked);
                    if (m_OwnershipTracker)
                        m_OwnershipTracker->PublishOrdinaryState(*state.Resource, state.Tracked);
                }
            }

            ID3D12Resource* GetD3D12Resource(Buffer& buffer) const
            {
                const NVRHID3D12BufferNativeHandles handles = GetNVRHID3D12BufferNativeHandles(buffer);
                ID3D12Resource* resource = static_cast<ID3D12Resource*>(handles.Resource);
                if (!resource)
                    Log::Error("D3D12 RHI command list could not bind buffer: ", buffer.GetDescription().DebugName);
                return resource;
            }

            QueueType m_QueueType = QueueType::Graphics;
            QueueType m_EffectiveQueueType = QueueType::Graphics;
            ComPtr<ID3D12CommandAllocator> m_CommandAllocator;
            ComPtr<ID3D12GraphicsCommandList> m_OwnedCommandList;
            ID3D12GraphicsCommandList* m_CommandList = nullptr;
            ID3D12Device* m_Device = nullptr;
            Device* m_OwnerDevice = nullptr;
            NVRHID3D12Pipeline* m_ActivePipeline = nullptr;
            bool m_VertexBufferBindingValid = false;
            static constexpr u32 kFixedDescriptorsPerTableHeap = 64;
            struct TableHeaps
            {
                ComPtr<ID3D12DescriptorHeap> Srv, Sampler;
                u64 Identity = 0;
                u64 Revision = 0;
                u32 FixedDescriptorsUsed = 0;
            };
            // The heaps written for this command list; bound again without rewriting them.
            TableHeaps m_TableHeaps;
            ComPtr<ID3D12DescriptorHeap> m_SrvHeap;
            ComPtr<ID3D12DescriptorHeap> m_SamplerHeap;
            std::vector<ComPtr<ID3D12DescriptorHeap>> m_RetainedSrvHeaps;
            std::vector<ComPtr<ID3D12DescriptorHeap>> m_RetainedSamplerHeaps;
            ComPtr<ID3D12DescriptorHeap> m_FixedSrvHeap;
            std::vector<ComPtr<ID3D12Resource>> m_RetainedFixedTextureResources;
            ComPtr<ID3D12Resource> m_StructuredBufferResource;
            std::vector<ComPtr<ID3D12Resource>> m_RetainedStructuredBufferResources;
            std::vector<ComPtr<ID3D12Resource>> m_RetainedTextureWriteResources;
            std::vector<Ref<Texture>> m_BoundTableTextures;
            NVRHID3D12Buffer* m_BoundStructuredBuffer = nullptr;
            bool m_TableBindingActive = false;
            bool m_FixedBindingActive = false;
            bool m_StructuredBufferBindingActive = false;
            D3D12_CPU_DESCRIPTOR_HANDLE m_BoundColorRtv {};
            D3D12_CPU_DESCRIPTOR_HANDLE m_BoundDepthDsv {};
            std::string m_DebugName;
            std::function<CompletionStatus(const CompletionToken&)> m_QueryCompletion;
            std::function<QueueType(QueueType)> m_ResolveQueue;
            TimestampQueryRetirementQueue* m_TimestampRetirements = nullptr;
            BufferOwnershipTracker* m_OwnershipTracker = nullptr;
            TextureOwnershipTracker* m_TextureOwnershipTracker = nullptr;
            CompletionToken m_LastSubmission;
            std::vector<TextureState> m_TextureStates;
            std::vector<BufferState> m_BufferStates;
            std::vector<Buffer*> m_UsedBuffers;
            std::vector<Texture*> m_UsedTextures;
            std::vector<PendingTimestampTransaction> m_TimestampTransactions;
            std::vector<NativeQueryState> m_PublishedTimestampStates;
            std::vector<RecordedBufferOwnershipOperation> m_OwnershipOperations;
            std::vector<RecordedTextureOwnershipOperation> m_TextureOwnershipOperations;
            std::vector<std::string> m_DebugMarkerNames;
            bool m_AllowPendingTexture = false;
            State m_State = State::Initial;
        };

        class NVRHID3D12Device final : public Device
        {
        public:
            explicit NVRHID3D12Device(DeviceDescription description)
                : m_Description(std::move(description))
                , m_CompletionDeviceId(s_NextCompletionDeviceId.fetch_add(1))
                , m_ResourceOwnerId(s_NextResourceOwnerId.fetch_add(1))
                , m_TimestampRetirements(m_CompletionDeviceId)
            {
            }

            ~NVRHID3D12Device() override
            {
                WaitIdle();
                for (QueueCompletion& completion : m_QueueCompletions)
                {
                    if (completion.Event)
                        CloseHandle(completion.Event);
                }
            }

            bool Initialize(NVRHIAdapterInfo& adapterInfo)
            {
                EnableDebugLayer();

                if (!CreateFactory())
                    return false;

                if (!ChooseAdapter())
                    return false;

                if (!CreateNativeDevice())
                    return false;

                if (!CreateQueues())
                    return false;

                if (!CreateSubmissionFence())
                    return false;

                if (!CreateNVRHIDevice())
                    return false;

                QueryCapabilities();

                adapterInfo.Available = true;
                adapterInfo.HasNativeDevice = true;
                adapterInfo.AdapterName = m_AdapterName;
                adapterInfo.NativeBackendName = "D3D12";

                Log::Info("NVRHI D3D12 device created on adapter: ", m_AdapterName,
                    " (type=", ToString(m_Capabilities.Identity.Type),
                    ", vendor=", m_Capabilities.Identity.VendorId,
                    ", device=", m_Capabilities.Identity.DeviceId,
                    ", qualification=", ToString(m_Capabilities.Qualification), ")");
                for (u32 featureIndex = 0; featureIndex < static_cast<u32>(DeviceFeature::Count); ++featureIndex)
                {
                    const DeviceFeature feature = static_cast<DeviceFeature>(featureIndex);
                    const CapabilityState& state = m_Capabilities.GetFeature(feature);
                    Log::Info("D3D12 capability state: ", ToString(feature),
                        " advertised=", state.Advertised ? "yes" : "no",
                        ", enabled=", state.Enabled ? "yes" : "no",
                        ", implemented=", state.Implemented ? "yes" : "no",
                        ", exercised=", state.Exercised ? "yes" : "no",
                        state.Detail.empty() ? "" : ", detail=", state.Detail);
                }
                for (const std::string& fallback : m_Capabilities.Fallbacks)
                    Log::Info("D3D12 capability fallback: ", fallback);

                return true;
            }

            const DeviceDescription& GetDescription() const override { return m_Description; }
            const DeviceCapabilities& GetCapabilities() const override { return m_Capabilities; }
            QueueResolution ResolveQueue(QueueType requested) const override
            {
                const QueueType effective = requested == QueueType::Compute && !m_ComputeIndependent ? QueueType::Graphics
                    : requested == QueueType::Copy && !m_CopyIndependent ? QueueType::Graphics : requested;
                return { requested, effective, requested == QueueType::Graphics || effective == requested };
            }
            bool CanQueuesShareResources(QueueType, QueueType) const override { return true; }

            Scope<Buffer> CreateBuffer(const BufferDescription& description) override
            {
                if (HasBufferUsage(description.Usage, BufferUsage::Structured)
                    && !IsFixedReadOnlyStructuredBufferDescription(description))
                    return nullptr;
                Scope<NVRHID3D12Buffer> buffer = CreateScope<NVRHID3D12Buffer>(description, m_ResourceOwnerId);
                if (!buffer->Initialize(m_Device.Get())
                    || !m_BufferOwnership.Register(*buffer, QueueType::Graphics, buffer->GetTrackedState()))
                    return nullptr;
                buffer->SetOwnershipTracker(&m_BufferOwnership);

                return buffer;
            }

            Scope<Texture> CreateTexture(const TextureDescription& description) override
            {
                Scope<NVRHID3D12Texture> texture = CreateScope<NVRHID3D12Texture>(description, m_ResourceOwnerId);
                if (!texture->Initialize(m_Device.Get()) || !m_TextureOwnership.Register(*texture, QueueType::Graphics, texture->GetTrackedState()))
                    return nullptr;
                texture->SetOwnershipTracker(&m_TextureOwnership);

                return texture;
            }

            bool OwnsResource(const Buffer* resource) const override
            {
                const auto* buffer = dynamic_cast<const NVRHID3D12Buffer*>(resource);
                return buffer && buffer->GetOwnerId() == m_ResourceOwnerId && m_BufferOwnership.IsLive(resource);
            }

            bool OwnsResource(const Texture* resource) const override
            {
                const auto* texture = dynamic_cast<const NVRHID3D12Texture*>(resource);
                return texture && texture->GetOwnerId() == m_ResourceOwnerId && m_TextureOwnership.IsLive(resource);
            }

            bool OwnsQueryPool(const QueryPool* queryPool) const override
            {
                const auto* pool = dynamic_cast<const NVRHID3D12TimestampQueryPool*>(queryPool);
                return pool && pool->GetOwnerDeviceId() == m_CompletionDeviceId;
            }

            bool QueryResourceState(const Buffer* resource, ResourceState& state) const override
            {
                const auto* buffer = dynamic_cast<const NVRHID3D12Buffer*>(resource);
                if (!buffer || !OwnsResource(resource) || !m_BufferOwnership.QueryState(resource, state))
                    return false;
                return true;
            }

            bool QueryBufferQueueOwner(const Buffer* resource, QueueType& owner) const override
            {
                return OwnsResource(resource) && m_BufferOwnership.QueryOwner(resource, owner);
            }

            bool HasPendingBufferOwnershipTransfer(const Buffer* resource) const override
            {
                return OwnsResource(resource) && m_BufferOwnership.HasPending(resource);
            }

            bool CanDestroyBuffer(const Buffer* resource) const override
            {
                return OwnsResource(resource) && m_BufferOwnership.CanDestroy(resource);
            }

            bool RecoverAbandonedBufferOwnershipTransfer(Buffer& resource, const CompletionToken& releaseToken) override
            {
                return OwnsResource(&resource)
                    && m_BufferOwnership.Recover(resource, releaseToken, QueryCompletion(releaseToken));
            }

            bool QueryResourceState(const Texture* resource, ResourceState& state) const override
            {
                const auto* texture = dynamic_cast<const NVRHID3D12Texture*>(resource);
                return texture && OwnsResource(resource) && m_TextureOwnership.QueryState(resource, state);
            }
            bool QueryTextureQueueOwner(const Texture* resource, QueueType& owner) const override { return OwnsResource(resource) && m_TextureOwnership.QueryOwner(resource, owner); }
            bool HasPendingTextureOwnershipTransfer(const Texture* resource) const override { return OwnsResource(resource) && m_TextureOwnership.HasPending(resource); }
            bool CanDestroyTexture(const Texture* resource) const override { return OwnsResource(resource) && m_TextureOwnership.CanDestroy(resource); }
            bool RecoverAbandonedTextureOwnershipTransfer(Texture& resource, const CompletionToken& token) override { return OwnsResource(&resource) && m_TextureOwnership.Recover(resource, token, QueryCompletion(token)); }

            Scope<Shader> CreateShader(const ShaderDescription& description) override
            {
                Scope<NVRHID3D12Shader> shader = CreateScope<NVRHID3D12Shader>(description);
                if (!shader->Initialize())
                    return nullptr;

                return shader;
            }

            Scope<Pipeline> CreatePipeline(const PipelineDescription& description) override
            {
                if (description.Type == PipelineType::Compute)
                {
                    if (!IsValidComputePipeline(description)) return nullptr;
                    Scope<NVRHID3D12Pipeline> compute = CreateScope<NVRHID3D12Pipeline>(description);
                    if (!compute->InitializeCompute(m_Device.Get()))
                        return nullptr;
                    return compute;
                }
                if (!IsValidVertexInputLayout(description)) return nullptr;
                if (!IsValidGraphicsOutputContract(description)) return nullptr;
                if (description.SampledTextureTable && !IsValidSampledTextureTablePipeline(description)) return nullptr;
                if (description.FixedSampledTexture && !IsValidFixedSampledTexturePipeline(description)) return nullptr;
                if (!IsValidFixedReadOnlyStructuredBufferPipelineContract(description)) return nullptr;
                Scope<NVRHID3D12Pipeline> pipeline = CreateScope<NVRHID3D12Pipeline>(description);
                if (!pipeline->Initialize(m_Device.Get()))
                    return nullptr;

                return pipeline;
            }

            Scope<QueryPool> CreateQueryPool(const QueryPoolDescription& description) override
            {
                if (description.Type != QueryType::Timestamp || description.Count == 0
                    || description.Count > TimestampQueryPool::kMaximumQueryCount || m_GraphicsTimestampFrequency == 0)
                    return nullptr;

                Scope<TimestampQueryPool> logicalPool = TimestampQueryPool::Create(m_CompletionDeviceId, description);
                if (!logicalPool)
                    return nullptr;

                auto state = std::make_shared<D3D12TimestampQueryState>();
                state->Frequency = m_GraphicsTimestampFrequency;
                state->Count = description.Count;

                D3D12_QUERY_HEAP_DESC queryHeapDescription {};
                queryHeapDescription.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
                queryHeapDescription.Count = description.Count;
                HRESULT result = m_Device->CreateQueryHeap(&queryHeapDescription, IID_PPV_ARGS(&state->Heap));
                if (FAILED(result))
                {
                    Log::Error("Could not create D3D12 timestamp query heap '", description.DebugName, "': ", HResultToString(result));
                    return nullptr;
                }

                D3D12_HEAP_PROPERTIES heapProperties {};
                heapProperties.Type = D3D12_HEAP_TYPE_READBACK;
                heapProperties.CreationNodeMask = 1;
                heapProperties.VisibleNodeMask = 1;
                D3D12_RESOURCE_DESC readbackDescription {};
                readbackDescription.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                readbackDescription.Width = static_cast<u64>(description.Count) * sizeof(u64);
                readbackDescription.Height = 1;
                readbackDescription.DepthOrArraySize = 1;
                readbackDescription.MipLevels = 1;
                readbackDescription.Format = DXGI_FORMAT_UNKNOWN;
                readbackDescription.SampleDesc.Count = 1;
                readbackDescription.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                result = m_Device->CreateCommittedResource(&heapProperties, D3D12_HEAP_FLAG_NONE, &readbackDescription,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&state->Readback));
                if (FAILED(result))
                {
                    Log::Error("Could not create D3D12 timestamp readback buffer '", description.DebugName, "': ", HResultToString(result));
                    return nullptr;
                }

                const std::wstring name = Utf8ToWide(description.DebugName);
                if (!name.empty())
                {
                    state->Heap->SetName((name + L" Query Heap").c_str());
                    state->Readback->SetName((name + L" Readback").c_str());
                }
                return CreateScope<NVRHID3D12TimestampQueryPool>(std::move(logicalPool), std::move(state));
            }

            Scope<CommandList> CreateCommandList(QueueType queueType, std::string_view debugName) override
            {
                const D3D12_COMMAND_LIST_TYPE commandListType = ConvertCommandListType(ResolveQueue(queueType).Effective);
                ComPtr<ID3D12CommandAllocator> allocator;
                HRESULT result = m_Device->CreateCommandAllocator(commandListType, IID_PPV_ARGS(&allocator));
                if (FAILED(result))
                {
                    Log::Error("Could not create D3D12 RHI command allocator '", debugName, "': ", HResultToString(result));
                    return nullptr;
                }

                ComPtr<ID3D12GraphicsCommandList> commandList;
                result = m_Device->CreateCommandList(0, commandListType, allocator.Get(), nullptr, IID_PPV_ARGS(&commandList));
                if (FAILED(result))
                {
                    Log::Error("Could not create D3D12 RHI command list '", debugName, "': ", HResultToString(result));
                    return nullptr;
                }

                const std::wstring name = Utf8ToWide(std::string(debugName));
                if (!name.empty())
                {
                    allocator->SetName((name + L" Allocator").c_str());
                    commandList->SetName(name.c_str());
                }

                result = commandList->Close();
                if (FAILED(result))
                {
                    Log::Error("Could not initialize D3D12 RHI command list '", debugName, "': ", HResultToString(result));
                    return nullptr;
                }

                const QueueType effectiveQueue = ResolveQueue(queueType).Effective;
                return CreateScope<NVRHID3D12CommandList>(queueType, effectiveQueue, std::move(allocator), std::move(commandList),
                    m_Device.Get(), std::string(debugName), [this](const CompletionToken& token) { return QueryCompletion(token); },
                    &m_TimestampRetirements, &m_BufferOwnership, &m_TextureOwnership,
                    [this](QueueType requested) { return ResolveQueue(requested).Effective; }, this);
            }

            bool UploadBuffer(Buffer& destination, const void* sourceData, u64 sizeBytes, u64 destinationOffset) override
            {
                if (!sourceData || sizeBytes == 0 || destination.GetDescription().CpuAccess != BufferCpuAccess::None
                    || !HasBufferUsage(destination.GetDescription().Usage, BufferUsage::CopyDest)
                    || !OwnsResource(&destination) || !m_BufferOwnership.CanUse(&destination))
                    return false;

                if (destinationOffset > destination.GetDescription().SizeBytes
                    || sizeBytes > destination.GetDescription().SizeBytes - destinationOffset)
                    return false;

                BufferDescription uploadDescription;
                uploadDescription.DebugName = destination.GetDescription().DebugName + " Upload Staging";
                uploadDescription.SizeBytes = sizeBytes;
                uploadDescription.Usage = BufferUsage::CopySource;
                uploadDescription.CpuAccess = BufferCpuAccess::Write;
                Scope<Buffer> uploadBuffer = CreateBuffer(uploadDescription);
                if (!uploadBuffer)
                    return false;

                void* mappedData = uploadBuffer->Map();
                if (!mappedData)
                    return false;
                std::memcpy(mappedData, sourceData, static_cast<size_t>(sizeBytes));
                uploadBuffer->Unmap();

                Scope<CommandList> commandList = CreateCommandList(QueueType::Copy, uploadDescription.DebugName);
                if (!commandList || !commandList->Begin()
                    || !commandList->CopyBuffer(destination, destinationOffset, *uploadBuffer, 0, sizeBytes)
                    || !commandList->End())
                    return false;

                return SubmitAndWait(*commandList);
            }

            bool SupportsTextureWrite() const override { return m_Device.Get() != nullptr; }

            bool UploadTexture(Texture& destination, const TextureUpload& upload) override
            {
                if (!IsReadOnlyTextureUploadCompatible(destination.GetDescription(), upload))
                    return false;
                TextureUploadBatch batch;
                batch.TextureFormat = upload.TextureFormat;
                batch.Subresources.push_back({ 0, 0, upload.Extent, 0, upload.RowPitchBytes,
                    static_cast<u64>(upload.RowPitchBytes) * upload.Extent.Height });
                batch.Bytes = upload.Bytes;
                return UploadTexture(destination, batch);
            }

            bool UploadTexture(Texture& destination, const TextureUploadBatch& upload) override
            {
                auto* texture = dynamic_cast<NVRHID3D12Texture*>(&destination);
                if (!texture || !OwnsResource(&destination) || !m_TextureOwnership.CanUse(&destination)
                    || !IsReadOnlyTextureUploadCompatible(destination.GetDescription(), upload)
                    || texture->GetTrackedState() != ResourceState::CopyDest)
                    return false;

                D3D12_RESOURCE_DESC nativeDescription = texture->GetResource()->GetDesc();
                const UINT subresourceCount = static_cast<UINT>(upload.Subresources.size());
                std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(subresourceCount);
                std::vector<UINT> rows(subresourceCount);
                std::vector<UINT64> rowBytes(subresourceCount);
                UINT64 requiredBytes = 0;
                m_Device->GetCopyableFootprints(&nativeDescription, 0, subresourceCount, 0,
                    footprints.data(), rows.data(), rowBytes.data(), &requiredBytes);
                if (requiredBytes == 0)
                    return false;

                for (UINT index = 0; index < subresourceCount; ++index)
                {
                    TextureFormatBlockLayout layout;
                    const TextureSubresourceUpload& subresource = upload.Subresources[index];
                    if (!GetTextureFormatBlockLayout(upload.TextureFormat, layout))
                        return false;
                    const u64 blockRows = (static_cast<u64>(subresource.Extent.Height) + layout.Height - 1) / layout.Height;
                    if (rows[index] != blockRows || rowBytes[index] > subresource.RowPitchBytes)
                        return false;
                }

                BufferDescription stagingDescription;
                stagingDescription.DebugName = destination.GetDescription().DebugName + " Texture Upload Staging";
                stagingDescription.SizeBytes = requiredBytes;
                stagingDescription.Usage = BufferUsage::CopySource;
                stagingDescription.CpuAccess = BufferCpuAccess::Write;
                Scope<Buffer> staging = CreateBuffer(stagingDescription);
                auto* nativeStaging = staging ? dynamic_cast<NVRHID3D12Buffer*>(staging.get()) : nullptr;
                void* mapped = nativeStaging ? nativeStaging->Map() : nullptr;
                if (!mapped)
                    return false;
                for (UINT index = 0; index < subresourceCount; ++index)
                {
                    const TextureSubresourceUpload& subresource = upload.Subresources[index];
                    const u8* source = upload.Bytes->data() + static_cast<size_t>(subresource.ByteOffset);
                    for (UINT row = 0; row < rows[index]; ++row)
                    {
                        std::memcpy(static_cast<u8*>(mapped) + footprints[index].Offset
                                + static_cast<size_t>(row) * footprints[index].Footprint.RowPitch,
                            source + static_cast<size_t>(row) * static_cast<size_t>(subresource.RowPitchBytes),
                            static_cast<size_t>(rowBytes[index]));
                    }
                }
                nativeStaging->Unmap();

                // The post-copy ShaderResource transition is not valid on a
                // D3D12 Copy queue; this narrow initializer therefore owns one
                // Graphics submission rather than hiding a cross-queue acquire.
                Scope<CommandList> commandList = CreateCommandList(QueueType::Graphics, stagingDescription.DebugName);
                auto* nativeList = commandList ? dynamic_cast<NVRHID3D12CommandList*>(commandList.get()) : nullptr;
                if (!nativeList || !nativeList->Begin())
                    return false;
                for (UINT index = 0; index < subresourceCount; ++index)
                {
                    D3D12_TEXTURE_COPY_LOCATION sourceLocation {};
                    sourceLocation.pResource = nativeStaging->GetResource();
                    sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    sourceLocation.PlacedFootprint = footprints[index];
                    D3D12_TEXTURE_COPY_LOCATION destinationLocation {};
                    destinationLocation.pResource = texture->GetResource();
                    destinationLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    destinationLocation.SubresourceIndex = index;
                    nativeList->GetNativeGraphicsCommandList()->CopyTextureRegion(
                        &destinationLocation, 0, 0, 0, &sourceLocation, nullptr);
                }
                return nativeList->TransitionTexture(destination, ResourceState::ShaderResource)
                    && nativeList->End() && SubmitAndWait(*nativeList);
            }

            bool ReadbackTexture(Texture& source, TextureReadback& destination) override
            {
                return ReadbackTexture(source, 0, destination);
            }

            bool ReadbackTexture(Texture& source, u32 mipLevel, TextureReadback& destination) override
            {
                // The caller must have finalized the whole-resource source state
                // before this method records one mip copy; this prevents a hidden
                // native transition from changing graph-owned state behind RHI.
                auto* texture = dynamic_cast<NVRHID3D12Texture*>(&source);
                const TextureDescription& description = source.GetDescription();
                TextureFormatBlockLayout layout;
                if (!texture || !OwnsResource(&source)
                    || !m_TextureOwnership.CanUse(&source)
                    || mipLevel >= description.MipLevels
                    || !IsTextureReadbackFormatSupported(description.TextureFormat)
                    || !GetTextureFormatBlockLayout(description.TextureFormat, layout)
                    || !HasTextureUsage(description.Usage, TextureUsage::CopySource)
                    || HasTextureUsage(description.Usage, TextureUsage::DepthStencil)
                    || description.Extent.Width == 0 || description.Extent.Height == 0
                    || description.ArrayLayers != 1 || description.SampleCount != 1
                    || texture->GetCurrentState() != D3D12_RESOURCE_STATE_COPY_SOURCE
                    || !texture->GetResource())
                    return false;

                const D3D12_RESOURCE_DESC sourceDescription = texture->GetResource()->GetDesc();
                if (sourceDescription.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D
                    || sourceDescription.Format != ConvertFormat(description.TextureFormat)
                    || sourceDescription.MipLevels != description.MipLevels || sourceDescription.DepthOrArraySize != 1
                    || sourceDescription.SampleDesc.Count != 1 || sourceDescription.Width != description.Extent.Width
                    || sourceDescription.Height != description.Extent.Height)
                    return false;

                Extent2D extent = description.Extent;
                for (u32 index = 0; index < mipLevel; ++index)
                { extent.Width = extent.Width > 1 ? extent.Width / 2 : 1; extent.Height = extent.Height > 1 ? extent.Height / 2 : 1; }
                u64 tightRowPitch = 0, tightDataSize = 0;
                if (!CalculateTextureSubresourceStorage(description.TextureFormat, extent, tightRowPitch, tightDataSize)
                    || tightRowPitch > std::numeric_limits<u32>::max())
                    return false;
                const u64 blockRows = (static_cast<u64>(extent.Height) + layout.Height - 1) / layout.Height;

                D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint {};
                UINT rowCount = 0;
                UINT64 rowSize = 0;
                UINT64 readbackSize = 0;
                m_Device->GetCopyableFootprints(&sourceDescription, mipLevel, 1, 0, &footprint, &rowCount, &rowSize, &readbackSize);
                if (rowCount != blockRows || rowSize != tightRowPitch
                    || footprint.Footprint.RowPitch < tightRowPitch || readbackSize == 0
                    || footprint.Offset > std::numeric_limits<u64>::max() - tightRowPitch
                    || blockRows - 1 > (std::numeric_limits<u64>::max() - footprint.Offset - tightRowPitch)
                        / footprint.Footprint.RowPitch)
                    return false;
                const u64 requiredReadbackBytes = footprint.Offset
                    + (blockRows - 1) * footprint.Footprint.RowPitch + tightRowPitch;
                if (requiredReadbackBytes > readbackSize)
                    return false;

                BufferDescription readbackDescription;
                readbackDescription.DebugName = description.DebugName + " RHI Readback";
                readbackDescription.SizeBytes = readbackSize;
                readbackDescription.Usage = BufferUsage::CopyDest;
                readbackDescription.CpuAccess = BufferCpuAccess::Read;
                Scope<Buffer> readbackBuffer = CreateBuffer(readbackDescription);
                auto* nativeReadbackBuffer = readbackBuffer ? dynamic_cast<NVRHID3D12Buffer*>(readbackBuffer.get()) : nullptr;
                if (!nativeReadbackBuffer || !nativeReadbackBuffer->GetResource())
                    return false;

                Scope<CommandList> commandList = CreateCommandList(QueueType::Graphics, readbackDescription.DebugName);
                auto* nativeCommandList = commandList ? dynamic_cast<NVRHID3D12CommandList*>(commandList.get()) : nullptr;
                if (!nativeCommandList || !commandList->Begin())
                    return false;

                D3D12_TEXTURE_COPY_LOCATION destinationLocation {};
                destinationLocation.pResource = nativeReadbackBuffer->GetResource();
                destinationLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                destinationLocation.PlacedFootprint = footprint;
                D3D12_TEXTURE_COPY_LOCATION sourceLocation {};
                sourceLocation.pResource = texture->GetResource();
                sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                sourceLocation.SubresourceIndex = mipLevel;
                nativeCommandList->GetNativeGraphicsCommandList()->CopyTextureRegion(&destinationLocation, 0, 0, 0, &sourceLocation, nullptr);

                if (!commandList->End())
                    return false;
                const CompletionToken token = Submit(*commandList);
                if (!token.IsValid() || !WaitForCompletion(token, 5000))
                    return false;

                void* mapped = readbackBuffer->Map();
                if (!mapped)
                    return false;
                struct ScopedBufferUnmap final
                {
                    Buffer* Buffer = nullptr;
                    ~ScopedBufferUnmap() { if (Buffer) Buffer->Unmap(); }
                } unmap { readbackBuffer.get() };

                if (tightDataSize > std::numeric_limits<size_t>::max()
                    || footprint.Footprint.RowPitch > std::numeric_limits<size_t>::max() / blockRows)
                    return false;
                TextureReadback readback;
                readback.Extent = extent;
                readback.TextureFormat = description.TextureFormat;
                readback.RowPitchBytes = static_cast<u32>(tightRowPitch);
                readback.Data.resize(static_cast<size_t>(tightDataSize));
                const auto* sourceBytes = static_cast<const u8*>(mapped);
                for (u64 row = 0; row < blockRows; ++row)
                    std::memcpy(readback.Data.data() + static_cast<size_t>(row) * readback.RowPitchBytes,
                        sourceBytes + static_cast<size_t>(row) * footprint.Footprint.RowPitch,
                        readback.RowPitchBytes);
                destination = std::move(readback);
                return true;
            }

            CompletionToken Submit(CommandList& commandList) override
            {
                return Submit(commandList, {});
            }

            CompletionToken Submit(CommandList& commandList, const std::vector<CompletionToken>& dependencies) override
            {
                auto* nativeCommandList = dynamic_cast<NVRHID3D12CommandList*>(&commandList);
                // A list recorded on another device owns allocators and fences of
                // that device and mints tokens in another completion id space.
                if (!nativeCommandList || nativeCommandList->GetOwnerDevice() != this
                    || !nativeCommandList->IsReadyToSubmit() || !nativeCommandList->ValidateExpectedStates())
                {
                    Log::Error("D3D12 RHI command list submission requires a closed, device-owned command list");
                    return {};
                }

                const QueueResolution consumer = ResolveQueue(nativeCommandList->GetQueueType());
                ID3D12CommandQueue* queue = GetQueue(consumer.Effective);
                ID3D12CommandList* nativeLists[] = { nativeCommandList->GetNativeCommandList() };
                if (!queue || !nativeLists[0])
                {
                    Log::Error("D3D12 RHI command list submission received incomplete native objects");
                    return {};
                }

                // Retire older terminal submissions before issuing the next one.
                // Do not poll the newly submitted token here: query-pool clients
                // must observe Pending until they explicitly query or wait.
                CompactTerminalCompletionPrefix();
                const SubmissionDependencyError dependencyError = ValidateSubmissionDependencies(
                    m_CompletionDeviceId, m_NextCompletionSubmissionId, dependencies,
                    [this](const CompletionToken& dependency) { return IsIssuedCompletionToken(dependency); });
                if (dependencyError != SubmissionDependencyError::None)
                {
                    Log::Error("D3D12 RHI submission rejected dependency validation error ", static_cast<u32>(dependencyError));
                    return {};
                }
                if (std::any_of(nativeCommandList->GetOwnershipOperations().begin(), nativeCommandList->GetOwnershipOperations().end(),
                    [&](const auto& operation) { return !m_BufferOwnership.ValidateSubmission(operation, dependencies); }))
                {
                    Log::Error("D3D12 RHI submission rejected buffer ownership validation");
                    return {};
                }
                if (std::any_of(nativeCommandList->GetTextureOwnershipOperations().begin(), nativeCommandList->GetTextureOwnershipOperations().end(),
                    [&](const auto& operation) { return !m_TextureOwnership.ValidateSubmission(operation, dependencies); }))
                {
                    Log::Error("D3D12 RHI submission rejected texture ownership validation");
                    return {};
                }
                for (const CompletionToken& dependency : dependencies)
                {
                    const CompletionStatus status = QueryCompletion(dependency);
                    if (status != CompletionStatus::Incomplete)
                        continue;
                    const CompletionEntry* producer = FindCompletionEntry(dependency);
                    if (!producer)
                    {
                        Log::Error("D3D12 RHI submission lost an incomplete dependency completion entry");
                        return {};
                    }
                    if (producer->Queue == consumer.Effective)
                        continue;
                    ID3D12Fence* producerFence = GetSubmissionFence(producer->Queue);
                    if (!producerFence || FAILED(queue->Wait(producerFence, producer->FenceValue)))
                    {
                        Log::Error("D3D12 RHI submission could not enqueue GPU dependency wait");
                        return {};
                    }
                }
                queue->ExecuteCommandLists(1, nativeLists);
                const CompletionToken token = SignalQueueSubmission(consumer.Effective, queue);
                if (!token.IsValid() || !nativeCommandList->MarkSubmitted(token))
                {
                    Log::Error("D3D12 RHI submission could not publish command-list state");
                    return {};
                }
                auto completion = m_CompletionEntries.find(token.SubmissionId);
                if (completion == m_CompletionEntries.end())
                {
                    Log::Error("D3D12 RHI submission lost its completion entry");
                    return {};
                }
                completion->second.TimestampStates = nativeCommandList->TakePublishedTimestampStates();
                for (const auto& ownership : nativeCommandList->GetOwnershipOperations())
                {
                    const bool published = ownership.Type == BufferOwnershipOperationType::Release
                        ? m_BufferOwnership.PublishRelease(ownership, token)
                        : m_BufferOwnership.PublishAcquire(ownership);
                    if (!published)
                    {
                        Log::Error("D3D12 RHI submission could not publish buffer ownership");
                        return {};
                    }
                }
                for (const auto& ownership : nativeCommandList->GetTextureOwnershipOperations())
                {
                    const bool published = ownership.Type == TextureOwnershipOperationType::Release
                        ? m_TextureOwnership.PublishRelease(ownership, token) : m_TextureOwnership.PublishAcquire(ownership);
                    if (!published) { Log::Error("D3D12 RHI submission could not publish texture ownership"); return {}; }
                }
                return token;
            }

            CompletionStatus QueryCompletion(const CompletionToken& token) override
            {
                if (!token.IsValid() || token.DeviceId != m_CompletionDeviceId)
                    return CompletionStatus::Invalid;
                if (token.SubmissionId <= m_RetiredCompletionPrefix)
                    return m_FailedCompletionEntries.contains(token.SubmissionId)
                        ? CompletionStatus::Failed : CompletionStatus::Complete;
                CompletionEntry* entry = FindCompletionEntryMutable(token);
                if (!entry)
                    return CompletionStatus::Invalid;
                if (entry->TerminalStatus != CompletionStatus::Incomplete)
                    return entry->TerminalStatus;
                ID3D12Fence* fence = GetSubmissionFence(entry->Queue);
                if (!fence)
                {
                    // Compaction may release this entry immediately after this query.
                    // A missing fence cannot prove readback completion, so publish a
                    // failed retirement without mapping native readback memory.
                    (void)FailTimestampQueries(*entry, token);
                    entry->TerminalStatus = CompletionStatus::Failed;
                    return entry->TerminalStatus;
                }
                if (fence->GetCompletedValue() < entry->FenceValue)
                    return CompletionStatus::Incomplete;
                entry->TerminalStatus = FinalizeTimestampQueries(*entry, token)
                    ? CompletionStatus::Complete : CompletionStatus::Failed;
                return entry->TerminalStatus;
            }

            bool WaitForCompletion(const CompletionToken& token, u32 timeoutMilliseconds) override
            {
                if (timeoutMilliseconds == 0)
                    return false;
                const CompletionStatus status = QueryCompletion(token);
                if (status == CompletionStatus::Complete)
                    return true;
                if (status != CompletionStatus::Incomplete)
                    return false;
                const CompletionEntry* entry = FindCompletionEntry(token);
                if (!entry)
                    return false;
                ID3D12Fence* fence = GetSubmissionFence(entry->Queue);
                HANDLE event = GetSubmissionFenceEvent(entry->Queue);
                if (!fence || !event)
                    return false;
                // The event is shared by every wait on this queue and a timed-out
                // wait leaves its SetEventOnCompletion registration armed, so a
                // later wake can belong to an older, smaller fence value. Clear any
                // signalled state, and after each wake confirm the awaited value
                // really completed; otherwise re-arm and wait out the remainder.
                ResetEvent(event);
                if (FAILED(fence->SetEventOnCompletion(entry->FenceValue, event)))
                    return false;
                const ULONGLONG start = GetTickCount64();
                for (;;)
                {
                    DWORD remaining = timeoutMilliseconds;
                    if (timeoutMilliseconds != INFINITE)
                    {
                        const ULONGLONG elapsed = GetTickCount64() - start;
                        if (elapsed >= timeoutMilliseconds)
                            return fence->GetCompletedValue() >= entry->FenceValue
                                && QueryCompletion(token) == CompletionStatus::Complete;
                        remaining = static_cast<DWORD>(timeoutMilliseconds - elapsed);
                    }
                    const DWORD waitResult = WaitForSingleObject(event, remaining);
                    if (fence->GetCompletedValue() >= entry->FenceValue)
                        return QueryCompletion(token) == CompletionStatus::Complete;
                    if (waitResult != WAIT_OBJECT_0)
                        return false;
                    if (FAILED(fence->SetEventOnCompletion(entry->FenceValue, event)))
                        return false;
                }
            }

            bool SubmitAndWait(CommandList& commandList) override
            {
                // Device.h requires a finite timeout: a hung or removed device must
                // fail the synchronous helper instead of blocking its caller forever.
                constexpr u32 kSynchronousSubmitTimeoutMilliseconds = 30000;
                const CompletionToken token = Submit(commandList);
                if (!token.IsValid())
                    return false;
                if (WaitForCompletion(token, kSynchronousSubmitTimeoutMilliseconds))
                    return true;
                Log::Error("D3D12 synchronous submission ", token.SubmissionId, " did not complete within ",
                    kSynchronousSubmitTimeoutMilliseconds, " ms");
                return false;
            }

            void WaitIdle() override
            {
                if (m_NVRHIDevice.Get() && !m_NVRHIDevice->waitForIdle())
                    Log::Warn("NVRHI D3D12 waitForIdle reported a device problem");
            }

            NVRHID3D12NativeHandles GetNativeHandles() const
            {
                NVRHID3D12NativeHandles handles;
                handles.Factory = m_Factory.Get();
                handles.Device = m_Device.Get();
                handles.GraphicsQueue = m_GraphicsQueue.Get();
                handles.ComputeQueue = m_ComputeQueue.Get();
                handles.CopyQueue = m_CopyQueue.Get();
                handles.NVRHIDevice = m_NVRHIDevice.Get();
                return handles;
            }

        private:
            struct CompletionEntry
            {
                QueueType Queue = QueueType::Graphics;
                u64 FenceValue = 0;
                std::vector<NativeQueryState> TimestampStates;
                CompletionStatus TerminalStatus = CompletionStatus::Incomplete;
            };

            struct QueueCompletion
            {
                ComPtr<ID3D12Fence> Fence;
                HANDLE Event = nullptr;
                u64 NextFenceValue = 1;
            };

            static size_t GetQueueCompletionIndex(QueueType queueType)
            {
                return static_cast<size_t>(queueType);
            }

            const CompletionEntry* FindCompletionEntry(const CompletionToken& token) const
            {
                if (!token.IsValid() || token.DeviceId != m_CompletionDeviceId)
                    return nullptr;
                const auto found = m_CompletionEntries.find(token.SubmissionId);
                return found == m_CompletionEntries.end() ? nullptr : &found->second;
            }

            bool IsIssuedCompletionToken(const CompletionToken& token) const
            {
                // A retired prefix remains issued indefinitely; only the native
                // queue/fence/timestamp state is compacted after it is terminal.
                return token.IsValid() && token.DeviceId == m_CompletionDeviceId
                    && (token.SubmissionId <= m_RetiredCompletionPrefix
                        || m_CompletionEntries.find(token.SubmissionId) != m_CompletionEntries.end());
            }

            CompletionEntry* FindCompletionEntryMutable(const CompletionToken& token)
            {
                if (!token.IsValid() || token.DeviceId != m_CompletionDeviceId)
                    return nullptr;
                const auto found = m_CompletionEntries.find(token.SubmissionId);
                return found == m_CompletionEntries.end() ? nullptr : &found->second;
            }

            void CompactTerminalCompletionPrefix()
            {
                for (;;)
                {
                    const u64 submissionId = m_RetiredCompletionPrefix + 1;
                    const auto found = m_CompletionEntries.find(submissionId);
                    if (found == m_CompletionEntries.end())
                        return;

                    const CompletionToken token { m_CompletionDeviceId, submissionId };
                    const CompletionStatus status = QueryCompletion(token);
                    if (status == CompletionStatus::Incomplete || status == CompletionStatus::Invalid)
                        return;
                    if (status == CompletionStatus::Failed)
                        m_FailedCompletionEntries.insert(submissionId);
                    m_CompletionEntries.erase(found);
                    m_RetiredCompletionPrefix = submissionId;
                }
            }

            bool FinalizeTimestampQueries(CompletionEntry& entry, const CompletionToken& token)
            {
                if (entry.TimestampStates.empty())
                    return true;

                bool completed = true;
                for (const NativeQueryState& nativeState : entry.TimestampStates)
                {
                    const auto state = std::static_pointer_cast<D3D12TimestampQueryState>(nativeState);
                    std::vector<u64> values;
                    CompletionStatus status = CompletionStatus::Failed;
                    if (state && state->Readback && state->Count != 0)
                    {
                        const SIZE_T byteCount = static_cast<SIZE_T>(state->Count) * sizeof(u64);
                        D3D12_RANGE readRange { 0, byteCount };
                        void* mapped = nullptr;
                        if (SUCCEEDED(state->Readback->Map(0, &readRange, &mapped)) && mapped)
                        {
                            values.resize(state->Count);
                            std::memcpy(values.data(), mapped, byteCount);
                            const D3D12_RANGE writtenRange { 0, 0 };
                            state->Readback->Unmap(0, &writtenRange);
                            status = CompletionStatus::Complete;
                        }
                    }
                    if (!m_TimestampRetirements.Complete(nativeState, token, status, values))
                        completed = false;
                }
                const CompletionStatus retirementStatus = completed ? CompletionStatus::Complete : CompletionStatus::Failed;
                const bool retired = m_TimestampRetirements.Retire(token, retirementStatus);
                entry.TimestampStates.clear();
                return completed && retired;
            }

            bool FailTimestampQueries(CompletionEntry& entry, const CompletionToken& token)
            {
                if (entry.TimestampStates.empty())
                    return true;

                bool completed = true;
                for (const NativeQueryState& nativeState : entry.TimestampStates)
                    if (!m_TimestampRetirements.Complete(nativeState, token, CompletionStatus::Failed))
                        completed = false;
                const bool retired = m_TimestampRetirements.Retire(token, CompletionStatus::Failed);
                entry.TimestampStates.clear();
                return completed && retired;
            }

            ID3D12Fence* GetSubmissionFence(QueueType queueType) const
            {
                return m_QueueCompletions[GetQueueCompletionIndex(queueType)].Fence.Get();
            }

            HANDLE GetSubmissionFenceEvent(QueueType queueType) const
            {
                return m_QueueCompletions[GetQueueCompletionIndex(queueType)].Event;
            }

            CompletionToken SignalQueueSubmission(QueueType queueType, ID3D12CommandQueue* queue)
            {
                QueueCompletion& completion = m_QueueCompletions[GetQueueCompletionIndex(queueType)];
                if (!queue || !completion.Fence)
                    return {};
                const u64 fenceValue = completion.NextFenceValue++;
                const HRESULT result = queue->Signal(completion.Fence.Get(), fenceValue);
                if (FAILED(result))
                {
                    Log::Error("Could not signal D3D12 RHI completion fence: ", HResultToString(result));
                    return {};
                }
                const CompletionToken token { m_CompletionDeviceId, m_NextCompletionSubmissionId++ };
                m_CompletionEntries.emplace(token.SubmissionId, CompletionEntry { queueType, fenceValue });
                return token;
            }

            void EnableDebugLayer()
            {
                if (!m_Description.EnableValidation)
                    return;

                ComPtr<ID3D12Debug> debug;
                const HRESULT result = D3D12GetDebugInterface(IID_PPV_ARGS(&debug));
                if (FAILED(result))
                {
                    Log::Warn("D3D12 debug layer unavailable: ", HResultToString(result));
                    return;
                }

                debug->EnableDebugLayer();
                m_DebugLayer.Enabled = true;
            }

            bool CreateFactory()
            {
                UINT flags = 0;
                if (m_DebugLayer.Enabled)
                    flags |= DXGI_CREATE_FACTORY_DEBUG;

                HRESULT result = CreateDXGIFactory2(flags, IID_PPV_ARGS(&m_Factory));
                if (FAILED(result) && flags != 0)
                {
                    Log::Warn("DXGI debug factory unavailable, retrying without debug flag: ", HResultToString(result));
                    result = CreateDXGIFactory2(0, IID_PPV_ARGS(&m_Factory));
                }

                if (FAILED(result))
                {
                    Log::Error("Could not create DXGI factory: ", HResultToString(result));
                    return false;
                }

                return true;
            }

            bool ChooseAdapter()
            {
                std::vector<ComPtr<IDXGIAdapter1>> nativeAdapters;
                std::vector<AdapterCandidate> candidates;

                const auto appendAdapter = [&](ComPtr<IDXGIAdapter1> adapter, bool includeSoftware)
                {
                    DXGI_ADAPTER_DESC1 description {};
                    if (!adapter || FAILED(adapter->GetDesc1(&description)))
                        return;
                    if (!includeSoftware && (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
                        return;

                    AdapterCandidate candidate;
                    QueryAdapterCandidate(adapter.Get(), description, candidate);
                    nativeAdapters.push_back(std::move(adapter));
                    candidates.push_back(std::move(candidate));
                };

                ComPtr<IDXGIFactory6> factory6;
                if (SUCCEEDED(m_Factory.As(&factory6)))
                {
                    for (UINT index = 0;; ++index)
                    {
                        ComPtr<IDXGIAdapter1> adapter;
                        const HRESULT enumerationResult = factory6->EnumAdapterByGpuPreference(
                            index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
                        if (enumerationResult == DXGI_ERROR_NOT_FOUND)
                            break;
                        if (FAILED(enumerationResult))
                        {
                            Log::Warn("DXGI high-performance adapter enumeration stopped: ", HResultToString(enumerationResult));
                            break;
                        }
                        appendAdapter(std::move(adapter), false);
                    }
                }
                else
                {
                    for (UINT index = 0;; ++index)
                    {
                        ComPtr<IDXGIAdapter1> adapter;
                        const HRESULT enumerationResult = m_Factory->EnumAdapters1(index, &adapter);
                        if (enumerationResult == DXGI_ERROR_NOT_FOUND)
                            break;
                        if (FAILED(enumerationResult))
                        {
                            Log::Warn("DXGI adapter enumeration stopped: ", HResultToString(enumerationResult));
                            break;
                        }
                        appendAdapter(std::move(adapter), false);
                    }
                }

                ComPtr<IDXGIAdapter> warpAdapter;
                const HRESULT warpResult = m_Factory->EnumWarpAdapter(IID_PPV_ARGS(&warpAdapter));
                if (SUCCEEDED(warpResult))
                {
                    ComPtr<IDXGIAdapter1> warpAdapter1;
                    if (SUCCEEDED(warpAdapter.As(&warpAdapter1)))
                        appendAdapter(std::move(warpAdapter1), true);
                }

                const CapabilityProfile profile = CreateBootstrapProfile();
                const AdapterSelectionResult selection = EvaluateAdapterCandidates(
                    profile,
                    candidates,
                    m_Description.PreferredAdapterName,
                    m_Description.RequirePreferredAdapter);
                m_AdapterCandidates = candidates;
                m_AdapterSelection = selection;
                for (const AdapterEvaluation& evaluation : selection.Evaluations)
                {
                    if (evaluation.CandidateIndex >= candidates.size())
                        continue;

                    const AdapterCandidate& candidate = candidates[evaluation.CandidateIndex];
                    if (evaluation.Accepted)
                    {
                        Log::Info("D3D12 adapter candidate accepted: ", candidate.Identity.Name,
                            " [", candidate.Identity.StableId, "] (score=", evaluation.Score, ")");
                    }
                    else
                    {
                        for (const std::string& reason : evaluation.RejectionReasons)
                            Log::Warn("D3D12 adapter candidate rejected: ", candidate.Identity.Name,
                                " [", candidate.Identity.StableId, "]; ", reason);
                    }

                    for (const std::string& fallback : evaluation.Fallbacks)
                        Log::Info("D3D12 adapter candidate fallback: ", candidate.Identity.Name, "; ", fallback);
                }

                if (!selection.HasSelection() || selection.SelectedIndex >= nativeAdapters.size())
                {
                    Log::Error("No graphics card has what the engine needs from Direct3D 12 (capability profile '", profile.Name, "')",
                        m_Description.RequirePreferredAdapter ? " with the name " + m_Description.PreferredAdapterName : std::string());
                    return false;
                }

                m_Adapter = nativeAdapters[selection.SelectedIndex];
                m_SelectedAdapterCandidate = candidates[selection.SelectedIndex];
                m_AdapterName = m_SelectedAdapterCandidate.Identity.Name;
                m_AdapterDriverVersion = m_SelectedAdapterCandidate.Identity.DriverVersion;
                m_AdapterVendorId = m_SelectedAdapterCandidate.Identity.VendorId;
                m_AdapterDeviceId = m_SelectedAdapterCandidate.Identity.DeviceId;
                m_AdapterDedicatedVideoMemoryBytes = m_SelectedAdapterCandidate.Identity.DedicatedVideoMemoryBytes;

                DXGI_ADAPTER_DESC1 selectedDescription {};
                if (FAILED(m_Adapter->GetDesc1(&selectedDescription)))
                {
                    Log::Error("Could not query the selected D3D12 adapter description");
                    return false;
                }
                m_AdapterFlags = selectedDescription.Flags;

                const AdapterEvaluation& selectedEvaluation = selection.Evaluations[selection.SelectedIndex];
                m_SelectionFallbacks = selectedEvaluation.Fallbacks;
                if (!m_Description.PreferredAdapterName.empty()
                    && m_AdapterName != m_Description.PreferredAdapterName
                    && m_SelectedAdapterCandidate.Identity.StableId != m_Description.PreferredAdapterName)
                {
                    m_SelectionFallbacks.emplace_back(
                        "Preferred adapter '" + m_Description.PreferredAdapterName
                        + "' was unavailable; selected '" + m_AdapterName + "'");
                }
                for (const std::string& fallback : m_SelectionFallbacks)
                    Log::Warn("Selected D3D12 adapter fallback: ", fallback);

                Log::Info("Selected D3D12 adapter for profile '", profile.Name, "': ", m_AdapterName,
                    " [", m_SelectedAdapterCandidate.Identity.StableId, "]");
                return true;
            }

            static CapabilityProfile CreateBootstrapProfile()
            {
                CapabilityProfile profile;
                profile.Name = "Phase 3 D3D12 Bootstrap V1";
                profile.MinimumApiMajor = 12;
                profile.MinimumApiMinor = 0;
                profile.MinimumTextureDimension2D = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
                profile.RequireGraphics = true;
                profile.RequirePresent = true;
                profile.RequireCompute = true;
                profile.RequireCopy = true;
                profile.AllowGraphicsQueueFallback = true;
                profile.RequireTimelineSynchronization = true;
                profile.AllowSoftwareAdapter = true;
                profile.RequiredFormats.push_back({
                    Format::R8G8B8A8Unorm,
                    FormatUsage::Sampled | FormatUsage::ColorAttachment
                        | FormatUsage::CopySource | FormatUsage::CopyDestination
                });
                profile.RequiredFormats.push_back({ Format::D32Float, FormatUsage::DepthStencil });
                profile.RequiredFormats.push_back({
                    Format::R16G16B16A16Float,
                    FormatUsage::Sampled | FormatUsage::ColorAttachment | FormatUsage::CopySource
                });
                return profile;
            }

            static bool ProbeQueue(ID3D12Device* device, D3D12_COMMAND_LIST_TYPE type)
            {
                D3D12_COMMAND_QUEUE_DESC description {};
                description.Type = type;
                ComPtr<ID3D12CommandQueue> queue;
                return SUCCEEDED(device->CreateCommandQueue(&description, IID_PPV_ARGS(&queue)));
            }

            static FormatCapability QueryFormatCapability(ID3D12Device* device, Format format, DXGI_FORMAT nativeFormat)
            {
                FormatCapability capability;
                capability.Value = format;
                capability.SampleCountMask = 0;

                D3D12_FEATURE_DATA_FORMAT_SUPPORT support {};
                support.Format = nativeFormat;
                if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))))
                    return capability;

                const bool texture2D = (support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) != 0;
                if ((support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE) != 0)
                    capability.Usages = capability.Usages | FormatUsage::Sampled;
                if ((support.Support1 & D3D12_FORMAT_SUPPORT1_RENDER_TARGET) != 0)
                    capability.Usages = capability.Usages | FormatUsage::ColorAttachment;
                if ((support.Support1 & D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL) != 0)
                    capability.Usages = capability.Usages | FormatUsage::DepthStencil;
                const UINT storageSupport = static_cast<UINT>(D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD)
                    | static_cast<UINT>(D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE);
                if ((static_cast<UINT>(support.Support2) & storageSupport) == storageSupport)
                    capability.Usages = capability.Usages | FormatUsage::Storage;
                if (texture2D)
                {
                    capability.Usages = capability.Usages | FormatUsage::CopySource | FormatUsage::CopyDestination;
                    capability.SampleCountMask = 1;
                    constexpr UINT attachments = static_cast<UINT>(D3D12_FORMAT_SUPPORT1_RENDER_TARGET)
                        | static_cast<UINT>(D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL);
                    for (const UINT samples : { 2u, 4u, 8u })
                    {
                        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels {};
                        levels.Format = nativeFormat;
                        levels.SampleCount = samples;
                        if ((static_cast<UINT>(support.Support1) & attachments) != 0
                            && SUCCEEDED(device->CheckFeatureSupport(
                                D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof(levels)))
                            && levels.NumQualityLevels > 0)
                            capability.SampleCountMask |= samples;
                    }
                }
                return capability;
            }

            static void QueryAdapterCandidate(
                IDXGIAdapter1* adapter,
                const DXGI_ADAPTER_DESC1& description,
                AdapterCandidate& candidate)
            {
                candidate.CandidateBackend = Backend::NVRHID3D12;
                candidate.Identity.Name = WideToUtf8(description.Description);
                std::ostringstream stableId;
                stableId << "dxgi-luid-" << std::hex << std::setfill('0')
                    << std::setw(8) << static_cast<u32>(description.AdapterLuid.HighPart)
                    << std::setw(8) << description.AdapterLuid.LowPart;
                candidate.Identity.StableId = stableId.str();
                candidate.Identity.VendorId = description.VendorId;
                candidate.Identity.DeviceId = description.DeviceId;
                candidate.Identity.DedicatedVideoMemoryBytes = static_cast<u64>(description.DedicatedVideoMemory);
                candidate.PerformanceScore = static_cast<std::int64_t>(description.DedicatedVideoMemory / (1024ull * 1024ull));

                LARGE_INTEGER driverVersion {};
                if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driverVersion)))
                {
                    candidate.Identity.DriverVersion = std::to_string(HIWORD(driverVersion.HighPart)) + "."
                        + std::to_string(LOWORD(driverVersion.HighPart)) + "."
                        + std::to_string(HIWORD(driverVersion.LowPart)) + "."
                        + std::to_string(LOWORD(driverVersion.LowPart));
                }

                ComPtr<ID3D12Device> probeDevice;
                if (FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&probeDevice))))
                    return;

                const D3D_FEATURE_LEVEL requestedLevels[] = {
                    D3D_FEATURE_LEVEL_12_1,
                    D3D_FEATURE_LEVEL_12_0,
                    D3D_FEATURE_LEVEL_11_1,
                    D3D_FEATURE_LEVEL_11_0
                };
                D3D12_FEATURE_DATA_FEATURE_LEVELS featureLevels {};
                featureLevels.NumFeatureLevels = static_cast<UINT>(sizeof(requestedLevels) / sizeof(requestedLevels[0]));
                featureLevels.pFeatureLevelsRequested = requestedLevels;
                if (SUCCEEDED(probeDevice->CheckFeatureSupport(
                    D3D12_FEATURE_FEATURE_LEVELS, &featureLevels, sizeof(featureLevels))))
                {
                    candidate.ApiMajor = featureLevels.MaxSupportedFeatureLevel >= D3D_FEATURE_LEVEL_12_0 ? 12u : 11u;
                    candidate.ApiMinor = featureLevels.MaxSupportedFeatureLevel >= D3D_FEATURE_LEVEL_12_1 ? 1u
                        : (featureLevels.MaxSupportedFeatureLevel >= D3D_FEATURE_LEVEL_11_1 ? 1u : 0u);
                }

                if ((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
                    candidate.Identity.Type = AdapterType::Software;
                else if ((description.Flags & DXGI_ADAPTER_FLAG_REMOTE) != 0)
                    candidate.Identity.Type = AdapterType::Virtual;
                else
                {
                    D3D12_FEATURE_DATA_ARCHITECTURE architecture {};
                    architecture.NodeIndex = 0;
                    candidate.Identity.Type = SUCCEEDED(probeDevice->CheckFeatureSupport(
                        D3D12_FEATURE_ARCHITECTURE, &architecture, sizeof(architecture))) && architecture.UMA
                        ? AdapterType::Integrated
                        : AdapterType::Discrete;
                }

                candidate.MaximumTextureDimension2D = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
                candidate.Queues.Graphics = ProbeQueue(probeDevice.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT);
                candidate.Queues.Compute = ProbeQueue(probeDevice.Get(), D3D12_COMMAND_LIST_TYPE_COMPUTE);
                candidate.Queues.Copy = ProbeQueue(probeDevice.Get(), D3D12_COMMAND_LIST_TYPE_COPY);
                candidate.Queues.Present = candidate.Queues.Graphics;
                candidate.Queues.DedicatedCompute = candidate.Queues.Compute;
                candidate.Queues.DedicatedCopy = candidate.Queues.Copy;

                ComPtr<ID3D12Fence> fence;
                candidate.TimelineSynchronization = SUCCEEDED(probeDevice->CreateFence(
                    0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
                candidate.Formats.push_back(QueryFormatCapability(
                    probeDevice.Get(), Format::R8G8B8A8Unorm, DXGI_FORMAT_R8G8B8A8_UNORM));
                candidate.Formats.push_back(QueryFormatCapability(
                    probeDevice.Get(), Format::R8G8B8A8UnormSrgb, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB));
                candidate.Formats.push_back(QueryFormatCapability(
                    probeDevice.Get(), Format::R11G11B10Float, DXGI_FORMAT_R11G11B10_FLOAT));
                candidate.Formats.push_back(QueryFormatCapability(
                    probeDevice.Get(), Format::R16G16B16A16Float, DXGI_FORMAT_R16G16B16A16_FLOAT));
                candidate.Formats.push_back(QueryFormatCapability(
                    probeDevice.Get(), Format::BC5Unorm, DXGI_FORMAT_BC5_UNORM));
                candidate.Formats.push_back(QueryFormatCapability(
                    probeDevice.Get(), Format::BC7Unorm, DXGI_FORMAT_BC7_UNORM));
                candidate.Formats.push_back(QueryFormatCapability(
                    probeDevice.Get(), Format::BC7UnormSrgb, DXGI_FORMAT_BC7_UNORM_SRGB));
                candidate.Formats.push_back(QueryFormatCapability(
                    probeDevice.Get(), Format::D32Float, DXGI_FORMAT_D32_FLOAT));
            }

            bool CreateNativeDevice()
            {
                const HRESULT result = D3D12CreateDevice(m_Adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&m_Device));
                if (FAILED(result))
                {
                    Log::Error("Could not create D3D12 device: ", HResultToString(result));
                    return false;
                }

                m_Device->SetName(L"Spiral D3D12 Device");
                return true;
            }

            bool CreateQueue(D3D12_COMMAND_LIST_TYPE type, const wchar_t* name, ID3D12CommandQueue** queue)
            {
                D3D12_COMMAND_QUEUE_DESC description {};
                description.Type = type;
                description.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
                description.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
                description.NodeMask = 0;

                const HRESULT result = m_Device->CreateCommandQueue(&description, IID_PPV_ARGS(queue));
                if (FAILED(result))
                {
                    Log::Error("Could not create D3D12 command queue: ", HResultToString(result));
                    return false;
                }

                (*queue)->SetName(name);
                return true;
            }

            bool CreateQueues()
            {
                if (!CreateQueue(D3D12_COMMAND_LIST_TYPE_DIRECT, L"Spiral Graphics Queue", &m_GraphicsQueue))
                    return false;

                if (m_SelectedAdapterCandidate.Queues.Compute && !m_Description.ForceGraphicsQueueFallback)
                {
                    if (!CreateQueue(D3D12_COMMAND_LIST_TYPE_COMPUTE, L"Spiral Compute Queue", &m_ComputeQueue))
                        return false;
                }
                else
                {
                    m_ComputeQueue = m_GraphicsQueue;
                }
                m_ComputeIndependent = m_ComputeQueue.Get() != m_GraphicsQueue.Get();

                if (m_SelectedAdapterCandidate.Queues.Copy && !m_Description.ForceGraphicsQueueFallback)
                {
                    if (!CreateQueue(D3D12_COMMAND_LIST_TYPE_COPY, L"Spiral Copy Queue", &m_CopyQueue))
                        return false;
                }
                else
                {
                    m_CopyQueue = m_GraphicsQueue;
                }
                m_CopyIndependent = m_CopyQueue.Get() != m_GraphicsQueue.Get();

                return true;
            }

            ID3D12CommandQueue* GetQueue(QueueType queueType) const
            {
                switch (queueType)
                {
                    case QueueType::Graphics: return m_GraphicsQueue.Get();
                    case QueueType::Compute: return m_ComputeQueue.Get();
                    case QueueType::Copy: return m_CopyQueue.Get();
                }

                return nullptr;
            }

            bool CreateNVRHIDevice()
            {
                nvrhi::d3d12::DeviceDesc description {};
                description.errorCB = &m_MessageCallback;
                description.pDevice = m_Device.Get();
                description.pGraphicsCommandQueue = m_GraphicsQueue.Get();
                description.pComputeCommandQueue = m_ComputeQueue.Get();
                description.pCopyCommandQueue = m_CopyQueue.Get();
                description.enableHeapDirectlyIndexed = false;
                description.enableEnhancedBarriers = false;

                nvrhi::d3d12::DeviceHandle nativeDevice = nvrhi::d3d12::createDevice(description);
                if (!nativeDevice.Get())
                {
                    Log::Error("Could not create NVRHI D3D12 device");
                    return false;
                }

                m_NVRHIDevice = nativeDevice;
                if (m_Description.EnableValidation)
                {
                    nvrhi::DeviceHandle validationDevice = nvrhi::validation::createValidationLayer(m_NVRHIDevice.Get());
                    if (validationDevice.Get())
                        m_NVRHIDevice = validationDevice;
                }

                return true;
            }

            bool CreateSubmissionFence()
            {
                for (QueueCompletion& completion : m_QueueCompletions)
                {
                    const HRESULT result = m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&completion.Fence));
                    if (FAILED(result))
                    {
                        Log::Error("Could not create D3D12 RHI submission fence: ", HResultToString(result));
                        return false;
                    }
                    completion.Event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
                    if (!completion.Event)
                    {
                        Log::Error("Could not create D3D12 RHI submission-fence event");
                        return false;
                    }
                }
                return true;
            }

            void QueryCapabilities()
            {
                UINT64 timestampFrequency = 0;
                m_GraphicsTimestampFrequency = m_GraphicsQueue
                    && SUCCEEDED(m_GraphicsQueue->GetTimestampFrequency(&timestampFrequency))
                    ? static_cast<u64>(timestampFrequency) : 0;
                m_Capabilities.ActiveBackend = Backend::NVRHID3D12;
                m_Capabilities.ProfileName = "Phase 3 D3D12 Bootstrap V1";
                m_Capabilities.Qualification = QualificationLevel::Bootstrap;
                m_Capabilities.Identity.Name = m_AdapterName;
                m_Capabilities.Identity.StableId = m_SelectedAdapterCandidate.Identity.StableId;
                m_Capabilities.Identity.DriverVersion = m_AdapterDriverVersion;
                m_Capabilities.Identity.VendorId = m_AdapterVendorId;
                m_Capabilities.Identity.DeviceId = m_AdapterDeviceId;
                m_Capabilities.Identity.DedicatedVideoMemoryBytes = m_AdapterDedicatedVideoMemoryBytes;
                m_Capabilities.Formats = m_SelectedAdapterCandidate.Formats;
                m_Capabilities.Fallbacks = m_SelectionFallbacks;
                m_Capabilities.AdapterCandidates = m_AdapterCandidates;
                m_Capabilities.AdapterSelection = m_AdapterSelection;
                m_Capabilities.MaximumReadOnlyTextureTableCapacity = std::min<u32>(
                    kMaximumReadOnlyTextureTableCapacity,
                    D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE);

                if ((m_AdapterFlags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
                {
                    m_Capabilities.Identity.Type = AdapterType::Software;
                    m_Capabilities.Fallbacks.emplace_back(
                        "No hardware adapter met the D3D12 bootstrap minimum; selected the WARP software adapter");
                }
                else if ((m_AdapterFlags & DXGI_ADAPTER_FLAG_REMOTE) != 0)
                    m_Capabilities.Identity.Type = AdapterType::Virtual;
                else
                {
                    D3D12_FEATURE_DATA_ARCHITECTURE architecture {};
                    architecture.NodeIndex = 0;
                    m_Capabilities.Identity.Type = SUCCEEDED(m_Device->CheckFeatureSupport(
                        D3D12_FEATURE_ARCHITECTURE, &architecture, sizeof(architecture))) && architecture.UMA
                        ? AdapterType::Integrated
                        : AdapterType::Discrete;
                }

                m_Capabilities.Queues.Graphics = m_GraphicsQueue.Get() != nullptr;
                m_Capabilities.Queues.Compute = m_ComputeQueue.Get() != nullptr;
                m_Capabilities.Queues.Copy = m_CopyQueue.Get() != nullptr;
                m_Capabilities.Queues.Present = m_GraphicsQueue.Get() != nullptr;
                m_Capabilities.Queues.DedicatedCompute = m_ComputeIndependent;
                m_Capabilities.Queues.DedicatedCopy = m_CopyIndependent;

                const bool rayTracingAdvertised =
                    m_NVRHIDevice->queryFeatureSupport(nvrhi::Feature::RayTracingAccelStruct)
                    && m_NVRHIDevice->queryFeatureSupport(nvrhi::Feature::RayTracingPipeline);
                const bool meshShadersAdvertised = m_NVRHIDevice->queryFeatureSupport(nvrhi::Feature::Meshlets);
                const bool neuralShadersAdvertised =
                    m_NVRHIDevice->queryFeatureSupport(nvrhi::Feature::CooperativeVectorInferencing);

                m_Capabilities.GetFeature(DeviceFeature::RayTracing) = MakeCapabilityState(
                    rayTracingAdvertised, false, false, false,
                    "Reported by NVRHI; no engine ray-tracing path is enabled or implemented");
                m_Capabilities.GetFeature(DeviceFeature::MeshShaders) = MakeCapabilityState(
                    meshShadersAdvertised, false, false, false,
                    "Reported by NVRHI; the renderer retains the future indexed-indirect baseline");
                m_Capabilities.GetFeature(DeviceFeature::WorkGraphs) = MakeCapabilityState(
                    false, false, false, false,
                    "Not queried or enabled by the Phase 3 D3D12 bootstrap profile");
                m_Capabilities.GetFeature(DeviceFeature::NeuralShaders) = MakeCapabilityState(
                    neuralShadersAdvertised, false, false, false,
                    "Reported by NVRHI; no engine neural-shader path is enabled or implemented");
                m_Capabilities.GetFeature(DeviceFeature::DebugMarkers) = MakeCapabilityState(
                    true, true, true, false,
                    "D3D12 command-list PIX events are implemented; external capture readability is qualified separately");
                m_Capabilities.GetFeature(DeviceFeature::Timestamps) = MakeCapabilityState(
                    m_GraphicsQueue != nullptr, m_GraphicsTimestampFrequency != 0, m_GraphicsTimestampFrequency != 0, false,
                    m_GraphicsTimestampFrequency == 0
                        ? "Selected D3D12 graphics queue did not expose a usable timestamp frequency"
                        : "Native D3D12 timestamp query heap/resolve/readback path is usable; graphics queue frequency="
                            + std::to_string(m_GraphicsTimestampFrequency) + " Hz; runtime exercise is reported separately");
                m_Capabilities.GetFeature(DeviceFeature::TimelineSynchronization) = MakeCapabilityState(
                    true, true, true, false,
                    "D3D12 fence synchronization backs synchronous RHI queue submission; runtime exercise is reported separately");
                m_Capabilities.GetFeature(DeviceFeature::BufferDeviceAddress) = MakeCapabilityState(
                    false, false, false, false,
                    "Not required or queried by the Phase 3 D3D12 bootstrap profile");
                m_Capabilities.GetFeature(DeviceFeature::PlacedResources) = MakeCapabilityState(
                    false, false, false, false,
                    "D3D12 placed-resource translation is not implemented by the backend-neutral RHI");
                m_Capabilities.GetFeature(DeviceFeature::AliasingBarriers) = MakeCapabilityState(
                    false, false, false, false,
                    "D3D12 alias-barrier translation is not implemented by the backend-neutral RHI");
                m_Capabilities.GetFeature(DeviceFeature::DescriptorIndexing) = MakeCapabilityState(
                    false, false, false, false,
                    "Native descriptor-indexing translation is not implemented by the backend-neutral RHI");
            }

        private:
            DeviceDescription m_Description;
            DeviceCapabilities m_Capabilities;
            NVRHIMessageCallback m_MessageCallback;
            // The layer belongs to the process, not to one device. Left on, it also watches the
            // D3D12 device a Vulkan driver makes for its swapchain, and ends the program there.
            // Declared before m_Device, so it is switched off after the device is gone.
            struct DebugLayer
            {
                bool Enabled = false;
                ~DebugLayer()
                {
                    ComPtr<ID3D12Debug4> debug;
                    if (Enabled && SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
                        debug->DisableDebugLayer();
                }
            };
            DebugLayer m_DebugLayer;
            std::string m_AdapterName = "Unknown Adapter";
            std::string m_AdapterDriverVersion;
            u32 m_AdapterVendorId = 0;
            u32 m_AdapterDeviceId = 0;
            u64 m_AdapterDedicatedVideoMemoryBytes = 0;
            u32 m_AdapterFlags = 0;
            AdapterCandidate m_SelectedAdapterCandidate;
            std::vector<std::string> m_SelectionFallbacks;
            std::vector<AdapterCandidate> m_AdapterCandidates;
            AdapterSelectionResult m_AdapterSelection;

            ComPtr<IDXGIFactory4> m_Factory;
            ComPtr<IDXGIAdapter1> m_Adapter;
            ComPtr<ID3D12Device> m_Device;
            ComPtr<ID3D12CommandQueue> m_GraphicsQueue;
            ComPtr<ID3D12CommandQueue> m_ComputeQueue;
            ComPtr<ID3D12CommandQueue> m_CopyQueue;
            bool m_ComputeIndependent = false;
            bool m_CopyIndependent = false;
            std::array<QueueCompletion, 3> m_QueueCompletions;
            u64 m_CompletionDeviceId = 0;
            const u64 m_ResourceOwnerId;
            TimestampQueryRetirementQueue m_TimestampRetirements;
            u64 m_GraphicsTimestampFrequency = 0;
            u64 m_NextCompletionSubmissionId = 1;
            // Completed historical submissions are implicit in this prefix. Failed
            // terminal submissions remain explicit so their public status is stable.
            u64 m_RetiredCompletionPrefix = 0;
            std::unordered_map<u64, CompletionEntry> m_CompletionEntries;
            std::unordered_set<u64> m_FailedCompletionEntries;
            BufferOwnershipTracker m_BufferOwnership;
            TextureOwnershipTracker m_TextureOwnership;
            nvrhi::DeviceHandle m_NVRHIDevice;
        };
    }
#endif

    Scope<Device> CreateNVRHID3D12Device(DeviceDescription description, NVRHIAdapterInfo& adapterInfo, NVRHID3D12NativeHandles* nativeHandles)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        Scope<NVRHID3D12Device> device = CreateScope<NVRHID3D12Device>(std::move(description));
        if (!device->Initialize(adapterInfo))
            return nullptr;

        if (nativeHandles)
            *nativeHandles = device->GetNativeHandles();

        return device;
#else
        (void)description;
        (void)adapterInfo;
        (void)nativeHandles;
        return nullptr;
#endif
    }

    u32 ReleaseNVRHID3D12Device(Scope<Device>& device, const NVRHID3D12NativeHandles& nativeHandles)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        auto* native = static_cast<ID3D12Device*>(nativeHandles.Device);
        native->AddRef();
        device.reset();
        return native->Release();
#else
        (void)nativeHandles;
        device.reset();
        return 0;
#endif
    }

    NVRHID3D12BufferNativeHandles GetNVRHID3D12BufferNativeHandles(Buffer& buffer)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        auto* nativeBuffer = dynamic_cast<NVRHID3D12Buffer*>(&buffer);
        if (!nativeBuffer)
            return {};

        NVRHID3D12BufferNativeHandles handles;
        handles.Resource = nativeBuffer->GetResource();
        return handles;
#else
        (void)buffer;
        return {};
#endif
    }

    NVRHID3D12TextureNativeHandles GetNVRHID3D12TextureNativeHandles(Texture& texture)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        auto* nativeTexture = dynamic_cast<NVRHID3D12Texture*>(&texture);
        if (!nativeTexture)
            return {};

        NVRHID3D12TextureNativeHandles handles;
        handles.Resource = nativeTexture->GetResource();
        return handles;
#else
        (void)texture;
        return {};
#endif
    }

    NVRHID3D12ShaderNativeHandles GetNVRHID3D12ShaderNativeHandles(Shader& shader)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        auto* nativeShader = dynamic_cast<NVRHID3D12Shader*>(&shader);
        if (!nativeShader)
            return {};

        NVRHID3D12ShaderNativeHandles handles;
        handles.Bytecode = nativeShader->GetBytecode();
        handles.BytecodeSize = nativeShader->GetBytecodeSize();
        return handles;
#else
        (void)shader;
        return {};
#endif
    }

    Scope<CommandList> WrapNVRHID3D12CommandList(QueueType queueType, void* nativeCommandList, void* nativeDevice, std::string_view debugName)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        auto* d3dCommandList = static_cast<ID3D12GraphicsCommandList*>(nativeCommandList);
        auto* d3dDevice = static_cast<ID3D12Device*>(nativeDevice);
        if (!d3dCommandList || !d3dDevice)
            return nullptr;

        return CreateScope<NVRHID3D12CommandList>(queueType, d3dCommandList, d3dDevice, std::string(debugName));
#else
        (void)queueType;
        (void)nativeCommandList;
        (void)nativeDevice;
        (void)debugName;
        return nullptr;
#endif
    }
}
