#pragma once

#include "Engine/Core/Base.h"
#include "Engine/RHI/Device.h"
#include "Engine/RHI/NVRHI/NVRHIAdapter.h"

namespace Engine::RHI
{
    enum class NVRHID3D12BufferOwnershipBarrier
    {
        None,
        PortableStateTransition
    };

    constexpr NVRHID3D12BufferOwnershipBarrier GetNVRHID3D12BufferOwnershipBarrier(BufferOwnershipOperationType operation)
    {
        return operation == BufferOwnershipOperationType::Release
            ? NVRHID3D12BufferOwnershipBarrier::None
            : NVRHID3D12BufferOwnershipBarrier::PortableStateTransition;
    }
    using NVRHID3D12TextureOwnershipBarrier = NVRHID3D12BufferOwnershipBarrier;
    constexpr NVRHID3D12TextureOwnershipBarrier GetNVRHID3D12TextureOwnershipBarrier(TextureOwnershipOperationType operation)
    {
        return operation == TextureOwnershipOperationType::Release
            ? NVRHID3D12TextureOwnershipBarrier::None
            : NVRHID3D12TextureOwnershipBarrier::PortableStateTransition;
    }

    struct NVRHID3D12NativeHandles
    {
        void* Factory = nullptr;
        void* Device = nullptr;
        void* GraphicsQueue = nullptr;
        void* ComputeQueue = nullptr;
        void* CopyQueue = nullptr;
        void* NVRHIDevice = nullptr;
    };

    struct NVRHID3D12BufferNativeHandles
    {
        void* Resource = nullptr;
    };

    struct NVRHID3D12TextureNativeHandles
    {
        void* Resource = nullptr;
    };

    struct NVRHID3D12ShaderNativeHandles
    {
        const void* Bytecode = nullptr;
        u64 BytecodeSize = 0;
    };

    Scope<Device> CreateNVRHID3D12Device(DeviceDescription description, NVRHIAdapterInfo& adapterInfo, NVRHID3D12NativeHandles* nativeHandles = nullptr);
    // Ends the device and returns how many references to the native one are left. Every
    // D3D12 object holds its device, so a count above zero is a leak.
    u32 ReleaseNVRHID3D12Device(Scope<Device>& device, const NVRHID3D12NativeHandles& nativeHandles);
    NVRHID3D12BufferNativeHandles GetNVRHID3D12BufferNativeHandles(Buffer& buffer);
    NVRHID3D12TextureNativeHandles GetNVRHID3D12TextureNativeHandles(Texture& texture);
    NVRHID3D12ShaderNativeHandles GetNVRHID3D12ShaderNativeHandles(Shader& shader);
    Scope<CommandList> WrapNVRHID3D12CommandList(QueueType queueType, void* nativeCommandList, void* nativeDevice, std::string_view debugName);
}
