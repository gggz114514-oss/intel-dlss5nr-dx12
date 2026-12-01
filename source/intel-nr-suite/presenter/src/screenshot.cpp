#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <initguid.h>
#include <wincodec.h>
#include <DirectXPackedVector.h>
#include "screenshot.h"
#include "capture_format.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace
{
bool PrepareReadback(ID3D12Device* device, ID3D12Resource* source, ScreenshotWriter::Image& image)
{
    auto desc = source->GetDesc();
    desc.Format = optihost::ResolveTypedFormat(desc.Format);
    if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM &&
        desc.Format != DXGI_FORMAT_R10G10B10A2_UNORM && desc.Format != DXGI_FORMAT_R16G16B16A16_FLOAT)
        return false;
    device->GetCopyableFootprints(&desc, 0, 1, 0, &image.layout, nullptr, nullptr, &image.bytes);
    const D3D12_HEAP_PROPERTIES heap {D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC buffer {};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = image.bytes;
    buffer.Height = 1;
    buffer.DepthOrArraySize = buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&image.buffer)));
}

void CopyImage(ID3D12GraphicsCommandList* list, ID3D12Resource* source, const ScreenshotWriter::Image& image)
{
    D3D12_RESOURCE_BARRIER transition {};
    transition.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    transition.Transition = {source, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE};
    list->ResourceBarrier(1, &transition);
    D3D12_TEXTURE_COPY_LOCATION src {};
    src.pResource = source;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION dst {};
    dst.pResource = image.buffer.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = image.layout;
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    std::swap(transition.Transition.StateBefore, transition.Transition.StateAfter);
    list->ResourceBarrier(1, &transition);
}

float PqToReferenceWhite(uint32_t component)
{
    constexpr float m1 = 2610.0f / 16384, m2 = 2523.0f / 32;
    constexpr float c1 = 3424.0f / 4096, c2 = 2413.0f / 128, c3 = 2392.0f / 128;
    const float p = std::pow(component / 1023.0f, 1.0f / m2);
    return std::pow(std::max(0.0f, p - c1) / (c2 - c3 * p), 1.0f / m1) * (10000.0f / 203.0f);
}

uint8_t ToSrgb8(float linear)
{
    linear = std::isfinite(linear) ? std::clamp(linear, 0.0f, 1.0f) : 0.0f;
    const float encoded = linear <= 0.0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    return uint8_t(std::lround(encoded * 255.0f));
}

std::vector<uint8_t> ConvertImage(const ScreenshotWriter::Image& image)
{
    const auto& footprint = image.layout.Footprint;
    std::vector<uint8_t> pixels(size_t(footprint.Width) * footprint.Height * 3);
    void* data = nullptr;
    const D3D12_RANGE read {0, SIZE_T(image.bytes)};
    if (FAILED(image.buffer->Map(0, &read, &data)))
        return {};
    uint8_t* dst = pixels.data();
    for (UINT y = 0; y < footprint.Height; ++y)
    {
        const auto* src = static_cast<const uint8_t*>(data) + image.layout.Offset + size_t(y) * footprint.RowPitch;
        for (UINT x = 0; x < footprint.Width; ++x, dst += 3)
        {
            if (footprint.Format == DXGI_FORMAT_B8G8R8A8_UNORM || footprint.Format == DXGI_FORMAT_R8G8B8A8_UNORM)
            {
                const bool bgra = footprint.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
                dst[0] = src[bgra ? 0 : 2];
                dst[1] = src[1];
                dst[2] = src[bgra ? 2 : 0];
                src += 4;
                continue;
            }
            float r, g, b;
            if (footprint.Format == DXGI_FORMAT_R10G10B10A2_UNORM)
            {
                uint32_t word;
                std::memcpy(&word, src, sizeof(word));
                src += sizeof(word);
                const float pr = PqToReferenceWhite(word & 1023);
                const float pg = PqToReferenceWhite((word >> 10) & 1023);
                const float pb = PqToReferenceWhite((word >> 20) & 1023);
                r =  1.66049f * pr - 0.58764f * pg - 0.07285f * pb;
                g = -0.12455f * pr + 1.13290f * pg - 0.00835f * pb;
                b = -0.01815f * pr - 0.10058f * pg + 1.11873f * pb;
            }
            else
            {
                uint16_t half[4];
                std::memcpy(half, src, sizeof(half));
                src += sizeof(half);
                constexpr float white = 80.0f / 203.0f;
                using DirectX::PackedVector::XMConvertHalfToFloat;
                r = XMConvertHalfToFloat(half[0]) * white;
                g = XMConvertHalfToFloat(half[1]) * white;
                b = XMConvertHalfToFloat(half[2]) * white;
            }
            const float peak = std::max({r, g, b, 0.0f});
            const float range = 1.0f + peak;
            dst[0] = ToSrgb8(b / range);
            dst[1] = ToSrgb8(g / range);
            dst[2] = ToSrgb8(r / range);
        }
    }
    const D3D12_RANGE noWrite {};
    image.buffer->Unmap(0, &noWrite);
    return pixels;
}

bool SavePng(IWICImagingFactory* factory, const ScreenshotWriter::Image& image, const std::filesystem::path& path)
{
    auto pixels = ConvertImage(image);
    if (pixels.empty())
        return false;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    const auto& fp = image.layout.Footprint;
    WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat24bppBGR;
    const bool saved = SUCCEEDED(factory->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
        SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
        SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
        SUCCEEDED(frame->Initialize(nullptr)) &&
        SUCCEEDED(frame->SetSize(fp.Width, fp.Height)) &&
        SUCCEEDED(frame->SetPixelFormat(&pixelFormat)) && pixelFormat == GUID_WICPixelFormat24bppBGR &&
        SUCCEEDED(frame->WritePixels(fp.Height, fp.Width * 3, UINT(pixels.size()), pixels.data())) &&
        SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    if (!saved && stream)
    {
        frame.Reset();
        encoder.Reset();
        stream.Reset();
        DeleteFileW(path.c_str());
    }
    return saved;
}

bool SaveJob(const ScreenshotWriter::Job& job)
{
    const HMODULE ole = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ole)
        return false;
    const auto init = reinterpret_cast<decltype(&CoInitializeEx)>(GetProcAddress(ole, "CoInitializeEx"));
    const auto uninit = reinterpret_cast<decltype(&CoUninitialize)>(GetProcAddress(ole, "CoUninitialize"));
    const auto create = reinterpret_cast<decltype(&CoCreateInstance)>(GetProcAddress(ole, "CoCreateInstance"));
    bool saved = false;
    if (init && uninit && create && SUCCEEDED(init(nullptr, COINIT_MULTITHREADED)))
    {
        ComPtr<IWICImagingFactory> factory;
        std::error_code ec;
        std::filesystem::create_directories(job.directory, ec);
        if (!ec && SUCCEEDED(create(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
        {
            SYSTEMTIME now {};
            GetLocalTime(&now);
            wchar_t timestamp[32] {};
            std::swprintf(timestamp, ARRAYSIZE(timestamp), L"%04u%02u%02u_%02u%02u%02u",
                          now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
            std::wstring stem(timestamp);
            for (unsigned n = 1; std::filesystem::exists(job.directory / (stem + L"_enhanced.png"), ec) ||
                                 std::filesystem::exists(job.directory / (stem + L"_raw.png"), ec); ++n)
                stem = std::wstring(timestamp) + L"_" + std::to_wstring(n);
            const auto enhanced = job.directory / (stem + L"_enhanced.png");
            saved = SavePng(factory.Get(), job.images[0], enhanced);
            if (saved && job.images[1].buffer && !SavePng(factory.Get(), job.images[1], job.directory / (stem + L"_raw.png")))
            {
                DeleteFileW(enhanced.c_str());
                saved = false;
            }
        }
        factory.Reset();
        uninit();
    }
    FreeLibrary(ole);
    return saved;
}
}

bool ScreenshotWriter::Record(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* enhanced,
                              ID3D12Resource* raw, const std::filesystem::path& directory, Job& job)
{
    if (CurrentStatus() == Status::Busy)
        return false;
    Join();
    if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&job.fence))) ||
        !PrepareReadback(device, enhanced, job.images[0]) ||
        (raw && !PrepareReadback(device, raw, job.images[1])))
    {
        status_.store(Status::Failed);
        return false;
    }
    job.directory = directory;
    CopyImage(list, enhanced, job.images[0]);
    if (raw)
        CopyImage(list, raw, job.images[1]);
    return true;
}

void ScreenshotWriter::Submit(ID3D12CommandQueue* queue, Job job)
{
    status_.store(Status::Busy);
    const HRESULT signal = queue->Signal(job.fence.Get(), 1);
    worker_ = std::thread([this, signal, job = std::move(job)] {
        bool saved = false;
        if (SUCCEEDED(signal))
        {
            // A null event waits on this worker, keeping the presentation thread free.
            if (SUCCEEDED(job.fence->SetEventOnCompletion(1, nullptr)) && job.fence->GetCompletedValue() == 1)
                saved = SaveJob(job);
        }
        status_.store(saved ? Status::Saved : Status::Failed);
    });
}

void ScreenshotWriter::Join()
{
    if (worker_.joinable())
        worker_.join();
}
