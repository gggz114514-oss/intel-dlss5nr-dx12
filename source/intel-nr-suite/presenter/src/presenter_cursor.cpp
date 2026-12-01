#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "presenter_cursor.h"
#include "capture_format.h"
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace
{
class SystemCursor
{
public:
    bool Show(bool show)
    {
        if (const auto api = reinterpret_cast<void (WINAPI*)(BOOL)>(
                GetProcAddress(GetModuleHandleW(L"user32.dll"), "ShowSystemCursor")))
        {
            api(show);
            return true;
        }
        if (!magnification)
        {
            magnification = LoadLibraryExW(L"magnification.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!magnification)
                return false;
            const auto initialize = reinterpret_cast<BOOL (WINAPI*)()>(GetProcAddress(magnification, "MagInitialize"));
            magShow = reinterpret_cast<BOOL (WINAPI*)(BOOL)>(GetProcAddress(magnification, "MagShowSystemCursor"));
            if (!initialize || !magShow || !initialize())
                magShow = nullptr;
        }
        return magShow && magShow(show);
    }
    ~SystemCursor()
    {
        if (magnification)
        {
            if (magShow)
                if (auto uninit = reinterpret_cast<BOOL (WINAPI*)()>(GetProcAddress(magnification, "MagUninitialize")))
                    uninit();
            FreeLibrary(magnification);
        }
    }
private:
    HMODULE magnification = nullptr;
    BOOL (WINAPI* magShow)(BOOL) = nullptr;
};

struct Handle
{
    HANDLE value = nullptr;
    ~Handle() { if (value) CloseHandle(value); }
};

struct CursorRestore
{
    volatile LONG armed;
    int originalSpeed;
};

std::wstring GuardName(DWORD pid)
{
    return L"Local\\IntelNR_CursorRestore_" + std::to_wstring(pid);
}

void SetMouseSpeed(int speed)
{
    if (speed >= 1 && speed <= 20)
        SystemParametersInfoW(SPI_SETMOUSESPEED, 0, reinterpret_cast<void*>(INT_PTR(speed)), 0);
}

int ScaledMouseSpeed(int original, double scale)
{
    INT mouse[3] {};
    if (!SystemParametersInfoW(SPI_GETMOUSE, 0, mouse, 0) || mouse[2])
        return std::clamp(int(std::lround(original / scale)), 1, 20);
    constexpr double sensitivity[] = {.03125, .0625, .125, .25, .375, .5, .625, .75, .875,
        1, 1.25, 1.5, 1.75, 2, 2.25, 2.5, 2.75, 3, 3.25, 3.5};
    const double desired = sensitivity[std::clamp(original, 1, 20) - 1] / scale;
    int best = 0;
    for (int i = 1; i < int(ARRAYSIZE(sensitivity)); ++i)
        if (std::abs(sensitivity[i] - desired) < std::abs(sensitivity[best] - desired))
            best = i;
    return best + 1;
}

std::vector<uint32_t> ReadBitmap(HBITMAP bitmap, UINT w, UINT h)
{
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = LONG(w);
    info.bmiHeader.biHeight = -LONG(h);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    std::vector<uint32_t> pixels(size_t(w) * h);
    HDC dc = GetDC(nullptr);
    if (!dc)
        return {};
    const int read = GetDIBits(dc, bitmap, 0, h, pixels.data(), &info, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (read != int(h))
        pixels.clear();
    return pixels;
}

struct Sprite
{
    ComPtr<ID3D12Resource> texture, upload;
    UINT width = 0, height = 0;
    LONG hotspotX = 0, hotspotY = 0;
    bool xorMask = false;
};

bool Check(PresenterCursor::DrawError& error, const char* step, HRESULT hr)
{
    if (FAILED(hr))
        error = {step, hr};
    return SUCCEEDED(hr);
}

HRESULT CursorWin32Error()
{
    const DWORD code = GetLastError();
    return code ? HRESULT_FROM_WIN32(code) : E_FAIL;
}

HRESULT ReadSystemCursor(CURSORINFO& cursor)
{
    CURSORINFO sampled {};
    sampled.cbSize = sizeof(CURSORINFO);
    SetLastError(ERROR_SUCCESS);
    if (!GetCursorInfo(&sampled))
        return CursorWin32Error();
    cursor = sampled;
    return S_OK;
}

HRESULT CreateTexture(ID3D12Device* device, UINT w, UINT h, DXGI_FORMAT format, D3D12_RESOURCE_STATES state,
                   ComPtr<ID3D12Resource>& texture)
{
    const D3D12_HEAP_PROPERTIES heap {D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = w;
    desc.Height = h;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    return device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                           IID_PPV_ARGS(texture.ReleaseAndGetAddressOf()));
}

void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* texture, D3D12_RESOURCE_STATES from,
                D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER barrier {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {texture, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    list->ResourceBarrier(1, &barrier);
}

std::shared_ptr<Sprite> UploadSprite(ID3D12Device* device, ID3D12GraphicsCommandList* list, HCURSOR cursor,
                                     PresenterCursor::DrawError& error)
{
    struct CursorIcon
    {
        ICONINFO info {};
        ~CursorIcon() { if (info.hbmColor) DeleteObject(info.hbmColor); if (info.hbmMask) DeleteObject(info.hbmMask); }
    } icon;
    if (!GetIconInfo(cursor, &icon.info))
    {
        error = {"UploadSprite/GetIconInfo", CursorWin32Error()};
        return {};
    }
    BITMAP bitmap {};
    const bool color = icon.info.hbmColor != nullptr;
    if (!GetObjectW(color ? icon.info.hbmColor : icon.info.hbmMask, sizeof(bitmap), &bitmap) ||
        bitmap.bmWidth <= 0 || bitmap.bmHeight <= 0)
    {
        error = {"UploadSprite/GetObjectW", CursorWin32Error()};
        return {};
    }
    auto sprite = std::make_shared<Sprite>();
    sprite->width = UINT(bitmap.bmWidth);
    sprite->height = UINT(color ? bitmap.bmHeight : bitmap.bmHeight / 2);
    sprite->hotspotX = LONG(icon.info.xHotspot);
    sprite->hotspotY = LONG(icon.info.yHotspot);
    const UINT w = sprite->width, h = sprite->height;
    if (!h)
    {
        error = {"UploadSprite/bitmap extent", E_INVALIDARG};
        return {};
    }
    const size_t count = size_t(w) * h;
    auto pixels = color ? ReadBitmap(icon.info.hbmColor, w, h) : std::vector<uint32_t>(count);
    if (pixels.empty())
    {
        error = {"UploadSprite/GetDIBits(color)", CursorWin32Error()};
        return {};
    }
    const bool hasAlpha = color && std::any_of(pixels.begin(), pixels.end(), [](uint32_t p) { return (p >> 24) != 0; });
    if (hasAlpha)
    {
        for (auto& pixel : pixels)
            if (!(pixel >> 24))
                pixel = 0;
    }
    else
    {
        // A transparent pixel with a nonzero RGB payload is an AND/XOR cursor pixel.
        const auto mask = ReadBitmap(icon.info.hbmMask, w, color ? h : h * 2);
        if (mask.empty())
        {
            error = {"UploadSprite/GetDIBits(mask)", CursorWin32Error()};
            return {};
        }
        for (size_t i = 0; i < count; ++i)
        {
            const bool keep = (mask[i] & 0xffffffu) != 0;
            const uint32_t bits = (color ? pixels[i] : mask[i + count]) & 0xffffffu;
            pixels[i] = keep ? bits : (bits | 0xff000000u);
            sprite->xorMask |= keep && bits != 0;
        }
    }

    if (!Check(error, "UploadSprite/CreateTexture", CreateTexture(device, w, h, DXGI_FORMAT_B8G8R8A8_UNORM,
                                                                  D3D12_RESOURCE_STATE_COPY_DEST, sprite->texture)))
        return {};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint {};
    UINT64 bytes = 0;
    const auto textureDesc = sprite->texture->GetDesc();
    device->GetCopyableFootprints(&textureDesc, 0, 1, 0, &footprint, nullptr, nullptr, &bytes);
    const D3D12_HEAP_PROPERTIES uploadHeap {D3D12_HEAP_TYPE_UPLOAD};
    D3D12_RESOURCE_DESC buffer {};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = bytes;
    buffer.Height = 1;
    buffer.DepthOrArraySize = buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (!Check(error, "UploadSprite/CreateUpload", device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE,
            &buffer, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&sprite->upload))))
        return {};
    void* mapped = nullptr;
    const D3D12_RANGE noRead {};
    if (!Check(error, "UploadSprite/Map", sprite->upload->Map(0, &noRead, &mapped)))
        return {};
    for (UINT y = 0; y < h; ++y)
        std::memcpy(static_cast<uint8_t*>(mapped) + size_t(y) * footprint.Footprint.RowPitch,
                    pixels.data() + size_t(y) * w, size_t(w) * 4);
    sprite->upload->Unmap(0, nullptr);
    D3D12_TEXTURE_COPY_LOCATION src {}, dst {};
    src.pResource = sprite->upload.Get();
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint = footprint;
    dst.pResource = sprite->texture.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    Transition(list, sprite->texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return sprite;
}

constexpr char kCursorShader[] = R"(
Texture2D<float4> image : register(t0);
Texture2D<float4> background : register(t1);
cbuffer Placement : register(b0) { int left; int top; uint colorMode; };
struct Vertex { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
Vertex vs(uint id : SV_VertexID)
{
    Vertex v;
    v.uv = float2((id << 1) & 2, id & 2);
    v.pos = float4(v.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return v;
}
float4 ps(Vertex v) : SV_TARGET
{
    uint2 extent;
    image.GetDimensions(extent.x, extent.y);
    float4 cursor = image.Load(int3(min(uint2(v.uv * extent), extent - 1), 0));
    if (!cursor.a)
    {
        if (!any(cursor.rgb)) discard;
        const float3 underneath = background.Load(int3(int2(v.pos.xy) - int2(left, top), 0)).rgb;
        const uint3 xorBits = uint3(round(cursor.rgb * 255));
        if (!colorMode)
            return float4(float3(uint3(round(saturate(underneath) * 255)) ^ xorBits) / 255, 1);
        return float4(lerp(underneath, 1 - saturate(underneath), cursor.rgb), 1);
    }
    if (colorMode)
    {
        float3 c = saturate(cursor.rgb / cursor.a);
        c = lerp(c / 12.92, pow((c + 0.055) / 1.055, 2.4), step(0.04045, c));
        if (colorMode == 2)
        {
            c = mul(float3x3(0.6274, 0.3293, 0.0433, 0.0691, 0.9195, 0.0114, 0.0164, 0.0880, 0.8956), c);
            const float3 p = pow(saturate(c * 0.008), 2610.0 / 16384.0);
            c = pow((3424.0 / 4096.0 + (2413.0 / 128.0) * p) /
                    (1 + (2392.0 / 128.0) * p), 2523.0 / 32.0);
        }
        cursor.rgb = c * cursor.a;
    }
    return cursor;
}
)";
}

struct PresenterCursor::State
{
    Handle mapping, ready, lease;
    CursorRestore* restore = nullptr;
    SystemCursor systemCursor;
    bool guardReady = false;
    bool active = false, scale = true, locked = false, hasDrawn = false;
    RECT source {}, destination {};
    POINT surfaceOrigin {};
    CURSORINFO cursor {}, drawn {};
    HCURSOR spriteHandle = nullptr;
    std::shared_ptr<Sprite> sprite;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12DescriptorHeap> heap;
    DXGI_FORMAT pipelineFormat = DXGI_FORMAT_UNKNOWN;
    struct Frame
    {
        std::shared_ptr<Sprite> sprite;
        ComPtr<ID3D12Resource> scratch;
    };
    std::array<Frame, 3> frames;

    ~State() { if (restore) UnmapViewOfFile(restore); }

    bool StartGuard()
    {
        if (guardReady)
            return true;
        if (mapping.value)
            return false;
        const auto name = GuardName(GetCurrentProcessId());
        mapping.value = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(CursorRestore), name.c_str());
        ready.value = CreateEventW(nullptr, TRUE, FALSE, (name + L"_Ready").c_str());
        if (!mapping.value || !ready.value)
            return false;
        restore = static_cast<CursorRestore*>(MapViewOfFile(mapping.value, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CursorRestore)));
        wchar_t executable[MAX_PATH] {};
        if (!restore || !GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable)))
            return false;
        std::wstring args = L"\"" + std::wstring(executable) + L"\" --cursor-guard " + std::to_wstring(GetCurrentProcessId());
        STARTUPINFOW info {sizeof(info)};
        info.dwFlags = STARTF_USESHOWWINDOW;
        info.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION child {};
        if (!CreateProcessW(executable, args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &info, &child))
            return false;
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        guardReady = WaitForSingleObject(ready.value, 1000) == WAIT_OBJECT_0;
        return guardReady;
    }

    bool EnsurePipeline(ID3D12Device* device, DXGI_FORMAT format, decltype(&D3DCompile) compile,
                        PresenterCursor::DrawError& error)
    {
        if (pipeline && pipelineFormat == format)
            return true;
        if (!compile)
            return Check(error, "GetProcAddress(D3DCompile)", HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
        ComPtr<ID3DBlob> vs, ps, signature;
        if (!Check(error, "D3DCompile(cursor VS)", compile(kCursorShader, sizeof(kCursorShader) - 1, "Cursor.hlsl",
                nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs, nullptr)) ||
            !Check(error, "D3DCompile(cursor PS)", compile(kCursorShader, sizeof(kCursorShader) - 1, "Cursor.hlsl",
                nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, nullptr)))
            return false;
        if (!root)
        {
            const D3D12_DESCRIPTOR_RANGE range {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
            D3D12_ROOT_PARAMETER params[2] {};
            params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[0].DescriptorTable = {1, &range};
            params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            params[1].Constants = {0, 0, 3};
            const D3D12_ROOT_SIGNATURE_DESC desc {2, params};
            if (!Check(error, "D3D12SerializeRootSignature", D3D12SerializeRootSignature(&desc,
                    D3D_ROOT_SIGNATURE_VERSION_1, &signature, nullptr)) ||
                !Check(error, "CreateRootSignature", device->CreateRootSignature(0, signature->GetBufferPointer(),
                    signature->GetBufferSize(), IID_PPV_ARGS(&root))))
                return false;
        }
        if (!heap)
        {
            const D3D12_DESCRIPTOR_HEAP_DESC desc {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, UINT(frames.size() * 2),
                                                   D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
            if (!Check(error, "CreateDescriptorHeap", device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap))))
                return false;
        }
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc {};
        desc.pRootSignature = root.Get();
        desc.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        desc.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        desc.BlendState.RenderTarget[0] = {TRUE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_OP_ADD,
            D3D12_BLEND_ZERO, D3D12_BLEND_ONE, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.SampleMask = UINT_MAX;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = format;
        desc.SampleDesc.Count = 1;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        desc.DepthStencilState.FrontFace = desc.DepthStencilState.BackFace = {
            D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS};
        if (!Check(error, "CreateGraphicsPipelineState", device->CreateGraphicsPipelineState(&desc,
            IID_PPV_ARGS(pipeline.ReleaseAndGetAddressOf()))))
            return false;
        pipelineFormat = format;
        return true;
    }
};

PresenterCursor::PresenterCursor() = default;
PresenterCursor::~PresenterCursor() { Stop(); }

int PresenterCursor::Guard(DWORD pid)
{
    const auto name = GuardName(pid);
    Handle parent {OpenProcess(SYNCHRONIZE, FALSE, pid)};
    Handle memory {OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name.c_str())};
    Handle ready {OpenEventW(EVENT_MODIFY_STATE, FALSE, (name + L"_Ready").c_str())};
    if (!parent.value || !memory.value || !ready.value)
        return 1;
    auto* state = static_cast<CursorRestore*>(MapViewOfFile(memory.value, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(CursorRestore)));
    if (!state)
        return 1;
    SetEvent(ready.value);
    if (WaitForSingleObject(parent.value, INFINITE) == WAIT_OBJECT_0 && InterlockedExchange(&state->armed, 0))
    {
        ClipCursor(nullptr);
        SetMouseSpeed(state->originalSpeed);
        SystemCursor cursor;
        cursor.Show(true);
    }
    UnmapViewOfFile(state);
    return 0;
}

void PresenterCursor::Stop()
{
    if (!state_)
        return;
    auto& s = *state_;
    if (s.active)
    {
        ClipCursor(nullptr);
        SetMouseSpeed(s.restore->originalSpeed);
        s.systemCursor.Show(true);
        InterlockedExchange(&s.restore->armed, 0);
        s.active = false;
        s.hasDrawn = false;
        s.drawn.hCursor = nullptr;
        s.drawn.flags = 0;
    }
    if (s.locked)
    {
        ReleaseMutex(s.lease.value);
        s.locked = false;
    }
}

void PresenterCursor::Update(bool enabled, const RECT& source, const RECT& destination, POINT surfaceOrigin, bool scaleShape)
{
    if (!enabled || EqualRect(&source, &destination) || IsRectEmpty(&source) || IsRectEmpty(&destination))
    {
        Stop();
        return;
    }
    if (!state_)
        state_ = std::make_unique<State>();
    auto& s = *state_;
    const bool moved = !EqualRect(&source, &s.source) || !EqualRect(&destination, &s.destination);
    s.surfaceOrigin = surfaceOrigin;
    s.scale = scaleShape;
    if (!s.active)
    {
        if (!s.lease.value)
            s.lease.value = CreateMutexW(nullptr, FALSE, L"Local\\IntelNR_CursorLease");
        if (!s.lease.value)
            return;
        const DWORD acquired = WaitForSingleObject(s.lease.value, 0);
        if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED)
            return;
        s.locked = true;
        if (!s.StartGuard())
        {
            Stop();
            return;
        }
        int speed = 0;
        if (!SystemParametersInfoW(SPI_GETMOUSESPEED, 0, &speed, 0))
        {
            Stop();
            return;
        }
        s.restore->originalSpeed = speed;
        InterlockedExchange(&s.restore->armed, 1);
        s.active = true;
        if (!s.systemCursor.Show(false))
        {
            Stop();
            return;
        }
    }
    else if (!moved)
    {
        RECT clipped {};
        if (GetClipCursor(&clipped) && EqualRect(&source, &clipped))
            return;
    }
    s.source = source;
    s.destination = destination;
    if (!ClipCursor(&source))
    {
        Stop();
        return;
    }
    const double sx = double(destination.right - destination.left) / (source.right - source.left);
    const double sy = double(destination.bottom - destination.top) / (source.bottom - source.top);
    SetMouseSpeed(ScaledMouseSpeed(s.restore->originalSpeed, (sx + sy) * 0.5));
}

bool PresenterCursor::Active() const { return state_ && state_->active; }

bool PresenterCursor::NeedsRedraw()
{
    if (!Active())
        return false;
    auto& s = *state_;
    return s.active && SUCCEEDED(ReadSystemCursor(s.cursor)) &&
        (s.cursor.flags != s.drawn.flags || s.cursor.hCursor != s.drawn.hCursor ||
         s.cursor.ptScreenPos.x != s.drawn.ptScreenPos.x || s.cursor.ptScreenPos.y != s.drawn.ptScreenPos.y);
}

bool PresenterCursor::Draw(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* target,
                           DXGI_FORMAT rtvFormat, D3D12_CPU_DESCRIPTOR_HANDLE rtv, UINT frameSlot,
                           decltype(&D3DCompile) compile, DrawError& error, bool& firstDraw)
{
    if (!Active())
        return true;
    auto& s = *state_;
    auto& frame = s.frames[frameSlot % s.frames.size()];
    frame.sprite.reset();
    if (!Check(error, "GetCursorInfo", ReadSystemCursor(s.cursor)))
        return false;
    s.drawn = s.cursor;
    if (!(s.cursor.flags & CURSOR_SHOWING) || !s.cursor.hCursor)
        return true;
    const auto targetDesc = target->GetDesc();
    rtvFormat = optihost::ResolveTypedFormat(rtvFormat == DXGI_FORMAT_UNKNOWN ? targetDesc.Format : rtvFormat);
    if (!s.EnsurePipeline(device, rtvFormat, compile, error))
        return false;
    if (s.spriteHandle != s.cursor.hCursor || !s.sprite)
    {
        auto sprite = UploadSprite(device, list, s.cursor.hCursor, error);
        if (!sprite)
            return false;
        s.sprite = std::move(sprite);
        s.spriteHandle = s.cursor.hCursor;
    }
    frame.sprite = s.sprite;
    const auto& sprite = *s.sprite;
    const double sx = double(s.destination.right - s.destination.left - 1) / std::max(1L, s.source.right - s.source.left - 1);
    const double sy = double(s.destination.bottom - s.destination.top - 1) / std::max(1L, s.source.bottom - s.source.top - 1);
    const double shapeX = s.scale ? sx : 1.0, shapeY = s.scale ? sy : 1.0;
    const LONG x = s.destination.left - s.surfaceOrigin.x +
        LONG(std::lround((s.cursor.ptScreenPos.x - s.source.left) * sx - sprite.hotspotX * shapeX));
    const LONG y = s.destination.top - s.surfaceOrigin.y +
        LONG(std::lround((s.cursor.ptScreenPos.y - s.source.top) * sy - sprite.hotspotY * shapeY));
    const LONG w = std::max(1L, LONG(std::lround(sprite.width * shapeX)));
    const LONG h = std::max(1L, LONG(std::lround(sprite.height * shapeY)));
    const RECT clipped {std::max(0L, x), std::max(0L, y), std::min(LONG(targetDesc.Width), x + w),
                        std::min(LONG(targetDesc.Height), y + h)};
    if (IsRectEmpty(&clipped))
        return true;

    auto cpu = s.heap->GetCPUDescriptorHandleForHeapStart();
    auto gpu = s.heap->GetGPUDescriptorHandleForHeapStart();
    const UINT stride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    cpu.ptr += SIZE_T(frameSlot % s.frames.size()) * 2 * stride;
    gpu.ptr += UINT64(frameSlot % s.frames.size()) * 2 * stride;
    D3D12_SHADER_RESOURCE_VIEW_DESC view {};
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D.MipLevels = 1;
    view.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    device->CreateShaderResourceView(sprite.texture.Get(), &view, cpu);
    cpu.ptr += stride;
    view.Format = rtvFormat;
    if (sprite.xorMask)
    {
        const UINT copyW = UINT(clipped.right - clipped.left), copyH = UINT(clipped.bottom - clipped.top);
        const auto scratch = frame.scratch ? frame.scratch->GetDesc() : D3D12_RESOURCE_DESC{};
        if ((scratch.Width < copyW || scratch.Height < copyH || scratch.Format != rtvFormat) &&
            !Check(error, "CreateScratch", CreateTexture(device, copyW, copyH, rtvFormat,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, frame.scratch)))
            return false;
        Transition(list, target, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Transition(list, frame.scratch.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION src {}, dst {};
        src.pResource = target;
        dst.pResource = frame.scratch.Get();
        src.Type = dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const D3D12_BOX box {UINT(clipped.left), UINT(clipped.top), 0, UINT(clipped.right), UINT(clipped.bottom), 1};
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        Transition(list, frame.scratch.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        Transition(list, target, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    device->CreateShaderResourceView(sprite.xorMask ? frame.scratch.Get() : nullptr, &view, cpu);
    const D3D12_VIEWPORT viewport {float(x), float(y), float(w), float(h), 0, 1};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &clipped);
    list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D12DescriptorHeap* heaps[] = {s.heap.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(s.root.Get());
    list->SetGraphicsRootDescriptorTable(0, gpu);
    const LONG colorMode = rtvFormat == DXGI_FORMAT_R16G16B16A16_FLOAT ? 1 :
                           rtvFormat == DXGI_FORMAT_R10G10B10A2_UNORM ? 2 : 0;
    const LONG constants[] = {clipped.left, clipped.top, colorMode};
    list->SetGraphicsRoot32BitConstants(1, ARRAYSIZE(constants), constants, 0);
    list->SetPipelineState(s.pipeline.Get());
    list->DrawInstanced(3, 1, 0, 0);
    firstDraw = !s.hasDrawn;
    s.hasDrawn = true;
    return true;
}
