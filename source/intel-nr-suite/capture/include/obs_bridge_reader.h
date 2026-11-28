#pragma once

#include "obs_bridge_protocol.h"
#include "duplicate_filter.h"

#include <d3d11_1.h>
#include <d3d11_4.h>
#include <d3d10.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

using Microsoft::WRL::ComPtr;
using namespace xess_obs_bridge;

struct ObsBridgeFrame {
    ID3D12Resource* resource = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    ID3D12Fence* producer_fence = nullptr;
    UINT64 producer_fence_value = 0;
    LONG64 generation = 0;
    uint64_t qpc_timestamp = 0;
    uint64_t source_tick = 0;
    LONG slot = -1;
};

// Stock OBS publishes D3D11 keyed-mutex textures, not a D3D12 fence.  Never
// open those handles on D3D12: IDXGIKeyedMutex is a D3D11 protocol and D3D12
// has no corresponding AcquireSync/ReleaseSync operation.  The adapter below
// acquires the OBS slot on D3D11, copies it once to a private typed RGBA8
// texture, signals a shared fence, and releases OBS immediately.  D3D12 only
// opens/reads the private texture after waiting on that fence.  A second shared
// fence protects reuse of each private slot.  Frame bytes remain GPU-only;
// metadata and timing remain CPU-visible by design.
class ObsBridgeReader {
public:
    ~ObsBridgeReader() { close(); }
    void diagnostic_target(HWND hwnd) { target_hwnd_=hwnd;GetWindowThreadProcessId(hwnd,&target_pid_); }

    void configure(optihost::DuplicateMode mode, optihost::CaptureLog log) {
        duplicates_.Configure(mode, log);
    }
    bool connect(DWORD obs_pid, ID3D12Device* d3d12, IDXGIAdapter1* adapter,
                 LUID expected_luid, std::string& error) {
        producer_pid_=obs_pid;
        if (!d3d12 || !adapter || !obs_pid) { error = "obs_bridge_args"; return false; }
        const std::wstring pipe_name = L"\\\\.\\pipe\\xess-obs-bridge-" +
                                       std::to_wstring(obs_pid);
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::seconds(15);
        while (std::chrono::steady_clock::now() < deadline) {
            if (WaitNamedPipeW(pipe_name.c_str(), 250)) {
                pipe_ = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE,
                                    0, nullptr, OPEN_EXISTING, 0, nullptr);
                if (pipe_ != INVALID_HANDLE_VALUE) break;
            }
            Sleep(25);
        }
        if (pipe_ == INVALID_HANDLE_VALUE) {
            error = "obs_bridge_pipe_timeout";
            return false;
        }
        Hello hello{kHelloMagic, kProtocolVersion, GetCurrentProcessId(), 0};
        if (!write_exact(&hello, sizeof(hello)) ||
            !read_exact(&welcome_, sizeof(welcome_)) ||
            welcome_.magic != kWelcomeMagic || welcome_.version != kProtocolVersion ||
            welcome_.ring_slots != kRingSlots) {
            error = "obs_bridge_handshake";
            close();
            return false;
        }
        if (!welcome_.width || !welcome_.height ||
            !is_bridge_format(welcome_.dxgi_format)) {
            error = "obs_bridge_format_unsupported=" +
                    std::to_string(welcome_.dxgi_format);
            close();
            return false;
        }
        if (std::memcmp(&expected_luid, &welcome_.adapter_luid, sizeof(LUID)) != 0) {
            error = "obs_bridge_host_luid_mismatch";
            close();
            return false;
        }
        width_ = welcome_.width;
        height_ = welcome_.height;
        private_format_ = is_bgra8_format(welcome_.dxgi_format)
            ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;

        DXGI_ADAPTER_DESC1 requested_desc{};
        if (FAILED(adapter->GetDesc1(&requested_desc)) ||
            std::memcmp(&requested_desc.AdapterLuid, &expected_luid, sizeof(LUID)) != 0) {
            error = "obs_bridge_requested_luid_mismatch";
            close();
            return false;
        }
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1,
                                             D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL selected{};
        const HRESULT create_hr = D3D11CreateDevice(
            adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, ARRAYSIZE(levels),
            D3D11_SDK_VERSION, &d3d11_, &selected, &d3d11_context_);
        if (FAILED(create_hr) || !d3d11_) {
            error = "obs_bridge_d3d11_create=" + hex_hr(create_hr);
            close();
            return false;
        }
        ComPtr<IDXGIDevice> dxgi_device;
        ComPtr<IDXGIAdapter> actual_adapter;
        DXGI_ADAPTER_DESC actual_desc{};
        if (FAILED(d3d11_.As(&dxgi_device)) ||
            FAILED(dxgi_device->GetAdapter(&actual_adapter)) ||
            FAILED(actual_adapter->GetDesc(&actual_desc)) ||
            std::memcmp(&actual_desc.AdapterLuid, &welcome_.adapter_luid, sizeof(LUID)) != 0) {
            error = "obs_bridge_d3d11_luid_mismatch";
            close();
            return false;
        }
        ComPtr<ID3D11Device1> device1;
        if (FAILED(d3d11_.As(&device1))) {
            error = "obs_bridge_d3d11_device1";
            close();
            return false;
        }
        if (FAILED(d3d11_.As(&d3d11_device5_)) ||
            FAILED(d3d11_context_.As(&d3d11_context4_))) {
            error = "obs_bridge_d3d11_fence_interfaces";
            close();
            return false;
        }
        // Match the WGC shared-fence adapter's D3D11 setup.  The OBS
        // texture is opened from another process, and Intel's runtime uses
        // the multithread-protected context for cross-device shared writes.
        ComPtr<ID3D10Multithread> multithread;
        if (SUCCEEDED(d3d11_context_.As(&multithread)))
            multithread->SetMultithreadProtected(TRUE);
        // Create the private shared surfaces before opening OBS's
        // cross-process handles.  This ordering matches the standalone WGC
        // bridge and isolates resource creation from any state the external
        // keyed-mutex import may establish in the Intel D3D11 runtime.
        for (UINT i = 0; i < kRingSlots; ++i) {
            if (!create_intermediate(d3d12, i, error)) {
                close();
                return false;
            }
        }
        for (UINT i = 0; i < kRingSlots; ++i) {
            // The OBS handle is opened only on D3D11.  It is intentionally
            // never passed to ID3D12Device::OpenSharedHandle.
            const HANDLE handle = reinterpret_cast<HANDLE>(welcome_.shared_handle[i]);
            if (!handle || FAILED(device1->OpenSharedResource1(
                                    handle, IID_PPV_ARGS(&textures_[i]))) ||
                FAILED(textures_[i].As(&mutexes_[i]))) {
                error = "obs_bridge_shared_open_d3d11=" + std::to_string(i);
                close();
                return false;
            }
            D3D11_TEXTURE2D_DESC desc{};
            textures_[i]->GetDesc(&desc);
            if (desc.Width != width_ || desc.Height != height_ ||
                static_cast<uint32_t>(desc.Format) != welcome_.dxgi_format ||
                !is_bridge_format(static_cast<uint32_t>(desc.Format))) {
                error = "obs_bridge_texture_mismatch";
                close();
                return false;
            }
        }
        if (!create_shared_fences(d3d12, error)) {
            close();
            return false;
        }
        metadata_mapping_ = OpenFileMappingW(FILE_MAP_READ, FALSE,
                                              welcome_.metadata_name);
        if (!metadata_mapping_ ||
            !(metadata_ = static_cast<Metadata *>(MapViewOfFile(
                metadata_mapping_, FILE_MAP_READ, 0, 0, sizeof(Metadata))))) {
            error = "obs_bridge_metadata_open";
            close();
            return false;
        }
        if (metadata_->magic != kMetadataMagic || metadata_->version != kProtocolVersion) {
            error = "obs_bridge_metadata_invalid";
            close();
            return false;
        }
        frame_event_ = OpenEventW(SYNCHRONIZE, FALSE, welcome_.frame_event_name);
        if (!frame_event_) {
            error = "obs_bridge_event_open=" + hex_win32(GetLastError());
            close();
            return false;
        }
        connected_ = true;
        std::fprintf(stderr,
                     "[obs-bridge] connected size=%ux%u fmt=%u LUID=%08lX:%08lX\n",
                     width_, height_, welcome_.dxgi_format,
                     static_cast<unsigned long>(welcome_.adapter_luid.HighPart),
                     static_cast<unsigned long>(welcome_.adapter_luid.LowPart));
        return true;
    }

    bool next(ObsBridgeFrame& out, DWORD timeout_ms, std::string& error) {
        out = {};
        if (!connected_ || !metadata_) { error = "obs_bridge_not_connected"; return false; }
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(timeout_ms);
        bool first_poll = true;
        while (first_poll || std::chrono::steady_clock::now() < deadline) {
            first_poll = false;
            if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, nullptr, nullptr)) {
                error = "obs_bridge_pipe_disconnected=" + hex_win32(GetLastError());
                return false;
            }
            MetadataSnapshot snapshot{};
            if (!read_snapshot(snapshot)) { SwitchToThread(); continue; }
            // Ring recreation resets generation. Check dimensions first so a
            // resized ring cannot masquerade as an old frame until catch-up.
            if (snapshot.width != width_ || snapshot.height != height_ ||
                snapshot.dxgi_format != welcome_.dxgi_format) {
                log_metadata_change("dimensions_or_format",snapshot);
                error = "obs_bridge_input_resize_or_format_change";
                return false;
            }
            // A same-size recreation can reset generation without changing
            // the descriptor. Never keep waiting on handles from the old ring.
            // ABI remains v1/76 bytes; a real epoch is a separate future change.
            if(snapshot.generation<last_generation_){
                log_metadata_change("generation_rewound",snapshot);
                error="obs_bridge_generation_rewound";return false;
            }
            if (snapshot.generation <= last_generation_) {
                if (!timeout_ms) break;
                const auto remain = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now()).count();
                WaitForSingleObject(frame_event_, static_cast<DWORD>(
                    std::min<int64_t>(5, std::max<int64_t>(1, remain))));
                continue;
            }
            if (snapshot.slot < 0 || snapshot.slot >= static_cast<LONG>(kRingSlots)) {
                error = "obs_bridge_slot_invalid";
                return false;
            }
            MetadataSnapshot verify{};
            if (!read_snapshot(verify) || verify.sequence != snapshot.sequence ||
                verify.generation != snapshot.generation || verify.slot != snapshot.slot ||
                verify.width != snapshot.width || verify.height != snapshot.height ||
                verify.dxgi_format != snapshot.dxgi_format ||
                verify.qpc_timestamp != snapshot.qpc_timestamp ||
                verify.source_tick != snapshot.source_tick)
                continue;
            const HRESULT mutex_hr = mutexes_[snapshot.slot]->AcquireSync(1, 100);
            if (mutex_hr == WAIT_TIMEOUT) continue;
            if (FAILED(mutex_hr)) {
                error = "obs_bridge_mutex_acquire=" + hex_hr(mutex_hr);
                return false;
            }
            const UINT slot = static_cast<UINT>(snapshot.slot);
            held_slot_ = static_cast<LONG>(slot);
            held_generation_ = snapshot.generation;
            if (!duplicates_.Accept(d3d11_.Get(), d3d11_context_.Get(), textures_[slot].Get())) {
                const HRESULT release_hr = mutexes_[slot]->ReleaseSync(0);
                held_slot_ = -1; held_generation_ = 0;
                last_generation_ = snapshot.generation;
                error = SUCCEEDED(release_hr) ? "obs_bridge_duplicate" : "obs_bridge_mutex_release=" + hex_hr(release_hr);
                return false;
            }
            // A D3D12 queue may still be sampling this private slot from the
            // previous publication.  Queue a D3D11-side wait before copying;
            // this is GPU synchronization and does not block the CPU on frame
            // bytes or map/read back a resource.
            if (reuse_values_[slot]) {
                const HRESULT wait_hr = d3d11_context4_->Wait(
                    reuse_fence11_.Get(), reuse_values_[slot]);
                if (FAILED(wait_hr)) {
                    mutexes_[slot]->ReleaseSync(0);
                    error = "obs_bridge_reuse_wait=" + hex_hr(wait_hr);
                    return false;
                }
            }
            if (intermediate_mutexes_[slot]) {
                const HRESULT private_acquire =
                    intermediate_mutexes_[slot]->AcquireSync(0, 100);
                if (private_acquire == WAIT_TIMEOUT) {
                    mutexes_[slot]->ReleaseSync(0);
                    continue;
                }
                if (FAILED(private_acquire)) {
                    mutexes_[slot]->ReleaseSync(0);
                    error = "obs_bridge_intermediate_acquire=" +
                            hex_hr(private_acquire);
                    return false;
                }
            }
            // Use the same explicit full-subresource copy form as the
            // validated WGC shared-fence adapter. It remains one GPU copy;
            // the private destination is guarded by its keyed capability
            // and shared producer fence before D3D12 consumes it.
            d3d11_context_->CopySubresourceRegion(
                intermediate11_[slot].Get(), 0, 0, 0, 0,
                textures_[slot].Get(), 0, nullptr);
            // Release the private D3D11 keyed capability before queuing the
            // cross-API producer signal. This ordering matches the proven
            // WGC shared-fence adapter; D3D12 never calls the key protocol.
            const HRESULT private_release = intermediate_mutexes_[slot]
                ? intermediate_mutexes_[slot]->ReleaseSync(0) : S_OK;
            const UINT64 producer_value = ++producer_fence_value_;
            const HRESULT signal_hr = d3d11_context4_->Signal(
                producer_fence11_.Get(), producer_value);
            // The signal is ordered after the copy and key release. D3D12
            // observes this transfer only through the shared producer fence.
            d3d11_context_->Flush();
            const HRESULT release_hr = mutexes_[slot]->ReleaseSync(0);
            if (SUCCEEDED(release_hr)) {
                held_slot_ = -1;
                held_generation_ = 0;
            }
            if (FAILED(signal_hr)) {
                error = "obs_bridge_producer_signal=" + hex_hr(signal_hr);
                return false;
            }
            if (FAILED(release_hr)) {
                error = "obs_bridge_mutex_release=" + hex_hr(release_hr);
                return false;
            }
            if (FAILED(private_release)) {
                error = "obs_bridge_intermediate_release=" +
                        hex_hr(private_release);
                return false;
            }
            // The keyed mutex ownership interval ends above.  D3D12 is only
            // handed the typed intermediate and the shared-fence value.
            last_generation_ = std::max<LONG64>(last_generation_, snapshot.generation);
            out.resource = consumer_resources_[slot].Get();
            out.format = private_format_;
            out.producer_fence = consumer_producer_fence_.Get()
                ? consumer_producer_fence_.Get() : producer_fence12_.Get();
            out.producer_fence_value = producer_value;
            out.generation = snapshot.generation;
            out.qpc_timestamp = snapshot.qpc_timestamp;
            out.source_tick = snapshot.source_tick;
            out.slot = static_cast<LONG>(slot);
            return true;
        }
        error = "obs_bridge_frame_timeout";
        return false;
    }

    bool discard_pending(std::string& error) {
        if (!connected_) { error = "obs_bridge_not_connected"; return false; }
        // Resume drops the bounded pre-pause ring without copying pixels.
        // A following next() must observe a newly published generation.
        for (UINT slot=0;slot<kRingSlots;++slot) {
            const HRESULT hr=mutexes_[slot]->AcquireSync(1,0);
            if (hr==WAIT_TIMEOUT) continue;
            if (hr!=S_OK || FAILED(mutexes_[slot]->ReleaseSync(0))) { error="obs_bridge_resume_release";return false; }
        }
        MetadataSnapshot snapshot{};
        if (read_snapshot(snapshot)) last_generation_=std::max(last_generation_,snapshot.generation);
        return true;
    }

    bool open_on_device(ID3D12Device* device,
                        std::array<ComPtr<ID3D12Resource>, kRingSlots>& resources,
                        std::string& error) {
        if (!connected_ || !device) { error = "obs_bridge_open_device_args"; return false; }
        for (UINT i = 0; i < kRingSlots; ++i) {
            ComPtr<IDXGIResource1> resource;
            HANDLE handle = nullptr;
            if (FAILED(intermediate11_[i].As(&resource)) ||
                FAILED(resource->CreateSharedHandle(
                    nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                    nullptr,
                                                     &handle)) || !handle ||
                FAILED(device->OpenSharedHandle(handle, IID_PPV_ARGS(&resources[i])))) {
                if (handle) CloseHandle(handle);
                error = "obs_bridge_shared_open_extra=" + std::to_string(i);
                return false;
            }
            CloseHandle(handle);
            const D3D12_RESOURCE_DESC desc = resources[i]->GetDesc();
            if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
                desc.Width != width_ || desc.Height != height_ ||
                desc.Format != private_format_) {
                error = "obs_bridge_d3d12_extra_texture_mismatch";
                return false;
            }
            consumer_resources_[i] = resources[i];
        }
        if (!producer_fence_handle_ || !reuse_fence_handle_ ||
            FAILED(device->OpenSharedHandle(producer_fence_handle_,
                                             IID_PPV_ARGS(&consumer_producer_fence_))) ||
            FAILED(device->OpenSharedHandle(reuse_fence_handle_,
                                            IID_PPV_ARGS(&consumer_reuse_fence_)))) {
            error = "obs_bridge_fence_open_extra";
            return false;
        }
        return true;
    }

    // Reserve only after accepting a frame. The host signals this value after
    // ExecuteCommandLists, matching CaptureSource's resource lifetime contract.
    bool reserve_consumption(UINT slot, ID3D12Fence*& fence, UINT64& value) {
        if (slot >= kRingSlots || !consumer_reuse_fence_) return false;
        fence = consumer_reuse_fence_.Get();
        value = reuse_values_[slot] = ++reuse_fence_value_;
        return true;
    }

    HANDLE frame_event() const { return frame_event_; }

    bool release(std::string& error) {
        // next() copies and releases the OBS keyed-mutex slot before it
        // returns.  Keep this compatibility method for callers that still
        // invoke release() after consuming a frame; it must not touch OBS a
        // second time.
        (void)error;
        held_slot_ = -1;
        held_generation_ = 0;
        return true;
    }

    void close() {
        if (held_slot_ >= 0 && mutexes_[held_slot_])
            mutexes_[held_slot_]->ReleaseSync(0);
        held_slot_ = -1;
        duplicates_.Reset();
        if (metadata_) { UnmapViewOfFile(metadata_); metadata_ = nullptr; }
        if (metadata_mapping_) { CloseHandle(metadata_mapping_); metadata_mapping_ = nullptr; }
        if (frame_event_) { CloseHandle(frame_event_); frame_event_ = nullptr; }
        for (auto& mutex : mutexes_) mutex.Reset();
        for (auto& mutex : intermediate_mutexes_) mutex.Reset();
        for (auto& texture : textures_) texture.Reset();
        for (auto& resource : consumer_resources_) resource.Reset();
        for (auto& texture : intermediate11_) texture.Reset();
        consumer_producer_fence_.Reset();
        consumer_reuse_fence_.Reset();
        producer_fence12_.Reset();
        reuse_fence12_.Reset();
        producer_fence11_.Reset();
        reuse_fence11_.Reset();
        if (producer_fence_handle_) {
            CloseHandle(producer_fence_handle_);
            producer_fence_handle_ = nullptr;
        }
        if (reuse_fence_handle_) {
            CloseHandle(reuse_fence_handle_);
            reuse_fence_handle_ = nullptr;
        }
        d3d11_context4_.Reset();
        d3d11_device5_.Reset();
        d3d11_context_.Reset();
        d3d11_.Reset();
        if (pipe_ != INVALID_HANDLE_VALUE) { CloseHandle(pipe_); pipe_ = INVALID_HANDLE_VALUE; }
        connected_ = false;
        producer_fence_value_ = 0;
        reuse_fence_value_ = 0;
        reuse_values_.fill(0);
    }

    UINT width() const { return width_; }
    UINT height() const { return height_; }
    DXGI_FORMAT format() const {
        return static_cast<DXGI_FORMAT>(welcome_.dxgi_format);
    }
    // The raw OBS descriptor can be typeless (27), but the adapter's private
    // resource is explicitly typed UNORM (RGBA or BGRA family). This is the
    // only D3D12 SRV format exposed to the pipeline; no typeless/sRGB
    // reinterpretation occurs across the keyed-mutex boundary.
    DXGI_FORMAT view_format() const {
        return private_format_;
    }
    const LUID& adapter_luid() const { return welcome_.adapter_luid; }
    ID3D11Device* d3d11() const { return d3d11_.Get(); }
    ID3D11DeviceContext* d3d11_context() const { return d3d11_context_.Get(); }
    uint64_t published_frames() const {
        return metadata_ ? static_cast<uint64_t>(metadata_->published_frames) : 0;
    }
    uint64_t dropped_frames() const {
        return metadata_ ? static_cast<uint64_t>(metadata_->dropped_frames) : 0;
    }

private:
    bool create_intermediate(ID3D12Device* d3d12, UINT slot,
                             std::string& error) {
        if (!d3d12 || slot >= kRingSlots || !d3d11_) {
            error = "obs_bridge_intermediate_args";
            return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width_;
        desc.Height = height_;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = private_format_;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        // Match the validated WGC shared-fence adapter: The driver requires a
        // shader-readable NT-handle texture for the D3D11/D3D12 alias.
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        // Keep the same keyed-mutex capability bit used by the OBS ring for
        // broad D3D11 copy compatibility. D3D12 still never calls
        // AcquireSync/ReleaseSync; the private D3D11 key only brackets the
        // producer write, while shared fences carry the API boundary.
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
                         D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        HRESULT hr = d3d11_->CreateTexture2D(
            &desc, nullptr, intermediate11_[slot].ReleaseAndGetAddressOf());
        // Some WDDM driver revisions reject a D3D11 NT-handle texture without
        // the keyed-mutex capability bit even when the consumer never queries
        // IDXGIKeyedMutex.  Keep the ownership protocol fence-only; this
        // fallback only makes the resource exportable and D3D12 never calls
        // AcquireSync/ReleaseSync on it.
        if (hr == E_INVALIDARG) {
            desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
            hr = d3d11_->CreateTexture2D(
                &desc, nullptr, intermediate11_[slot].ReleaseAndGetAddressOf());
        }
        if (hr == E_INVALIDARG) {
            // Legacy shared-handle fallback for drivers that expose RGBA8
            // sharing only through the pre-NT-handle D3D11 contract.
            desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED |
                             D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
            hr = d3d11_->CreateTexture2D(
                &desc, nullptr, intermediate11_[slot].ReleaseAndGetAddressOf());
        }
        if (FAILED(hr)) {
            error = "obs_bridge_intermediate_create=" + hex_hr(hr);
            return false;
        }
        if (desc.MiscFlags & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX)
            intermediate11_[slot].As(&intermediate_mutexes_[slot]);
        ComPtr<IDXGIResource1> dxgi_resource;
        if (FAILED(intermediate11_[slot].As(&dxgi_resource))) {
            error = "obs_bridge_intermediate_dxgi";
            return false;
        }
        // Delay the single D3D12 OpenSharedHandle until open_on_device().
        // Opening the same D3D11-owned surface once on the runtime device
        // and once again on the SR device made the graphics driver drop D3D11
        // writes even though both calls returned S_OK.  The delayed path
        // mirrors the validated WGC bridge: one D3D12 alias per consumer
        // device, created only after the D3D11 producer resource exists.
        (void)d3d12;
        return true;
    }

    bool create_shared_fences(ID3D12Device* d3d12, std::string& error) {
        if (!d3d12 || !d3d11_device5_ || !d3d11_context4_) {
            error = "obs_bridge_fence_args";
            return false;
        }
        ComPtr<ID3D12Device1> device1;
        HRESULT hr = d3d12->QueryInterface(IID_PPV_ARGS(&device1));
        if (FAILED(hr)) {
            error = "obs_bridge_d3d12_device1=" + hex_hr(hr);
            return false;
        }
        hr = d3d12->CreateFence(0, D3D12_FENCE_FLAG_SHARED,
                                IID_PPV_ARGS(&producer_fence12_));
        if (FAILED(hr)) {
            error = "obs_bridge_producer_fence_create=" + hex_hr(hr);
            return false;
        }
        hr = device1->CreateSharedHandle(producer_fence12_.Get(), nullptr,
                                         GENERIC_ALL, nullptr,
                                         &producer_fence_handle_);
        if (FAILED(hr) || !producer_fence_handle_) {
            error = "obs_bridge_producer_fence_handle=" + hex_hr(hr);
            return false;
        }
        hr = d3d11_device5_->OpenSharedFence(
            producer_fence_handle_, IID_PPV_ARGS(&producer_fence11_));
        if (FAILED(hr) || !producer_fence11_) {
            error = "obs_bridge_producer_fence_d3d11=" + hex_hr(hr);
            return false;
        }

        hr = d3d12->CreateFence(0, D3D12_FENCE_FLAG_SHARED,
                                IID_PPV_ARGS(&reuse_fence12_));
        if (FAILED(hr)) {
            error = "obs_bridge_reuse_fence_create=" + hex_hr(hr);
            return false;
        }
        hr = device1->CreateSharedHandle(reuse_fence12_.Get(), nullptr,
                                         GENERIC_ALL, nullptr,
                                         &reuse_fence_handle_);
        if (FAILED(hr) || !reuse_fence_handle_) {
            error = "obs_bridge_reuse_fence_handle=" + hex_hr(hr);
            return false;
        }
        hr = d3d11_device5_->OpenSharedFence(
            reuse_fence_handle_, IID_PPV_ARGS(&reuse_fence11_));
        if (FAILED(hr) || !reuse_fence11_) {
            error = "obs_bridge_reuse_fence_d3d11=" + hex_hr(hr);
            return false;
        }
        return true;
    }

    static bool is_bgra8_format(uint32_t format) {
        return format == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
               format == DXGI_FORMAT_B8G8R8A8_UNORM ||
               format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    }
    static bool is_bridge_format(uint32_t format) {
        return format == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
               format == DXGI_FORMAT_R8G8B8A8_UNORM ||
               format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
               is_bgra8_format(format);
    }

    struct MetadataSnapshot {
        uint32_t magic=0,version=0;
        LONG64 sequence = 0;
        LONG64 generation = 0;
        LONG slot = -1;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t dxgi_format = 0;
        uint64_t qpc_timestamp = 0;
        uint64_t source_tick = 0;
    };
    void log_metadata_change(const char* reason,const MetadataSnapshot& next) const {
        RECT client{};const bool client_ok=target_hwnd_&&GetClientRect(target_hwnd_,&client);
        std::fprintf(stderr,"[obs-bridge-change] reason=%s producer_pid=%lu target_hwnd=%llu target_pid=%lu client_valid=%d client=%ldx%ld old=%ux%u/format=%u/generation=%lld new=%ux%u/format=%u/generation=%lld sequence=%lld magic=%08x version=%u welcome_luid=%08x:%08x\n",
            reason,static_cast<unsigned long>(producer_pid_),static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(target_hwnd_)),static_cast<unsigned long>(target_pid_),client_ok?1:0,client.right,client.bottom,
            width_,height_,welcome_.dxgi_format,static_cast<long long>(last_generation_),next.width,next.height,next.dxgi_format,static_cast<long long>(next.generation),static_cast<long long>(next.sequence),next.magic,next.version,
            static_cast<unsigned>(welcome_.adapter_luid.HighPart),static_cast<unsigned>(welcome_.adapter_luid.LowPart));
        std::fflush(stderr);
    }
    static std::string hex_win32(DWORD value) {
        char text[32]{};
        std::snprintf(text, sizeof(text), "0x%08lX", static_cast<unsigned long>(value));
        return text;
    }
    static std::string hex_hr(HRESULT value) { return hex_win32(static_cast<DWORD>(value)); }
    bool write_exact(const void* data, DWORD size) {
        DWORD written = 0;
        return pipe_ != INVALID_HANDLE_VALUE && WriteFile(pipe_, data, size, &written, nullptr) &&
               written == size;
    }
    bool read_exact(void* data, DWORD size) {
        auto* bytes = static_cast<uint8_t*>(data);
        DWORD done = 0;
        while (done < size) {
            DWORD count = 0;
            if (!ReadFile(pipe_, bytes + done, size - done, &count, nullptr) || !count)
                return false;
            done += count;
        }
        return true;
    }
    bool read_snapshot(MetadataSnapshot& snapshot) const {
        for (UINT attempt = 0; attempt < 4; ++attempt) {
            MemoryBarrier();
            const LONG64 first = metadata_->sequence;
            if (first & 1) continue;
            snapshot.sequence = first;
            snapshot.magic=metadata_->magic;snapshot.version=metadata_->version;
            snapshot.generation = metadata_->generation;
            snapshot.slot = metadata_->slot;
            snapshot.width = metadata_->width;
            snapshot.height = metadata_->height;
            snapshot.dxgi_format = metadata_->dxgi_format;
            snapshot.qpc_timestamp = metadata_->qpc_timestamp;
            snapshot.source_tick = metadata_->source_tick;
            MemoryBarrier();
            const LONG64 second = metadata_->sequence;
            if (first == second && !(second & 1)) return true;
        }
        return false;
    }

    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    DWORD producer_pid_=0,target_pid_=0;
    HWND target_hwnd_=nullptr;
    HANDLE metadata_mapping_ = nullptr;
    HANDLE frame_event_ = nullptr;
    Metadata* metadata_ = nullptr;
    Welcome welcome_{};
    ComPtr<ID3D11Device> d3d11_;
    ComPtr<ID3D11DeviceContext> d3d11_context_;
    ComPtr<ID3D11Device5> d3d11_device5_;
    ComPtr<ID3D11DeviceContext4> d3d11_context4_;
    ComPtr<ID3D11Texture2D> textures_[kRingSlots];
    ComPtr<IDXGIKeyedMutex> mutexes_[kRingSlots];
    ComPtr<ID3D11Texture2D> intermediate11_[kRingSlots];
    ComPtr<IDXGIKeyedMutex> intermediate_mutexes_[kRingSlots];
    std::array<ComPtr<ID3D12Resource>, kRingSlots> consumer_resources_{};
    ComPtr<ID3D12Fence> producer_fence12_;
    ComPtr<ID3D12Fence> reuse_fence12_;
    ComPtr<ID3D11Fence> producer_fence11_;
    ComPtr<ID3D11Fence> reuse_fence11_;
    ComPtr<ID3D12Fence> consumer_producer_fence_;
    ComPtr<ID3D12Fence> consumer_reuse_fence_;
    HANDLE producer_fence_handle_ = nullptr;
    HANDLE reuse_fence_handle_ = nullptr;
    UINT64 producer_fence_value_ = 0;
    UINT64 reuse_fence_value_ = 0;
    std::array<UINT64, kRingSlots> reuse_values_{};
    UINT width_ = 0;
    UINT height_ = 0;
    DXGI_FORMAT private_format_ = DXGI_FORMAT_R8G8B8A8_UNORM;
    LONG held_slot_ = -1;
    LONG64 held_generation_ = 0;
    LONG64 last_generation_ = 0;
    bool connected_ = false;
    optihost::DuplicateFilter duplicates_;
};
