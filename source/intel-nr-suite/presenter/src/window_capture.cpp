#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "window_capture.h"

#include "duplicate_filter.h"
#include <d3d11_4.h>
#include <dwmapi.h>
#include <roapi.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <wrl/implements.h>

using Microsoft::WRL::ComPtr;
namespace capture = ABI::Windows::Graphics::Capture;
namespace graphics = ABI::Windows::Graphics;
namespace direct3d = graphics::DirectX::Direct3D11;
namespace
{
constexpr auto kPixelFormat = graphics::DirectX::DirectXPixelFormat_B8G8R8A8UIntNormalized;
constexpr int kBuffers = 2;
using FrameArrived = __FITypedEventHandler_2_Windows__CGraphics__CCapture__CDirect3D11CaptureFramePool_IInspectable;

// CreateFreeThreaded invokes the delegate across apartments. This handler
// only owns a kernel event and can be called from any thread.
class FrameSignal final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, FrameArrived, IAgileObject>
{
public:
    explicit FrameSignal(std::shared_ptr<void> signal) : signal_(std::move(signal)) {}
    HRESULT STDMETHODCALLTYPE Invoke(capture::IDirect3D11CaptureFramePool*, IInspectable*) noexcept override
    {
        SetEvent(signal_.get());
        return S_OK;
    }
private:
    std::shared_ptr<void> signal_;
};

HMODULE LoadSystemModule(const wchar_t* name)
{
    wchar_t dir[MAX_PATH] {};
    const UINT len = GetSystemDirectoryW(dir, ARRAYSIZE(dir));
    if (!len || len >= ARRAYSIZE(dir))
        return nullptr;
    return LoadLibraryExW((std::wstring(dir, len) + L"\\" + name).c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

template<typename T>
void CloseCaptureObject(ComPtr<T>& object)
{
    ComPtr<ABI::Windows::Foundation::IClosable> closable;
    if (object && SUCCEEDED(object.As(&closable)))
        closable->Close();
    object.Reset();
}
}

// capture.lib uses the same system D3D11 entry point for the OBS reader.
extern "C" HRESULT WINAPI D3D11CreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE software,
    UINT flags, const D3D_FEATURE_LEVEL* levels, UINT numLevels, UINT sdk, ID3D11Device** device,
    D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context)
{
    static const auto create = []()
    {
        const HMODULE module = LoadSystemModule(L"d3d11.dll");
        return module ? reinterpret_cast<decltype(&D3D11CreateDevice)>(GetProcAddress(module, "D3D11CreateDevice")) : nullptr;
    }();
    return create ? create(adapter, driver, software, flags, levels, numLevels, sdk, device, level, context) : E_NOINTERFACE;
}

struct WindowCapture::State
{
    optihost::CaptureLog log = nullptr;
    HMODULE d3d11 = nullptr;
    HMODULE combase = nullptr;
    decltype(&RoUninitialize) uninitialize = nullptr;
    decltype(&RoGetActivationFactory) factory = nullptr;
    decltype(&WindowsCreateStringReference) stringReference = nullptr;
    HWND target = nullptr;
    graphics::SizeInt32 poolSize {};
    ComPtr<ID3D11Device5> device;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D11Fence> producer;
    ComPtr<ID3D11Fence> returnFence11;
    ComPtr<ID3D12Fence> returnFence12;
    UINT64 returnValue = 0;
    ComPtr<direct3d::IDirect3DDevice> winrtDevice;
    ComPtr<capture::IDirect3D11CaptureFramePool> pool;
    ComPtr<capture::IGraphicsCaptureSession> session;
    std::shared_ptr<void> event;
    EventRegistrationToken arrival {};
    bool subscribed = false;
    optihost::DuplicateFilter duplicates;
    optihost::DuplicateMode duplicateMode = optihost::DuplicateMode::Never;

    bool Check(const char* step, HRESULT hr) const
    {
        if (FAILED(hr) && log)
            log("[ERR] WGC %s failed: HRESULT=0x%08X", step, unsigned(hr));
        return SUCCEEDED(hr);
    }

    ~State()
    {
        if (subscribed)
            pool->remove_FrameArrived(arrival);
        CloseCaptureObject(session);
        CloseCaptureObject(pool);
        CloseCaptureObject(winrtDevice);
        duplicates.Reset();
        returnFence11.Reset();
        returnFence12.Reset();
        producer.Reset();
        context.Reset();
        device.Reset();
        if (uninitialize)
            uninitialize();
        if (combase)
            FreeLibrary(combase);
        if (d3d11)
            FreeLibrary(d3d11);
    }

    template<typename T, size_t N>
    HRESULT Activate(const wchar_t (&name)[N], ComPtr<T>& result)
    {
        HSTRING_HEADER header {};
        HSTRING ref = nullptr;
        const HRESULT hr = stringReference(name, UINT32(N - 1), &header, &ref);
        return FAILED(hr) ? hr : factory(ref, IID_PPV_ARGS(&result));
    }
};

WindowCapture::WindowCapture() : state_(std::make_unique<State>()) {}
WindowCapture::~WindowCapture() = default;

bool WindowCapture::Start(HWND target, IDXGIAdapter1* adapter, optihost::CaptureLog log)
{
    auto& s = *state_;
    s.log = log;
    s.target = target;
    s.d3d11 = LoadSystemModule(L"d3d11.dll");
    if (!s.d3d11)
        return s.Check("LoadLibraryExW(d3d11)", HRESULT_FROM_WIN32(GetLastError()));
    s.combase = LoadSystemModule(L"combase.dll");
    if (!s.combase)
        return s.Check("LoadLibraryExW(combase)", HRESULT_FROM_WIN32(GetLastError()));
    const auto wrapDevice = reinterpret_cast<decltype(&CreateDirect3D11DeviceFromDXGIDevice)>(
        GetProcAddress(s.d3d11, "CreateDirect3D11DeviceFromDXGIDevice"));
    const auto initialize = reinterpret_cast<decltype(&RoInitialize)>(GetProcAddress(s.combase, "RoInitialize"));
    const auto uninitialize = reinterpret_cast<decltype(&RoUninitialize)>(GetProcAddress(s.combase, "RoUninitialize"));
    s.factory = reinterpret_cast<decltype(s.factory)>(GetProcAddress(s.combase, "RoGetActivationFactory"));
    s.stringReference = reinterpret_cast<decltype(s.stringReference)>(GetProcAddress(s.combase, "WindowsCreateStringReference"));
    if (!wrapDevice || !initialize || !uninitialize || !s.factory || !s.stringReference)
        return s.Check("GetProcAddress(D3D11/WinRT)", HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
    const HRESULT roHr = initialize(RO_INIT_MULTITHREADED);
    if (SUCCEEDED(roHr))
        s.uninitialize = uninitialize;
    else if (roHr != RPC_E_CHANGED_MODE)
        return s.Check("RoInitialize", roHr);
    else if (log)
        log("WGC RoInitialize HRESULT=0x%08X; using existing COM apartment", unsigned(roHr));

    ComPtr<capture::IGraphicsCaptureSessionStatics> support;
    boolean supported = false;
    ComPtr<IGraphicsCaptureItemInterop> interop;
    ComPtr<capture::IGraphicsCaptureItem> item;
    if (!s.Check("activate GraphicsCaptureSession", s.Activate(RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureSession, support)) ||
        !s.Check("GraphicsCaptureSession::IsSupported", support->IsSupported(&supported)) ||
        !s.Check("capture support", supported ? S_OK : DXGI_ERROR_UNSUPPORTED) ||
        !s.Check("activate GraphicsCaptureItem", s.Activate(RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureItem, interop)) ||
        !s.Check("CreateForWindow", interop->CreateForWindow(target, IID_PPV_ARGS(&item))) ||
        !s.Check("GraphicsCaptureItem::get_Size", item->get_Size(&s.poolSize)) ||
        !s.Check("capture extent", s.poolSize.Width > 0 && s.poolSize.Height > 0 ? S_OK : E_INVALIDARG))
        return false;

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IInspectable> wrapped;
    constexpr D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    if (!s.Check("D3D11CreateDevice", D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &device, nullptr, &context)) ||
        !s.Check("QueryInterface(ID3D11Device5)", device.As(&s.device)) ||
        !s.Check("QueryInterface(ID3D11DeviceContext4)", context.As(&s.context)) ||
        !s.Check("QueryInterface(IDXGIDevice)", device.As(&dxgi)) ||
        !s.Check("CreateDirect3D11DeviceFromDXGIDevice", wrapDevice(dxgi.Get(), &wrapped)) ||
        !s.Check("QueryInterface(IDirect3DDevice)", wrapped.As(&s.winrtDevice)) ||
        !s.Check("CreateFence", s.device->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&s.producer))))
        return false;

    ComPtr<capture::IDirect3D11CaptureFramePoolStatics2> statics;
    if (!s.Check("activate Direct3D11CaptureFramePool", s.Activate(RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFramePool, statics)) ||
        !s.Check("CreateFreeThreaded", statics->CreateFreeThreaded(s.winrtDevice.Get(), kPixelFormat, kBuffers, s.poolSize, &s.pool)) ||
        !s.Check("CreateCaptureSession", s.pool->CreateCaptureSession(item.Get(), &s.session)))
        return false;
    auto event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event)
        return s.Check("CreateEventW(FrameArrived)", HRESULT_FROM_WIN32(GetLastError()));
    s.event = std::shared_ptr<void>(event, CloseHandle);
    auto handler = Microsoft::WRL::Make<FrameSignal>(s.event);
    if (!s.Check("allocate FrameArrived callback", handler ? S_OK : E_OUTOFMEMORY) ||
        !s.Check("add_FrameArrived", s.pool->add_FrameArrived(handler.Get(), &s.arrival)))
        return false;
    s.subscribed = true;
    ComPtr<capture::IGraphicsCaptureSession2> cursor;
    if (SUCCEEDED(s.session.As(&cursor)))
        s.Check("put_IsCursorCaptureEnabled", cursor->put_IsCursorCaptureEnabled(false));
    ComPtr<capture::IGraphicsCaptureSession3> border;
    if (SUCCEEDED(s.session.As(&border)))
    {
        const auto hr = border->put_IsBorderRequired(false);
        if (FAILED(hr) && log)
            log("WGC optional put_IsBorderRequired HRESULT=0x%08X", unsigned(hr));
    }
    return s.Check("StartCapture", s.session->StartCapture());
}

HANDLE WindowCapture::FrameEvent() const { return state_->event.get(); }

HRESULT WindowCapture::Latest(Frame& out)
{
    auto& s = *state_;
    ComPtr<capture::IDirect3D11CaptureFrame> newest;
    for (;;)
    {
        ComPtr<capture::IDirect3D11CaptureFrame> frame;
        const HRESULT hr = s.pool->TryGetNextFrame(&frame);
        if (!s.Check("TryGetNextFrame", hr))
            return hr;
        if (!frame)
            break;
        CloseCaptureObject(newest);
        newest = std::move(frame);
    }
    if (!newest)
        return S_FALSE;
    graphics::SizeInt32 size {};
    const HRESULT sizeHr = newest->get_ContentSize(&size);
    if (!s.Check("get_ContentSize", sizeHr))
        return sizeHr;
    if (size.Width <= 0 || size.Height <= 0)
        return S_FALSE;
    if (size.Width != s.poolSize.Width || size.Height != s.poolSize.Height)
    {
        CloseCaptureObject(newest);
        const HRESULT hr = s.pool->Recreate(s.winrtDevice.Get(), kPixelFormat, kBuffers, size);
        if (!s.Check("FramePool::Recreate", hr))
            return hr;
        s.poolSize = size;
        s.duplicates.Reset();
        return S_FALSE;
    }
    RECT bounds {}, client {};
    POINT origin {};
    if ((FAILED(DwmGetWindowAttribute(s.target, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) &&
         !GetWindowRect(s.target, &bounds)) ||
        !GetClientRect(s.target, &client) || !ClientToScreen(s.target, &origin))
        return S_FALSE;
    const LONG x = origin.x - bounds.left;
    const LONG y = origin.y - bounds.top;
    const LONG left = std::max(0L, x), top = std::max(0L, y);
    const LONG right = std::min(LONG(size.Width), x + client.right);
    const LONG bottom = std::min(LONG(size.Height), y + client.bottom);
    if (right <= left || bottom <= top)
        return S_FALSE;

    ComPtr<direct3d::IDirect3DSurface> surface;
    ComPtr<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess> access;
    if (!s.Check("Frame::get_Surface", newest->get_Surface(&surface)) ||
        !s.Check("QueryInterface(IDirect3DDxgiInterfaceAccess)", surface.As(&access)) ||
        !s.Check("GetInterface(ID3D11Texture2D)", access->GetInterface(IID_PPV_ARGS(&out.texture))))
        return E_FAIL;
    out.crop = {UINT(left), UINT(top), 0, UINT(right), UINT(bottom), 1};
    out.capture = std::move(newest);
    return S_OK;
}

bool WindowCapture::OpenFences(ID3D12Device* device, ID3D12Fence** fence)
{
    auto& s = *state_;
    HANDLE shared = nullptr;
    if (!s.Check("CreateSharedHandle(producer fence)", s.producer->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &shared)))
        return false;
    HRESULT hr = device->OpenSharedHandle(shared, IID_PPV_ARGS(fence));
    CloseHandle(shared);
    if (!s.Check("D3D12 OpenSharedHandle(producer fence)", hr) ||
        !s.Check("D3D12 CreateFence(return fence)", device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&s.returnFence12))) ||
        !s.Check("D3D12 CreateSharedHandle(return fence)", device->CreateSharedHandle(s.returnFence12.Get(), nullptr,
            GENERIC_ALL, nullptr, &shared)))
        return false;
    hr = s.device->OpenSharedFence(shared, IID_PPV_ARGS(&s.returnFence11));
    CloseHandle(shared);
    s.returnValue = 0;
    return s.Check("D3D11 OpenSharedFence(return fence)", hr);
}

bool WindowCapture::CreateSlot(ID3D12Device* device, UINT width, UINT height, Slot& slot,
                               ID3D12Resource** texture12)
{
    auto& s = *state_;
    D3D11_TEXTURE2D_DESC desc {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = Format;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    ComPtr<IDXGIResource1> resource;
    HANDLE shared = nullptr;
    if (!s.Check("D3D11 CreateTexture2D(shared slot)", s.device->CreateTexture2D(&desc, nullptr, &slot.texture)) ||
        !s.Check("QueryInterface(IDXGIResource1)", slot.texture.As(&resource)) ||
        !s.Check("QueryInterface(IDXGIKeyedMutex)", slot.texture.As(&slot.copyMutex)) ||
        !s.Check("IDXGIResource1 CreateSharedHandle(shared slot)", resource->CreateSharedHandle(nullptr,
            DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &shared)))
        return false;
    const HRESULT hr = device->OpenSharedHandle(shared, IID_PPV_ARGS(texture12));
    CloseHandle(shared);
    return s.Check("D3D12 OpenSharedHandle(shared slot)", hr);
}

HRESULT WindowCapture::Submit(const Frame& frame, Slot& slot, UINT64 seq, optihost::DuplicateMode mode)
{
    auto& s = *state_;
    if (s.duplicateMode != mode)
    {
        s.duplicates.Reset();
        s.duplicates.Configure(mode, s.log);
        s.duplicateMode = mode;
    }
    if (!s.duplicates.Accept(s.device.Get(), s.context.Get(), frame.texture.Get()))
        return S_FALSE;
    if (slot.consumed)
    {
        const HRESULT hr = s.context->Wait(s.returnFence11.Get(), slot.consumed);
        if (!s.Check("D3D11 Wait(return fence)", hr))
            return hr;
    }
    // Match the running Host path: only D3D11 acquires/releases key 0.
    HRESULT hr = slot.copyMutex->AcquireSync(0, 100);
    if (hr != S_OK)
    {
        hr = FAILED(hr) ? hr : HRESULT_FROM_WIN32(DWORD(hr));
        s.Check("D3D11 AcquireSync(0)", hr);
        return hr;
    }
    s.context->CopySubresourceRegion(slot.texture.Get(), 0, 0, 0, 0, frame.texture.Get(), 0, &frame.crop);
    hr = slot.copyMutex->ReleaseSync(0);
    if (!s.Check("D3D11 ReleaseSync(0)", hr))
        return hr;
    hr = s.context->Signal(s.producer.Get(), seq);
    s.context->Flush();
    s.Check("D3D11 Signal(producer fence)", hr);
    return hr;
}

HRESULT WindowCapture::MarkConsumed(ID3D12CommandQueue* queue, Slot& slot)
{
    auto& s = *state_;
    const HRESULT hr = queue->Signal(s.returnFence12.Get(), ++s.returnValue);
    if (s.Check("D3D12 Signal(return fence)", hr))
        slot.consumed = s.returnValue;
    return hr;
}
