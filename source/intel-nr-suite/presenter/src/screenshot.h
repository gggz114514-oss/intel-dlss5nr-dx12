#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <filesystem>
#include <thread>

class ScreenshotWriter
{
public:
    enum class Status { Idle, Busy, Saved, Failed };
    struct Image
    {
        Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout {};
        UINT64 bytes = 0;
    };
    struct Job
    {
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        std::array<Image, 2> images;
        std::filesystem::path directory;
    };

    bool Record(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* enhanced,
                ID3D12Resource* raw, const std::filesystem::path& directory, Job& job);
    void Submit(ID3D12CommandQueue* queue, Job job);
    Status CurrentStatus() const { return status_.load(); }
    void Join();
    ~ScreenshotWriter() { Join(); }

private:
    std::thread worker_;
    std::atomic<Status> status_ {Status::Idle};
};
