#include "Engine/Renderer/NVRHI/NVRHID3D12Presentation.h"

#include "Engine/Core/Application.h"
#include "Engine/Core/Log.h"
#include "Engine/Renderer/NVRHI/D3D12DebugMarkers.h"
#include "Engine/Renderer/NVRHI/NVRHID3D12ViewportSceneRenderer.h"

#if defined(GE_HAS_NVRHI_D3D12)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef GLFW_EXPOSE_NATIVE_WIN32
        #define GLFW_EXPOSE_NATIVE_WIN32
    #endif

    #include <Windows.h>
    #include <GLFW/glfw3.h>
    #include <GLFW/glfw3native.h>
    #include <dxgi1_6.h>
    #include <wrl/client.h>

    #include <directx/d3d12.h>
    #include <backends/imgui_impl_dx12.h>

    #include <array>
    #include <chrono>
    #include <deque>
    #include <filesystem>
    #include <fstream>
    #include <limits>
    #include <sstream>
    #include <stdexcept>
    #include <string>
    #include <unordered_map>
    #include <vector>
#endif

namespace Engine
{
#if defined(GE_HAS_NVRHI_D3D12)
    namespace
    {
        using Microsoft::WRL::ComPtr;

        constexpr u32 kFrameCount = 2;
        constexpr u32 kMaximumFrameLatency = 1;
        constexpr u32 kSrvDescriptorCount = 256;
        constexpr u32 kInvalidDescriptorIndex = std::numeric_limits<u32>::max();
        constexpr DXGI_FORMAT kSwapchainFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
        constexpr DXGI_SWAP_CHAIN_FLAG kBaseSwapchainFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

        const wchar_t* GetBackBufferName(u32 index)
        {
            switch (index)
            {
                case 0: return L"Spiral Swapchain Back Buffer 0";
                case 1: return L"Spiral Swapchain Back Buffer 1";
                default: return L"Spiral Swapchain Back Buffer";
            }
        }

        const wchar_t* GetCommandAllocatorName(u32 index)
        {
            switch (index)
            {
                case 0: return L"Spiral Presentation Command Allocator 0";
                case 1: return L"Spiral Presentation Command Allocator 1";
                default: return L"Spiral Presentation Command Allocator";
            }
        }

        std::string HResultToString(HRESULT result)
        {
            std::ostringstream stream;
            stream << "0x" << std::hex << std::uppercase << static_cast<unsigned long>(result);
            return stream.str();
        }

        D3D12_RESOURCE_BARRIER TransitionBarrier(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
        {
            D3D12_RESOURCE_BARRIER barrier {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
            barrier.Transition.pResource = resource;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = before;
            barrier.Transition.StateAfter = after;
            return barrier;
        }

        RHI::TextureUsage TextureUsageFlags(RHI::TextureUsage first, RHI::TextureUsage second, RHI::TextureUsage third = RHI::TextureUsage::None)
        {
            return static_cast<RHI::TextureUsage>(static_cast<u32>(first) | static_cast<u32>(second) | static_cast<u32>(third));
        }

        void WriteU16(std::ofstream& file, u16 value)
        {
            const char bytes[2] = {
                static_cast<char>(value & 0xFFu),
                static_cast<char>((value >> 8u) & 0xFFu)
            };
            file.write(bytes, sizeof(bytes));
        }

        void WriteU32(std::ofstream& file, u32 value)
        {
            const char bytes[4] = {
                static_cast<char>(value & 0xFFu),
                static_cast<char>((value >> 8u) & 0xFFu),
                static_cast<char>((value >> 16u) & 0xFFu),
                static_cast<char>((value >> 24u) & 0xFFu)
            };
            file.write(bytes, sizeof(bytes));
        }

        bool WriteBmp(const std::filesystem::path& path, const u8* rgbaPixels, u32 width, u32 height, u32 rowPitch)
        {
            if (!rgbaPixels || width == 0 || height == 0 || rowPitch < width * 4)
                return false;

            if (path.has_parent_path())
                std::filesystem::create_directories(path.parent_path());

            std::ofstream file(path, std::ios::binary);
            if (!file)
                return false;

            constexpr u32 fileHeaderSize = 14;
            constexpr u32 infoHeaderSize = 40;
            constexpr u32 bytesPerPixel = 4;
            const u32 imageSize = width * height * bytesPerPixel;
            const u32 fileSize = fileHeaderSize + infoHeaderSize + imageSize;

            file.put('B');
            file.put('M');
            WriteU32(file, fileSize);
            WriteU16(file, 0);
            WriteU16(file, 0);
            WriteU32(file, fileHeaderSize + infoHeaderSize);

            WriteU32(file, infoHeaderSize);
            WriteU32(file, width);
            WriteU32(file, static_cast<u32>(-static_cast<int>(height)));
            WriteU16(file, 1);
            WriteU16(file, bytesPerPixel * 8);
            WriteU32(file, 0);
            WriteU32(file, imageSize);
            WriteU32(file, 2835);
            WriteU32(file, 2835);
            WriteU32(file, 0);
            WriteU32(file, 0);

            std::vector<u8> bgraRow(width * bytesPerPixel);
            for (u32 y = 0; y < height; ++y)
            {
                const u8* sourceRow = rgbaPixels + static_cast<size_t>(y) * rowPitch;
                for (u32 x = 0; x < width; ++x)
                {
                    bgraRow[x * 4 + 0] = sourceRow[x * 4 + 2];
                    bgraRow[x * 4 + 1] = sourceRow[x * 4 + 1];
                    bgraRow[x * 4 + 2] = sourceRow[x * 4 + 0];
                    bgraRow[x * 4 + 3] = sourceRow[x * 4 + 3];
                }
                file.write(reinterpret_cast<const char*>(bgraRow.data()), static_cast<std::streamsize>(bgraRow.size()));
            }

            return file.good();
        }

        struct FrameContext
        {
            ComPtr<ID3D12CommandAllocator> CommandAllocator;
            u64 FenceValue = 0;
            u64 ApplicationFrameIndex = 0;
        };
    }

    struct NVRHID3D12Presentation::Impl
    {
        bool Initialize(void* nativeWindow, RHI::Device* rhiDevice, const RHI::NVRHID3D12NativeHandles& nativeHandles, u32 width, u32 height)
        {
            m_Window = static_cast<GLFWwindow*>(nativeWindow);
            m_RHIDevice = rhiDevice;
            m_Factory = static_cast<IDXGIFactory4*>(nativeHandles.Factory);
            m_Device = static_cast<ID3D12Device*>(nativeHandles.Device);
            m_GraphicsQueue = static_cast<ID3D12CommandQueue*>(nativeHandles.GraphicsQueue);

            if (!m_Window || !m_RHIDevice || !m_Factory || !m_Device || !m_GraphicsQueue)
            {
                Log::Error("D3D12 presentation received incomplete native handles");
                return false;
            }

            if (!CreateDescriptorHeaps())
                return false;

            if (!CreateSwapchain(width, height))
                return false;

            if (!CreateCommandObjects())
                return false;

            if (!CreateFence())
                return false;

            if (!m_ViewportSceneRenderer.Initialize(m_RHIDevice))
                return false;

            if (!InitializeImGui())
                return false;

            m_ImGuiInitialized = true;
            m_Initialized = true;
            Log::Info("D3D12 presentation initialized (", m_SwapchainWidth, "x", m_SwapchainHeight, ")");
            return true;
        }

        void Shutdown()
        {
            WaitIdle();
            m_InFlightSerials.clear();
            m_UiTextureSrvIndices.clear();
            if (m_ImGuiInitialized)
            {
                ImGui_ImplDX12_Shutdown();
                m_ImGuiInitialized = false;
            }
            ReleaseViewportTexture();
            m_ViewportSceneRenderer.Shutdown();
            ReleaseBackBuffers();

            if (m_FenceEvent)
            {
                CloseHandle(m_FenceEvent);
                m_FenceEvent = nullptr;
            }

            ReleaseFrameLatencyWaitableObject();

            m_CommandList.Reset();
            for (FrameContext& frame : m_Frames)
                frame.CommandAllocator.Reset();

            m_Swapchain.Reset();
            m_RtvHeap.Reset();
            m_DsvHeap.Reset();
            m_SrvHeap.Reset();
            m_SrvAllocated.clear();
            m_Fence.Reset();
            m_Window = nullptr;
            m_RHIDevice = nullptr;
            m_Factory = nullptr;
            m_Device = nullptr;
            m_GraphicsQueue = nullptr;
            m_Initialized = false;
        }

        bool IsInitialized() const
        {
            return m_Initialized;
        }

        const RendererPresentationTiming& GetTiming() const
        {
            return m_PresentationTiming;
        }

        void SetPresentationPolicy(PresentationPolicy policy)
        {
            m_Transition.Request(policy);
            m_RequestedPolicy = policy;
            m_PolicyDiagnostics.Requested = policy;
        }

        const RendererPresentationPolicyDiagnostics& GetPresentationPolicyDiagnostics() const { return m_PolicyDiagnostics; }

        void WaitForFrameLatency()
        {
            m_PresentationTiming.ApplicationFrameIndex.reset();
            m_PresentationTiming.WaitedForFrameLatency = false;
            m_PresentationTiming.FrameLatencyWaitMilliseconds = 0.0;
            m_PresentationTiming.PresentSucceeded = false;
            m_PresentationTiming.PresentMilliseconds = 0.0;

            if (!m_Initialized || !m_FrameLatencyWaitableObject)
                return;

            const auto waitStart = std::chrono::steady_clock::now();
            const DWORD waitResult = WaitForSingleObjectEx(m_FrameLatencyWaitableObject, 1000, FALSE);
            const auto waitEnd = std::chrono::steady_clock::now();
            m_PresentationTiming.WaitedForFrameLatency = waitResult == WAIT_OBJECT_0;
            m_PresentationTiming.FrameLatencyWaitMilliseconds = std::chrono::duration<double, std::milli>(waitEnd - waitStart).count();
            Renderer::RecordFrameWait(Renderer::GetLastFrameTiming().FrameIndex,
                RendererFrameWaitKind::MandatoryDxgiFrameLatency,
                waitResult == WAIT_OBJECT_0,
                m_PresentationTiming.FrameLatencyWaitMilliseconds);

            if (waitResult == WAIT_TIMEOUT)
                Log::Warn("D3D12 frame-latency wait timed out");
            else if (waitResult == WAIT_FAILED)
                Log::Error("D3D12 frame-latency wait failed: ", HResultToString(HRESULT_FROM_WIN32(GetLastError())));
        }

        void BeginImGuiFrame()
        {
            if (m_Initialized)
                ImGui_ImplDX12_NewFrame();
        }

        void RenderImGuiDrawData(ImDrawData* drawData, const ClearColor& clearColor, u32 width, u32 height)
        {
            if (!m_Initialized || !drawData || width == 0 || height == 0)
                return;

            if (!ResizeSwapchainIfNeeded(width, height))
                return;

            m_LastClearColor = clearColor;
            m_FrameIndex = m_Swapchain->GetCurrentBackBufferIndex();
            FrameContext& frame = m_Frames[m_FrameIndex];
            const ApplicationCommandLineArgs& args = Application::Get().GetSpecification().CommandLineArgs;
            const bool traceFrame = args.HasFlag("--renderer-frame-trace");
            const auto fenceWaitStart = traceFrame ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point {};
            WaitForFenceValue(frame.FenceValue);
            if (traceFrame)
                Renderer::RecordCpuPassTiming("D3D12 ImGui Frame Fence Wait",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - fenceWaitStart).count());
            if (frame.FenceValue != 0)
                Renderer::RecordGpuCompletionObservation(frame.ApplicationFrameIndex);
            frame.FenceValue = 0;

            HRESULT result = frame.CommandAllocator->Reset();
            if (FAILED(result))
            {
                Log::Error("Could not reset D3D12 command allocator: ", HResultToString(result));
                return;
            }

            result = m_CommandList->Reset(frame.CommandAllocator.Get(), nullptr);
            if (FAILED(result))
            {
                Log::Error("Could not reset D3D12 command list: ", HResultToString(result));
                return;
            }

            {
                ScopedD3D12Marker frameMarker(m_CommandList.Get(), "Spiral Editor Frame");

                {
                    ScopedD3D12Marker viewportMarker(m_CommandList.Get(), "Editor Viewport Texture");
                    const auto viewportStart = traceFrame ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point {};
                    if (!RenderViewportTexture(clearColor))
                    {
                        Log::Error("D3D12 viewport scene pass failed");
                        m_CommandList->Close();
                        return;
                    }
                    if (traceFrame)
                        Renderer::RecordCpuPassTiming("D3D12 Viewport RenderGraph CPU",
                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - viewportStart).count());
                }

                {
                    ScopedD3D12Marker backBufferMarker(m_CommandList.Get(), "Backbuffer Clear");
                    D3D12_RESOURCE_BARRIER presentToRender = TransitionBarrier(m_BackBuffers[m_FrameIndex].Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
                    m_CommandList->ResourceBarrier(1, &presentToRender);

                    const D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv = GetRtvCpuHandle(m_FrameIndex);
                    const float clear[4] = { 0.10f, 0.11f, 0.12f, 1.0f };
                    m_CommandList->OMSetRenderTargets(1, &backBufferRtv, FALSE, nullptr);
                    m_CommandList->ClearRenderTargetView(backBufferRtv, clear, 0, nullptr);
                }

                {
                    ScopedD3D12Marker imguiMarker(m_CommandList.Get(), "Editor ImGui");
                    ID3D12DescriptorHeap* heaps[] = { m_SrvHeap.Get() };
                    m_CommandList->SetDescriptorHeaps(1, heaps);
                    const auto imguiStart = traceFrame ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point {};
                    ImGui_ImplDX12_RenderDrawData(drawData, m_CommandList.Get());
                    if (traceFrame)
                        Renderer::RecordCpuPassTiming("D3D12 ImGui Command Recording",
                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - imguiStart).count());
                }

                D3D12_RESOURCE_BARRIER renderToPresent = TransitionBarrier(m_BackBuffers[m_FrameIndex].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
                m_CommandList->ResourceBarrier(1, &renderToPresent);
            }

            result = m_CommandList->Close();
            if (FAILED(result))
            {
                Log::Error("Could not close D3D12 command list: ", HResultToString(result));
                return;
            }

            ID3D12CommandList* commandLists[] = { m_CommandList.Get() };
            const FramePacingWaitResult pacing = Renderer::ApplySmoothFrametimeCandidate(SmoothFrametimeCandidate::SubmissionGate);
            const bool submissionGateActive = Renderer::GetLastFrameTiming().FramePacingPolicy.EffectiveMode == FramePacingMode::SmoothFrametime
                && Renderer::GetLastFrameTiming().FramePacingPolicy.Candidate == SmoothFrametimeCandidate::SubmissionGate;
            // Nothing runs between the pacer's release and the native submit;
            // the marker below is written once the submit has returned.
            m_GraphicsQueue->ExecuteCommandLists(1, commandLists);
            if (submissionGateActive)
            {
                Log::Info("SmoothFrametimeNativeV1 backend=D3D12 candidate=SubmissionGate control=pre-ExecuteCommandLists ",
                    "waitMs=", pacing.WaitMilliseconds, " missed=", pacing.DeadlineMissed ? "yes" : "no",
                    " frame=", Renderer::GetLastFrameTiming().FrameIndex);
            }
            Renderer::RecordFrameLifecyclePhase(Renderer::GetLastFrameTiming().FrameIndex, RendererFrameLifecyclePhase::RenderSubmission);

            const u64 applicationFrameIndex = Renderer::GetLastFrameTiming().FrameIndex;
            Renderer::RecordFrameLifecyclePhase(applicationFrameIndex, RendererFrameLifecyclePhase::PresentBegin);
            const auto presentStart = std::chrono::steady_clock::now();
            const UINT syncInterval = m_ActualPolicy == PresentationPolicy::TearingAllowed ? 0u : 1u;
            const UINT presentFlags = m_ActualPolicy == PresentationPolicy::TearingAllowed ? DXGI_PRESENT_ALLOW_TEARING : 0u;
            result = m_Swapchain->Present(syncInterval, presentFlags);
            const auto presentEnd = std::chrono::steady_clock::now();
            m_PresentationTiming.PresentMilliseconds = std::chrono::duration<double, std::milli>(presentEnd - presentStart).count();
            m_PresentationTiming.PresentSucceeded = SUCCEEDED(result);
            m_PresentationTiming.ApplicationFrameIndex = applicationFrameIndex;
            Renderer::RecordFrameLifecyclePhase(applicationFrameIndex, RendererFrameLifecyclePhase::PresentEnd);
            if (FAILED(result))
                Log::Error("D3D12 swapchain present failed: ", HResultToString(result));
            else
            {
                m_LastSuccessfulPresentGeneration = m_PresentationGeneration;
                m_PresentationTiming.SwapchainGeneration = m_PresentationGeneration;
                m_PresentationTiming.LastSuccessfulPresentGeneration = m_LastSuccessfulPresentGeneration;
                m_PolicyDiagnostics.LastSuccessfulPresentGeneration = m_LastSuccessfulPresentGeneration;
                m_PolicyDiagnostics.LastSuccessfulPresentApplicationFrame = applicationFrameIndex;
            }

            const u64 fenceValue = ++m_LastFenceValue;
            result = m_GraphicsQueue->Signal(m_Fence.Get(), fenceValue);
            if (FAILED(result))
                throw std::runtime_error("Could not signal D3D12 fence: " + HResultToString(result));
            frame.FenceValue = fenceValue;
            frame.ApplicationFrameIndex = applicationFrameIndex;
            m_InFlightSerials.push_back({ ++m_SubmittedSerial, fenceValue });
        }

        bool PrepareViewportTexture(u32 width, u32 height)
        {
            if (!m_Initialized || width == 0 || height == 0)
                return false;

            if (m_ViewportTexture && m_ViewportWidth == width && m_ViewportHeight == height)
                return true;

            WaitIdle();
            ReleaseViewportTexture();

            RHI::TextureDescription viewportTextureDesc;
            viewportTextureDesc.DebugName = "Editor Viewport Texture";
            viewportTextureDesc.Extent = { width, height };
            viewportTextureDesc.TextureFormat = RHI::Format::R8G8B8A8Unorm;
            viewportTextureDesc.Usage = TextureUsageFlags(RHI::TextureUsage::ShaderResource, RHI::TextureUsage::RenderTarget, RHI::TextureUsage::CopySource);
            viewportTextureDesc.InitialState = RHI::ResourceState::ShaderResource;
            m_ViewportTexture = m_RHIDevice->CreateTexture(viewportTextureDesc);
            if (!m_ViewportTexture)
            {
                Log::Error("Could not create viewport texture through RHI");
                return false;
            }

            const RHI::NVRHID3D12TextureNativeHandles viewportHandles = RHI::GetNVRHID3D12TextureNativeHandles(*m_ViewportTexture);
            m_ViewportTextureResource = static_cast<ID3D12Resource*>(viewportHandles.Resource);
            if (!m_ViewportTextureResource)
            {
                Log::Error("RHI viewport texture did not expose a D3D12 resource");
                ReleaseViewportTexture();
                return false;
            }

            m_ViewportState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            m_Device->CreateRenderTargetView(m_ViewportTextureResource, nullptr, GetRtvCpuHandle(kFrameCount));

            D3D12_CPU_DESCRIPTOR_HANDLE srvCpu {};
            D3D12_GPU_DESCRIPTOR_HANDLE srvGpu {};
            if (!AllocateSrvDescriptor(&srvCpu, &srvGpu, &m_ViewportSrvIndex))
            {
                Log::Error("Could not allocate SRV descriptor for viewport texture");
                ReleaseViewportTexture();
                return false;
            }

            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc {};
            srvDesc.Format = kSwapchainFormat;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MostDetailedMip = 0;
            srvDesc.Texture2D.MipLevels = 1;
            srvDesc.Texture2D.PlaneSlice = 0;
            srvDesc.Texture2D.ResourceMinLODClamp = 0.0f;
            m_Device->CreateShaderResourceView(m_ViewportTextureResource, &srvDesc, srvCpu);

            m_ViewportTextureId = srvGpu.ptr;
            m_ViewportWidth = width;
            m_ViewportHeight = height;

            if (!CreateViewportDepthTexture(width, height))
            {
                ReleaseViewportTexture();
                return false;
            }

            return true;
        }

        u64 GetViewportTextureId() const
        {
            return m_ViewportTextureId;
        }

        u64 RegisterUiTexture(RHI::Texture& texture)
        {
            if (!m_Initialized || !m_ImGuiInitialized)
                return 0;
            const RHI::NVRHID3D12TextureNativeHandles handles = RHI::GetNVRHID3D12TextureNativeHandles(texture);
            auto* resource = static_cast<ID3D12Resource*>(handles.Resource);
            if (!resource)
                return 0;

            D3D12_CPU_DESCRIPTOR_HANDLE srvCpu {};
            D3D12_GPU_DESCRIPTOR_HANDLE srvGpu {};
            u32 srvIndex = kInvalidDescriptorIndex;
            if (!AllocateSrvDescriptor(&srvCpu, &srvGpu, &srvIndex))
                return 0;

            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc {};
            srvDesc.Format = kSwapchainFormat;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MostDetailedMip = 0;
            srvDesc.Texture2D.MipLevels = 1;
            srvDesc.Texture2D.PlaneSlice = 0;
            srvDesc.Texture2D.ResourceMinLODClamp = 0.0f;
            m_Device->CreateShaderResourceView(resource, &srvDesc, srvCpu);
            m_UiTextureSrvIndices[srvGpu.ptr] = srvIndex;
            return srvGpu.ptr;
        }

        void UnregisterUiTexture(u64 imGuiId)
        {
            const auto found = m_UiTextureSrvIndices.find(imGuiId);
            if (found == m_UiTextureSrvIndices.end())
                return;
            FreeSrvDescriptor(found->second);
            m_UiTextureSrvIndices.erase(found);
        }

        u64 GetSubmittedSerial() const
        {
            return m_SubmittedSerial;
        }

        u64 PollCompletedPresentationSerial()
        {
            const u64 completedFence = m_Fence ? m_Fence->GetCompletedValue() : std::numeric_limits<u64>::max();
            while (!m_InFlightSerials.empty() && m_InFlightSerials.front().second <= completedFence)
            {
                m_CompletedSerial = m_InFlightSerials.front().first;
                m_InFlightSerials.pop_front();
            }
            return m_CompletedSerial;
        }

        bool CaptureViewportToFile(std::string_view path)
        {
            if (!m_Initialized || !m_ViewportTextureResource || m_ViewportWidth == 0 || m_ViewportHeight == 0)
            {
                Log::Warn("Viewport capture requested before the viewport texture exists");
                return false;
            }

            if (path.empty())
            {
                Log::Warn("Viewport capture requested with an empty output path");
                return false;
            }

            WaitIdle();

            D3D12_RESOURCE_DESC viewportDesc = m_ViewportTextureResource->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint {};
            UINT rowCount = 0;
            UINT64 rowSizeBytes = 0;
            UINT64 readbackSizeBytes = 0;
            m_Device->GetCopyableFootprints(&viewportDesc, 0, 1, 0, &footprint, &rowCount, &rowSizeBytes, &readbackSizeBytes);

            RHI::BufferDescription readbackBufferDesc;
            readbackBufferDesc.DebugName = "Editor Viewport Capture Readback";
            readbackBufferDesc.SizeBytes = static_cast<u64>(readbackSizeBytes);
            readbackBufferDesc.Usage = RHI::BufferUsage::CopyDest;
            readbackBufferDesc.CpuAccess = RHI::BufferCpuAccess::Read;
            readbackBufferDesc.InitialState = RHI::ResourceState::CopyDest;
            Scope<RHI::Buffer> readbackBuffer = m_RHIDevice->CreateBuffer(readbackBufferDesc);
            if (!readbackBuffer)
            {
                Log::Error("Could not create viewport capture readback buffer through RHI");
                return false;
            }

            const RHI::NVRHID3D12BufferNativeHandles readbackHandles = RHI::GetNVRHID3D12BufferNativeHandles(*readbackBuffer);
            ID3D12Resource* readbackResource = static_cast<ID3D12Resource*>(readbackHandles.Resource);
            if (!readbackResource)
            {
                Log::Error("RHI viewport capture readback buffer did not expose a D3D12 resource");
                return false;
            }

            FrameContext& frame = m_Frames[0];
            HRESULT result = frame.CommandAllocator->Reset();
            if (FAILED(result))
            {
                Log::Error("Could not reset D3D12 command allocator for viewport capture: ", HResultToString(result));
                return false;
            }

            result = m_CommandList->Reset(frame.CommandAllocator.Get(), nullptr);
            if (FAILED(result))
            {
                Log::Error("Could not reset D3D12 command list for viewport capture: ", HResultToString(result));
                return false;
            }

            {
                ScopedD3D12Marker captureMarker(m_CommandList.Get(), "Viewport Capture Readback");

                {
                    ScopedD3D12Marker viewportMarker(m_CommandList.Get(), "Capture Viewport Texture Refresh");
                    if (!m_ViewportSceneRenderer.Render(
                        *m_ViewportTexture,
                        *m_ViewportDepthTexture,
                        m_ViewportWidth,
                        m_ViewportHeight,
                        0,
                        m_LastClearColor))
                    {
                        Log::Error("D3D12 viewport scene pass failed during capture");
                        m_CommandList->Close();
                        return false;
                    }
                }

                ScopedD3D12Marker copyMarker(m_CommandList.Get(), "Copy Viewport To Readback Buffer");
                const D3D12_RESOURCE_STATES previousState = m_ViewportState;
                if (m_ViewportState != D3D12_RESOURCE_STATE_COPY_SOURCE)
                {
                    D3D12_RESOURCE_BARRIER barrier = TransitionBarrier(m_ViewportTextureResource, m_ViewportState, D3D12_RESOURCE_STATE_COPY_SOURCE);
                    m_CommandList->ResourceBarrier(1, &barrier);
                    m_ViewportState = D3D12_RESOURCE_STATE_COPY_SOURCE;
                }

                D3D12_TEXTURE_COPY_LOCATION source {};
                source.pResource = m_ViewportTextureResource;
                source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                source.SubresourceIndex = 0;

                D3D12_TEXTURE_COPY_LOCATION destination {};
                destination.pResource = readbackResource;
                destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                destination.PlacedFootprint = footprint;

                m_CommandList->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);

                if (previousState != D3D12_RESOURCE_STATE_COPY_SOURCE)
                {
                    D3D12_RESOURCE_BARRIER barrier = TransitionBarrier(m_ViewportTextureResource, D3D12_RESOURCE_STATE_COPY_SOURCE, previousState);
                    m_CommandList->ResourceBarrier(1, &barrier);
                    m_ViewportState = previousState;
                }
            }

            result = m_CommandList->Close();
            if (FAILED(result))
            {
                Log::Error("Could not close D3D12 command list for viewport capture: ", HResultToString(result));
                return false;
            }

            ID3D12CommandList* commandLists[] = { m_CommandList.Get() };
            m_GraphicsQueue->ExecuteCommandLists(1, commandLists);

            const u64 fenceValue = ++m_LastFenceValue;
            result = m_GraphicsQueue->Signal(m_Fence.Get(), fenceValue);
            if (FAILED(result))
            {
                Log::Error("Could not signal D3D12 fence for viewport capture: ", HResultToString(result));
                return false;
            }
            WaitForFenceValue(fenceValue);

            void* mappedData = readbackBuffer->Map();
            if (!mappedData)
            {
                Log::Error("Could not map viewport capture readback buffer");
                return false;
            }

            const std::filesystem::path outputPath { std::string(path) };
            const auto* pixelData = static_cast<const u8*>(mappedData) + footprint.Offset;
            const bool written = WriteBmp(outputPath, pixelData, m_ViewportWidth, m_ViewportHeight, footprint.Footprint.RowPitch);
            readbackBuffer->Unmap();

            if (written)
                Log::Info("Viewport capture saved: ", outputPath.string());
            else
                Log::Error("Could not write viewport capture: ", outputPath.string());

            return written;
        }

        bool ApplyPendingPresentationPolicyForCurrentFramebuffer()
        {
            int width = 0;
            int height = 0;
            if (m_Initialized)
                glfwGetFramebufferSize(m_Window, &width, &height);
            switch (DecidePendingPolicyApplication(m_Initialized, m_Transition.IsPending(), width, height))
            {
                case PendingPolicyDecision::Failed:
                    return false;
                case PendingPolicyDecision::NothingPending:
                case PendingPolicyDecision::DeferUntilDrawable:
                    return true;
                case PendingPolicyDecision::Apply:
                    break;
            }
            return ApplyPendingPresentationPolicy(static_cast<u32>(width), static_cast<u32>(height));
        }

    private:
        bool CreateDescriptorHeaps()
        {
            D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc {};
            rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            rtvHeapDesc.NumDescriptors = kFrameCount + 1;
            rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

            HRESULT result = m_Device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&m_RtvHeap));
            if (FAILED(result))
            {
                Log::Error("Could not create D3D12 RTV heap: ", HResultToString(result));
                return false;
            }

            m_RtvHeap->SetName(L"Spiral RTV Descriptor Heap");
            m_RtvDescriptorSize = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

            D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc {};
            dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
            dsvHeapDesc.NumDescriptors = 1;
            dsvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

            result = m_Device->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&m_DsvHeap));
            if (FAILED(result))
            {
                Log::Error("Could not create D3D12 DSV heap: ", HResultToString(result));
                return false;
            }

            m_DsvHeap->SetName(L"Spiral DSV Descriptor Heap");

            D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc {};
            srvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            srvHeapDesc.NumDescriptors = kSrvDescriptorCount;
            srvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

            result = m_Device->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&m_SrvHeap));
            if (FAILED(result))
            {
                Log::Error("Could not create D3D12 SRV heap: ", HResultToString(result));
                return false;
            }

            m_SrvHeap->SetName(L"Spiral Shader Visible SRV Descriptor Heap");
            m_SrvDescriptorSize = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            m_SrvAllocated.assign(kSrvDescriptorCount, false);
            return true;
        }

        bool CreateSwapchain(u32 width, u32 height)
        {
            HWND hwnd = glfwGetWin32Window(m_Window);
            if (!hwnd)
            {
                Log::Error("Could not query Win32 window handle for D3D12 swapchain");
                return false;
            }

            DXGI_SWAP_CHAIN_DESC1 swapchainDesc {};
            swapchainDesc.Width = width;
            swapchainDesc.Height = height;
            swapchainDesc.Format = kSwapchainFormat;
            swapchainDesc.Stereo = FALSE;
            swapchainDesc.SampleDesc.Count = 1;
            swapchainDesc.SampleDesc.Quality = 0;
            swapchainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            swapchainDesc.BufferCount = kFrameCount;
            swapchainDesc.Scaling = DXGI_SCALING_STRETCH;
            swapchainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            swapchainDesc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
            const bool allowTearing = m_RequestedPolicy == PresentationPolicy::TearingAllowed && m_WindowTearingEligible && IsFactoryTearingSupported();
            swapchainDesc.Flags = allowTearing ? static_cast<DXGI_SWAP_CHAIN_FLAG>(kBaseSwapchainFlags | DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) : kBaseSwapchainFlags;

            ComPtr<IDXGISwapChain1> swapchain1;
            HRESULT result = m_Factory->CreateSwapChainForHwnd(m_GraphicsQueue, hwnd, &swapchainDesc, nullptr, nullptr, &swapchain1);
            if (FAILED(result))
            {
                Log::Error("Could not create D3D12 swapchain: ", HResultToString(result));
                return false;
            }

            m_Factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

            result = swapchain1.As(&m_Swapchain);
            if (FAILED(result))
            {
                Log::Error("Could not query IDXGISwapChain3: ", HResultToString(result));
                return false;
            }

            m_SwapchainWidth = width;
            m_SwapchainHeight = height;
            m_FrameIndex = m_Swapchain->GetCurrentBackBufferIndex();
            if (!ConfigureFrameLatencyWaitableObject())
                return false;
            if (!CreateBackBufferViews())
                return false;
            CommitPresentationPolicy(allowTearing, allowTearing ? "none" :
                (m_RequestedPolicy == PresentationPolicy::TearingAllowed ? "TearingAllowed requested; capability/window unavailable, selected synchronized" : "none"));
            return true;
        }

        bool ConfigureFrameLatencyWaitableObject()
        {
            HRESULT result = m_Swapchain->SetMaximumFrameLatency(kMaximumFrameLatency);
            if (FAILED(result))
            {
                Log::Error("Could not configure D3D12 swapchain frame latency: ", HResultToString(result));
                return false;
            }

            m_FrameLatencyWaitableObject = m_Swapchain->GetFrameLatencyWaitableObject();
            if (!m_FrameLatencyWaitableObject)
            {
                Log::Error("Could not get D3D12 swapchain frame-latency waitable object");
                return false;
            }

            m_PresentationTiming.UsesWaitableSwapchain = true;
            m_PresentationTiming.MaximumFrameLatency = kMaximumFrameLatency;
            return true;
        }

        void ReleaseFrameLatencyWaitableObject()
        {
            if (m_FrameLatencyWaitableObject)
            {
                CloseHandle(m_FrameLatencyWaitableObject);
                m_FrameLatencyWaitableObject = nullptr;
            }

            m_PresentationTiming.UsesWaitableSwapchain = false;
            m_PresentationTiming.MaximumFrameLatency = 0;
        }

        bool CreateBackBufferViews()
        {
            for (u32 index = 0; index < kFrameCount; ++index)
            {
                HRESULT result = m_Swapchain->GetBuffer(index, IID_PPV_ARGS(&m_BackBuffers[index]));
                if (FAILED(result))
                {
                    Log::Error("Could not get D3D12 swapchain back buffer: ", HResultToString(result));
                    return false;
                }

                m_BackBuffers[index]->SetName(GetBackBufferName(index));
                m_Device->CreateRenderTargetView(m_BackBuffers[index].Get(), nullptr, GetRtvCpuHandle(index));
            }

            return true;
        }

        void ReleaseBackBuffers()
        {
            for (ComPtr<ID3D12Resource>& backBuffer : m_BackBuffers)
                backBuffer.Reset();
        }

        bool CreateCommandObjects()
        {
            for (u32 index = 0; index < kFrameCount; ++index)
            {
                FrameContext& frame = m_Frames[index];
                HRESULT result = m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&frame.CommandAllocator));
                if (FAILED(result))
                {
                    Log::Error("Could not create D3D12 command allocator: ", HResultToString(result));
                    return false;
                }

                frame.CommandAllocator->SetName(GetCommandAllocatorName(index));
            }

            HRESULT result = m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_Frames[0].CommandAllocator.Get(), nullptr, IID_PPV_ARGS(&m_CommandList));
            if (FAILED(result))
            {
                Log::Error("Could not create D3D12 command list: ", HResultToString(result));
                return false;
            }

            m_CommandList->SetName(L"Spiral Presentation Command List");
            m_CommandList->Close();
            return true;
        }

        bool CreateFence()
        {
            HRESULT result = m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_Fence));
            if (FAILED(result))
            {
                Log::Error("Could not create D3D12 presentation fence: ", HResultToString(result));
                return false;
            }

            m_Fence->SetName(L"Spiral Presentation Fence");

            m_FenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
            if (!m_FenceEvent)
            {
                Log::Error("Could not create D3D12 fence event");
                return false;
            }

            return true;
        }

        bool InitializeImGui()
        {
            ImGui_ImplDX12_InitInfo initInfo;
            initInfo.Device = m_Device;
            initInfo.CommandQueue = m_GraphicsQueue;
            initInfo.NumFramesInFlight = static_cast<int>(kFrameCount);
            initInfo.RTVFormat = kSwapchainFormat;
            initInfo.DSVFormat = DXGI_FORMAT_UNKNOWN;
            initInfo.UserData = this;
            initInfo.SrvDescriptorHeap = m_SrvHeap.Get();
            initInfo.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu)
            {
                auto* self = static_cast<Impl*>(info->UserData);
                if (!self->AllocateSrvDescriptor(outCpu, outGpu, nullptr))
                {
                    outCpu->ptr = 0;
                    outGpu->ptr = 0;
                }
            };
            initInfo.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE gpu)
            {
                auto* self = static_cast<Impl*>(info->UserData);
                self->FreeSrvDescriptor(cpu, gpu);
            };

            if (!ImGui_ImplDX12_Init(&initInfo))
            {
                Log::Error("Could not initialize ImGui DX12 backend");
                return false;
            }

            return true;
        }

        bool ResizeSwapchainIfNeeded(u32 width, u32 height)
        {
            if (width == m_SwapchainWidth && height == m_SwapchainHeight)
                return true;

            WaitIdle();
            ReleaseBackBuffers();
            ReleaseFrameLatencyWaitableObject();

            const DXGI_SWAP_CHAIN_FLAG flags = m_ActualPolicy == PresentationPolicy::TearingAllowed
                ? static_cast<DXGI_SWAP_CHAIN_FLAG>(kBaseSwapchainFlags | DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) : kBaseSwapchainFlags;
            HRESULT result = m_Swapchain->ResizeBuffers(kFrameCount, width, height, kSwapchainFormat, flags);
            if (FAILED(result))
            {
                Log::Error("Could not resize D3D12 swapchain: ", HResultToString(result));
                return false;
            }

            m_SwapchainWidth = width;
            m_SwapchainHeight = height;
            m_FrameIndex = m_Swapchain->GetCurrentBackBufferIndex();
            if (!ConfigureFrameLatencyWaitableObject())
                return false;
            return CreateBackBufferViews();
        }

        bool IsFactoryTearingSupported()
        {
            if (m_FactoryTearingCapabilityKnown)
                return m_FactoryTearingSupported;
            m_FactoryTearingCapabilityKnown = true;
            ComPtr<IDXGIFactory5> factory5;
            BOOL supported = FALSE;
            m_FactoryTearingSupported = SUCCEEDED(m_Factory->QueryInterface(IID_PPV_ARGS(&factory5)))
                && SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &supported, sizeof(supported))) && supported;
            return m_FactoryTearingSupported;
        }

        bool IsTearingAllowedForWindow()
        {
            if (!IsFactoryTearingSupported())
                return false;
            BOOL fullscreen = FALSE;
            return m_Swapchain && SUCCEEDED(m_Swapchain->GetFullscreenState(&fullscreen, nullptr)) && !fullscreen;
        }

        void CommitPresentationPolicy(bool tearing, std::string reason)
        {
            m_ActualPolicy = tearing ? PresentationPolicy::TearingAllowed : PresentationPolicy::Synchronized;
            m_PolicyDiagnostics.Backend = "NVRHI D3D12";
            m_PolicyDiagnostics.Requested = m_RequestedPolicy;
            m_PolicyDiagnostics.Capability = IsFactoryTearingSupported() ? "allow-tearing-supported" : "allow-tearing-unsupported";
            m_PolicyDiagnostics.Actual = tearing ? PresentationActualMode::D3D12TearingAllowed : PresentationActualMode::D3D12Synchronized;
            m_PolicyDiagnostics.FallbackReason = std::move(reason);
            m_PolicyDiagnostics.SyncInterval = tearing ? 0 : 1;
            m_PolicyDiagnostics.PresentAllowsTearing = tearing;
            m_PolicyDiagnostics.SwapchainGeneration = ++m_PresentationGeneration;
            m_PolicyDiagnostics.EffectiveApplicationFrame = Renderer::GetLastFrameTiming().FrameIndex;
            m_Transition.Commit();
            if (!m_SuppressPolicyMarker)
                Log::Info("PresentationPolicyV1 backend=D3D12 requested=", ToString(m_PolicyDiagnostics.Requested),
                    " capability=", m_PolicyDiagnostics.Capability, " actual=", ToString(m_PolicyDiagnostics.Actual),
                    " fallback=", m_PolicyDiagnostics.FallbackReason, " generation=", m_PolicyDiagnostics.SwapchainGeneration,
                    " effectiveFrame=", m_PolicyDiagnostics.EffectiveApplicationFrame);
        }

        bool ApplyPendingPresentationPolicy(u32 width, u32 height)
        {
            if (!m_Transition.IsPending())
                return true;
            const PresentationPolicy desired = m_RequestedPolicy;
            const PresentationPolicy prior = m_ActualPolicy;
            // The old chain is the sole truthful source for fullscreen/window
            // eligibility. This engine does not support exclusive fullscreen
            // transitions, so defer tearing there rather than guessing after
            // reset or creating a forced-windowed replacement.
            m_WindowTearingEligible = IsTearingAllowedForWindow();
            WaitIdle();
            ReleaseBackBuffers();
            ReleaseFrameLatencyWaitableObject();
            m_Swapchain.Reset();
            if (CreateSwapchain(width, height))
                return true;
            // Creation has consumed the old chain; restore the known-good mode
            // before publishing a fallback. Never report the failed request actual.
            m_RequestedPolicy = prior;
            ReleaseBackBuffers();
            ReleaseFrameLatencyWaitableObject();
            m_Swapchain.Reset();
            m_SuppressPolicyMarker = true;
            const bool restored = CreateSwapchain(width, height);
            m_SuppressPolicyMarker = false;
            m_RequestedPolicy = desired;
            m_PolicyDiagnostics.Requested = desired;
            if (restored)
            {
                // CreateSwapchain committed the temporary prior request. Restore
                // the desired request as the applied fallback and publish one
                // final, truthful marker for this transaction.
                m_PolicyDiagnostics.Requested = desired;
                m_PolicyDiagnostics.FallbackReason = "requested-recreation-failed-restored-prior-mode";
                m_PolicyDiagnostics.EffectiveApplicationFrame = Renderer::GetLastFrameTiming().FrameIndex;
                m_Transition.Request(desired);
                m_Transition.Commit();
                Log::Info("PresentationPolicyV1 backend=D3D12 requested=", ToString(m_PolicyDiagnostics.Requested),
                    " capability=", m_PolicyDiagnostics.Capability, " actual=", ToString(m_PolicyDiagnostics.Actual),
                    " fallback=", m_PolicyDiagnostics.FallbackReason, " generation=", m_PolicyDiagnostics.SwapchainGeneration,
                    " effectiveFrame=", m_PolicyDiagnostics.EffectiveApplicationFrame);
                return true;
            }
            m_PolicyDiagnostics.Actual = PresentationActualMode::Unavailable;
            m_PolicyDiagnostics.FallbackReason = "requested-and-restore-recreation-failed";
            m_PolicyDiagnostics.EffectiveApplicationFrame = Renderer::GetLastFrameTiming().FrameIndex;
            Log::Error("PresentationPolicyV1 backend=D3D12 requested=", ToString(m_PolicyDiagnostics.Requested),
                " capability=", m_PolicyDiagnostics.Capability, " actual=Unavailable fallback=", m_PolicyDiagnostics.FallbackReason,
                " generation=", m_PolicyDiagnostics.SwapchainGeneration, " effectiveFrame=", m_PolicyDiagnostics.EffectiveApplicationFrame);
            return false;
        }

        bool CreateViewportDepthTexture(u32 width, u32 height)
        {
            RHI::TextureDescription depthTextureDesc;
            depthTextureDesc.DebugName = "Editor Viewport Depth Texture";
            depthTextureDesc.Extent = { width, height };
            depthTextureDesc.TextureFormat = RHI::Format::D32Float;
            // The Scene debug overlay samples this depth after the raster pass.
            depthTextureDesc.Usage = static_cast<RHI::TextureUsage>(
                static_cast<u32>(RHI::TextureUsage::DepthStencil)
                | static_cast<u32>(RHI::TextureUsage::ShaderResource));
            depthTextureDesc.InitialState = RHI::ResourceState::DepthWrite;
            m_ViewportDepthTexture = m_RHIDevice->CreateTexture(depthTextureDesc);
            if (!m_ViewportDepthTexture)
            {
                Log::Error("Could not create viewport depth texture through RHI");
                return false;
            }

            const RHI::NVRHID3D12TextureNativeHandles depthHandles = RHI::GetNVRHID3D12TextureNativeHandles(*m_ViewportDepthTexture);
            m_ViewportDepthTextureResource = static_cast<ID3D12Resource*>(depthHandles.Resource);
            if (!m_ViewportDepthTextureResource)
            {
                Log::Error("RHI viewport depth texture did not expose a D3D12 resource");
                return false;
            }

            // The resource is typeless because it is also sampled, so the view must name the format.
            D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc {};
            dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
            dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
            m_Device->CreateDepthStencilView(m_ViewportDepthTextureResource, &dsvDesc, GetDsvCpuHandle());
            return true;
        }

        bool RenderViewportTexture(const ClearColor& clearColor)
        {
            if (!m_ViewportTextureResource || !m_ViewportDepthTextureResource)
                return true;

            return m_ViewportSceneRenderer.Render(
                *m_ViewportTexture,
                *m_ViewportDepthTexture,
                m_ViewportWidth,
                m_ViewportHeight,
                m_FrameIndex,
                clearColor);
        }

        void ReleaseViewportTexture()
        {
            if (m_ViewportSrvIndex != kInvalidDescriptorIndex)
            {
                FreeSrvDescriptor(m_ViewportSrvIndex);
                m_ViewportSrvIndex = kInvalidDescriptorIndex;
            }

            m_ViewportTexture.reset();
            m_ViewportDepthTexture.reset();
            m_ViewportTextureResource = nullptr;
            m_ViewportDepthTextureResource = nullptr;
            m_ViewportTextureId = 0;
            m_ViewportWidth = 0;
            m_ViewportHeight = 0;
            m_ViewportState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        }

        bool AllocateSrvDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu, u32* outIndex)
        {
            for (u32 index = 0; index < kSrvDescriptorCount; ++index)
            {
                if (m_SrvAllocated[index])
                    continue;

                m_SrvAllocated[index] = true;
                if (outIndex)
                    *outIndex = index;

                *outCpu = GetSrvCpuHandle(index);
                *outGpu = GetSrvGpuHandle(index);
                return true;
            }

            return false;
        }

        void FreeSrvDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE gpu)
        {
            (void)gpu;
            if (!m_SrvHeap || cpu.ptr == 0)
                return;

            const size_t offset = static_cast<size_t>(cpu.ptr - m_SrvHeap->GetCPUDescriptorHandleForHeapStart().ptr);
            const u32 index = static_cast<u32>(offset / m_SrvDescriptorSize);
            FreeSrvDescriptor(index);
        }

        void FreeSrvDescriptor(u32 index)
        {
            if (index < m_SrvAllocated.size())
                m_SrvAllocated[index] = false;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE GetRtvCpuHandle(u32 index) const
        {
            D3D12_CPU_DESCRIPTOR_HANDLE handle = m_RtvHeap->GetCPUDescriptorHandleForHeapStart();
            handle.ptr += static_cast<SIZE_T>(index) * m_RtvDescriptorSize;
            return handle;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE GetDsvCpuHandle() const
        {
            return m_DsvHeap->GetCPUDescriptorHandleForHeapStart();
        }

        D3D12_CPU_DESCRIPTOR_HANDLE GetSrvCpuHandle(u32 index) const
        {
            D3D12_CPU_DESCRIPTOR_HANDLE handle = m_SrvHeap->GetCPUDescriptorHandleForHeapStart();
            handle.ptr += static_cast<SIZE_T>(index) * m_SrvDescriptorSize;
            return handle;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE GetSrvGpuHandle(u32 index) const
        {
            D3D12_GPU_DESCRIPTOR_HANDLE handle = m_SrvHeap->GetGPUDescriptorHandleForHeapStart();
            handle.ptr += static_cast<UINT64>(index) * m_SrvDescriptorSize;
            return handle;
        }

        void WaitForFenceValue(u64 fenceValue)
        {
            if (!fenceValue || !m_Fence)
                return;

            if (m_Fence->GetCompletedValue() >= fenceValue)
                return;

            m_Fence->SetEventOnCompletion(fenceValue, m_FenceEvent);
            WaitForSingleObject(m_FenceEvent, INFINITE);
        }

        void WaitIdle()
        {
            if (!m_GraphicsQueue || !m_Fence || !m_FenceEvent)
                return;

            const u64 fenceValue = ++m_LastFenceValue;
            if (SUCCEEDED(m_GraphicsQueue->Signal(m_Fence.Get(), fenceValue)))
                WaitForFenceValue(fenceValue);

            for (FrameContext& frame : m_Frames)
                frame.FenceValue = 0;
        }

    private:
        bool m_Initialized = false;
        bool m_ImGuiInitialized = false;
        GLFWwindow* m_Window = nullptr;
        RHI::Device* m_RHIDevice = nullptr;
        IDXGIFactory4* m_Factory = nullptr;
        ID3D12Device* m_Device = nullptr;
        ID3D12CommandQueue* m_GraphicsQueue = nullptr;

        ComPtr<IDXGISwapChain3> m_Swapchain;
        std::array<ComPtr<ID3D12Resource>, kFrameCount> m_BackBuffers;
        std::array<FrameContext, kFrameCount> m_Frames;
        ComPtr<ID3D12GraphicsCommandList> m_CommandList;
        ComPtr<ID3D12DescriptorHeap> m_RtvHeap;
        ComPtr<ID3D12DescriptorHeap> m_DsvHeap;
        ComPtr<ID3D12DescriptorHeap> m_SrvHeap;
        ComPtr<ID3D12Fence> m_Fence;
        NVRHID3D12ViewportSceneRenderer m_ViewportSceneRenderer;
        HANDLE m_FenceEvent = nullptr;
        HANDLE m_FrameLatencyWaitableObject = nullptr;

        std::vector<bool> m_SrvAllocated;
        u32 m_RtvDescriptorSize = 0;
        u32 m_SrvDescriptorSize = 0;
        u32 m_FrameIndex = 0;
        u32 m_SwapchainWidth = 0;
        u32 m_SwapchainHeight = 0;
        u64 m_LastFenceValue = 0;
        RendererPresentationTiming m_PresentationTiming;
        PresentationPolicy m_RequestedPolicy = PresentationPolicy::Synchronized;
        PresentationPolicy m_ActualPolicy = PresentationPolicy::Synchronized;
        PresentationPolicyTransitionState m_Transition;
        RendererPresentationPolicyDiagnostics m_PolicyDiagnostics;
        u64 m_PresentationGeneration = 0;
        u64 m_LastSuccessfulPresentGeneration = 0;
        bool m_FactoryTearingCapabilityKnown = false;
        bool m_FactoryTearingSupported = false;
        bool m_WindowTearingEligible = true;
        bool m_SuppressPolicyMarker = false;

        Scope<RHI::Texture> m_ViewportTexture;
        Scope<RHI::Texture> m_ViewportDepthTexture;
        ID3D12Resource* m_ViewportTextureResource = nullptr;
        ID3D12Resource* m_ViewportDepthTextureResource = nullptr;
        D3D12_RESOURCE_STATES m_ViewportState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        u32 m_ViewportWidth = 0;
        u32 m_ViewportHeight = 0;
        u32 m_ViewportSrvIndex = kInvalidDescriptorIndex;
        u64 m_ViewportTextureId = 0;
        ClearColor m_LastClearColor;
        u64 m_SubmittedSerial = 0;
        u64 m_CompletedSerial = 0;
        // ImGui draw submissions (serial, fence value) not yet observed complete.
        std::deque<std::pair<u64, u64>> m_InFlightSerials;
        std::unordered_map<u64, u32> m_UiTextureSrvIndices;
    };
#else
    struct NVRHID3D12Presentation::Impl
    {
    };
#endif

    NVRHID3D12Presentation::NVRHID3D12Presentation()
        : m_Impl(CreateScope<Impl>())
    {
    }

    NVRHID3D12Presentation::~NVRHID3D12Presentation()
    {
        Shutdown();
    }

    bool NVRHID3D12Presentation::Initialize(void* nativeWindow, RHI::Device* rhiDevice, const RHI::NVRHID3D12NativeHandles& nativeHandles, u32 width, u32 height)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        return m_Impl->Initialize(nativeWindow, rhiDevice, nativeHandles, width, height);
#else
        (void)nativeWindow;
        (void)rhiDevice;
        (void)nativeHandles;
        (void)width;
        (void)height;
        return false;
#endif
    }

    void NVRHID3D12Presentation::Shutdown()
    {
#if defined(GE_HAS_NVRHI_D3D12)
        m_Impl->Shutdown();
#endif
    }

    bool NVRHID3D12Presentation::IsInitialized() const
    {
#if defined(GE_HAS_NVRHI_D3D12)
        return m_Impl->IsInitialized();
#else
        return false;
#endif
    }

    void NVRHID3D12Presentation::WaitForFrameLatency()
    {
#if defined(GE_HAS_NVRHI_D3D12)
        m_Impl->WaitForFrameLatency();
#endif
    }

    bool NVRHID3D12Presentation::ApplyPendingPresentationPolicy()
    {
#if defined(GE_HAS_NVRHI_D3D12)
        if (!m_Impl->ApplyPendingPresentationPolicyForCurrentFramebuffer())
            throw std::runtime_error("D3D12 presentation-policy transition could not restore a valid swapchain");
        return true;
#else
        return false;
#endif
    }

    void NVRHID3D12Presentation::BeginImGuiFrame()
    {
#if defined(GE_HAS_NVRHI_D3D12)
        m_Impl->BeginImGuiFrame();
#endif
    }

    void NVRHID3D12Presentation::RenderImGuiDrawData(ImDrawData* drawData, const ClearColor& clearColor, u32 width, u32 height)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        m_Impl->RenderImGuiDrawData(drawData, clearColor, width, height);
#else
        (void)drawData;
        (void)clearColor;
        (void)width;
        (void)height;
#endif
    }

    bool NVRHID3D12Presentation::PrepareViewportTexture(u32 width, u32 height)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        return m_Impl->PrepareViewportTexture(width, height);
#else
        (void)width;
        (void)height;
        return false;
#endif
    }

    u64 NVRHID3D12Presentation::GetViewportTextureId() const
    {
#if defined(GE_HAS_NVRHI_D3D12)
        return m_Impl->GetViewportTextureId();
#else
        return 0;
#endif
    }

    u64 NVRHID3D12Presentation::RegisterUiTexture(RHI::Texture& texture)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        return m_Impl->RegisterUiTexture(texture);
#else
        (void)texture;
        return 0;
#endif
    }

    void NVRHID3D12Presentation::UnregisterUiTexture(u64 imGuiId)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        m_Impl->UnregisterUiTexture(imGuiId);
#else
        (void)imGuiId;
#endif
    }

    u64 NVRHID3D12Presentation::GetSubmittedPresentationSerial() const
    {
#if defined(GE_HAS_NVRHI_D3D12)
        return m_Impl->GetSubmittedSerial();
#else
        return 0;
#endif
    }

    u64 NVRHID3D12Presentation::PollCompletedPresentationSerial()
    {
#if defined(GE_HAS_NVRHI_D3D12)
        return m_Impl->PollCompletedPresentationSerial();
#else
        return 0;
#endif
    }

    bool NVRHID3D12Presentation::CaptureViewportToFile(std::string_view path)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        return m_Impl->CaptureViewportToFile(path);
#else
        (void)path;
        return false;
#endif
    }

    const RendererPresentationTiming& NVRHID3D12Presentation::GetTiming() const
    {
#if defined(GE_HAS_NVRHI_D3D12)
        return m_Impl->GetTiming();
#else
        static const RendererPresentationTiming timing;
        return timing;
#endif
    }

    void NVRHID3D12Presentation::SetPresentationPolicy(PresentationPolicy policy)
    {
#if defined(GE_HAS_NVRHI_D3D12)
        m_Impl->SetPresentationPolicy(policy);
#else
        (void)policy;
#endif
    }

    const RendererPresentationPolicyDiagnostics& NVRHID3D12Presentation::GetPresentationPolicyDiagnostics() const
    {
#if defined(GE_HAS_NVRHI_D3D12)
        return m_Impl->GetPresentationPolicyDiagnostics();
#else
        static const RendererPresentationPolicyDiagnostics diagnostics;
        return diagnostics;
#endif
    }
}
