// Pictures of a window by itself, through Windows.Graphics.Capture (OBS's
// "Windows 10 (1903 and up)" window capture): the compositor hands out the
// window's own surface, so other windows on top of it do not matter.
#include "capture/win/picture_source.h"

#include <combaseapi.h>
#include <roapi.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <wrl/wrappers/corewrappers.h>

#include <algorithm>
#include <chrono>

#include <spdlog/spdlog.h>

#include "capture/win/display_color.h"

namespace mvp::capture::win {
namespace {

using ABI::Windows::Graphics::SizeInt32;
using ABI::Windows::Graphics::DirectX::DirectXPixelFormat;
using ABI::Windows::Graphics::DirectX::DirectXPixelFormat_B8G8R8A8UIntNormalized;
using ABI::Windows::Graphics::DirectX::DirectXPixelFormat_R16G16B16A16Float;
using ABI::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
using ABI::Windows::Graphics::DirectX::Direct3D11::IDirect3DSurface;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HStringReference;
using ::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;
namespace wgc = ABI::Windows::Graphics::Capture;

constexpr INT32 kPoolSize = 2;
constexpr auto kFirstPictureTimeout = std::chrono::seconds(1);
// Asking the system takes milliseconds, and nothing tells when HDR is switched.
constexpr auto kColorCheckInterval = std::chrono::seconds(2);

// Joins the calling thread to the MTA, for as long as the process lives:
// GraphicsCapture.dll still runs threads of its own when a session is already
// closed, and COM unloads it under them once the last apartment is gone.
HRESULT EnterRuntime() {
    static const HRESULT result = [] {
        CO_MTA_USAGE_COOKIE never_released{};
        return CoIncrementMTAUsage(&never_released);
    }();
    return result;
}

// Frames at least as big as every monitor: a window that grows then needs no
// new pool, after which a window that does not redraw would give no frame.
SizeInt32 PoolSizeFor(SizeInt32 window) {
    for (const MonitorInfo& monitor : EnumerateMonitors()) {
        window.Width = std::max<INT32>(window.Width, monitor.bounds.width);
        window.Height = std::max<INT32>(window.Height, monitor.bounds.height);
    }
    return window;
}

class WindowSource : public PictureSource {
  public:
    WindowSource(AVD3D11VADeviceContext* hwctx, HWND window) : PictureSource(hwctx), window_(window) {}
    ~WindowSource() override;

    /// Waits for the first picture: false if the window gives none.
    bool Start();
    bool Update(const CaptureTarget& target) override;
    // A full pool holds on to old frames, and one more is drawn once there is room.
    void Idle(const CaptureTarget& target) override { Update(target); }
    bool ShowsWindowOnly() const override { return true; }
    std::string Name() const override {
        return std::string("Windows.Graphics.Capture") + (color_.hdr ? " (HDR)" : "");
    }

  private:
    bool CreateSession();
    bool ConfigureSession();
    /// Follows the window to the display it is on; true if that changes the
    /// format of the pictures.
    bool RefreshColor();
    DirectXPixelFormat PoolFormat() const {
        return color_.hdr ? DirectXPixelFormat_R16G16B16A16Float : DirectXPixelFormat_B8G8R8A8UIntNormalized;
    }
    /// For pictures of the current format.
    bool RecreatePool();
    ComPtr<wgc::IDirect3D11CaptureFrame> NewestFrame();
    /// Copies the picture in `frame`; false when frames cannot be read.
    bool UseFrame(wgc::IDirect3D11CaptureFrame* frame);
    static bool Failed(const char* what, HRESULT hr);

    const HWND window_;
    DisplayColor color_;
    HMONITOR monitor_{nullptr};
    std::chrono::steady_clock::time_point next_color_check_;

    ComPtr<IDirect3DDevice> device_;
    ComPtr<wgc::IGraphicsCaptureItem> item_;
    ComPtr<wgc::IDirect3D11CaptureFramePool> pool_;
    ComPtr<wgc::IGraphicsCaptureSession> session_;
    SizeInt32 pool_size_{};
};

template <typename T>
void CloseAndReset(ComPtr<T>& object) {  // By reference: ComPtr's operator& releases it
    ComPtr<ABI::Windows::Foundation::IClosable> closable;
    if (object && SUCCEEDED(object.As(&closable))) closable->Close();
    object.Reset();
}

WindowSource::~WindowSource() {
    CloseAndReset(session_);
    CloseAndReset(pool_);
}

bool WindowSource::Failed(const char* what, HRESULT hr) {
    SPDLOG_WARN("WindowSource: {} failed ({})", what, HresultString(hr));
    return false;
}

bool WindowSource::Start() {
    if (const HRESULT hr = EnterRuntime(); FAILED(hr)) return Failed("initializing the Windows Runtime", hr);
    RefreshColor();
    if (!CreateSession()) {
        return false;
    }
    const auto deadline = std::chrono::steady_clock::now() + kFirstPictureTimeout;
    while (!picture_.valid && std::chrono::steady_clock::now() < deadline) {
        if (const auto frame = NewestFrame()) {
            UseFrame(frame.Get());
        } else {
            Sleep(5);
        }
    }
    if (!picture_.valid) SPDLOG_WARN("WindowSource: the window gives no picture");
    return picture_.valid;
}

bool WindowSource::CreateSession() {
    ComPtr<IGraphicsCaptureItemInterop> interop;
    HRESULT hr = RoGetActivationFactory(
        HStringReference(RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureItem).Get(), IID_PPV_ARGS(&interop));
    if (SUCCEEDED(hr)) hr = interop->CreateForWindow(window_, IID_PPV_ARGS(&item_));
    if (SUCCEEDED(hr)) hr = item_->get_Size(&pool_size_);
    if (FAILED(hr)) return Failed("targeting the window", hr);
    pool_size_ = PoolSizeFor(pool_size_);

    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IInspectable> device;
    hr = hwctx_->device->QueryInterface(IID_PPV_ARGS(&dxgi_device));
    if (SUCCEEDED(hr)) hr = CreateDirect3D11DeviceFromDXGIDevice(dxgi_device.Get(), &device);
    if (SUCCEEDED(hr)) hr = device.As(&device_);
    if (FAILED(hr)) return Failed("sharing the GPU device", hr);

    // Free-threaded: frames can be polled without a message loop.
    ComPtr<wgc::IDirect3D11CaptureFramePoolStatics2> pools;
    hr = RoGetActivationFactory(
        HStringReference(RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFramePool).Get(),
        IID_PPV_ARGS(&pools));
    if (SUCCEEDED(hr)) hr = pools->CreateFreeThreaded(device_.Get(), PoolFormat(), kPoolSize, pool_size_, &pool_);
    if (SUCCEEDED(hr)) hr = pool_->CreateCaptureSession(item_.Get(), &session_);
    if (FAILED(hr)) return Failed("creating the capture session", hr);
    if (!ConfigureSession()) {
        return false;
    }
    hr = session_->StartCapture();
    return SUCCEEDED(hr) || Failed("starting the capture", hr);
}

bool WindowSource::ConfigureSession() {
    // The cursor is drawn by the compose pass, with the click halo.
    ComPtr<wgc::IGraphicsCaptureSession2> cursor_options;
    HRESULT hr = session_.As(&cursor_options);
    if (SUCCEEDED(hr)) hr = cursor_options->put_IsCursorCaptureEnabled(FALSE);
    if (FAILED(hr)) return Failed("leaving out the cursor", hr);  // Before Windows 10 2004
    // Windows 11: no yellow frame around the window. It is never in the picture.
    ComPtr<wgc::IGraphicsCaptureSession3> border_options;
    if (SUCCEEDED(session_.As(&border_options))) border_options->put_IsBorderRequired(FALSE);
    return true;
}

bool WindowSource::RefreshColor() {
    const HMONITOR monitor = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
    const auto now = std::chrono::steady_clock::now();
    if (monitor == monitor_ && now < next_color_check_) {
        return false;
    }
    monitor_ = monitor;
    next_color_check_ = now + kColorCheckInterval;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) {
        return false;
    }
    const bool was_hdr = color_.hdr;
    color_ = QueryDisplayColor(ToUtf8(info.szDevice));
    return color_.hdr != was_hdr;
}

bool WindowSource::RecreatePool() {
    const HRESULT hr = pool_->Recreate(device_.Get(), PoolFormat(), kPoolSize, pool_size_);
    return SUCCEEDED(hr) || Failed("changing the format of the frames", hr);
}

bool WindowSource::Update(const CaptureTarget& /*target*/) {
    if (RefreshColor() && !RecreatePool()) {
        return false;
    }
    const auto frame = NewestFrame();
    return !frame || UseFrame(frame.Get());  // No frame: nothing new was drawn
}

ComPtr<wgc::IDirect3D11CaptureFrame> WindowSource::NewestFrame() {
    ComPtr<wgc::IDirect3D11CaptureFrame> newest;
    for (;;) {
        ComPtr<wgc::IDirect3D11CaptureFrame> next;
        if (FAILED(pool_->TryGetNextFrame(&next)) || !next) {
            return newest;
        }
        CloseAndReset(newest);  // Back to the pool at once
        newest = std::move(next);
    }
}

bool WindowSource::UseFrame(wgc::IDirect3D11CaptureFrame* frame) {
    SizeInt32 content{};
    ComPtr<IDirect3DSurface> surface;
    ComPtr<IDirect3DDxgiInterfaceAccess> access;
    ComPtr<ID3D11Texture2D> texture;
    HRESULT hr = frame->get_ContentSize(&content);
    if (SUCCEEDED(hr)) hr = frame->get_Surface(&surface);
    if (SUCCEEDED(hr)) hr = surface.As(&access);
    if (SUCCEEDED(hr)) hr = access->GetInterface(IID_PPV_ARGS(&texture));
    if (FAILED(hr)) return Failed("reading a frame", hr);
    if (content.Width <= 0 || content.Height <= 0) return true;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    const UINT width = std::min(static_cast<UINT>(content.Width), desc.Width);
    const UINT height = std::min(static_cast<UINT>(content.Height), desc.Height);
    picture_.valid = false;
    if (!picture_.image.Prepare(hwctx_->device, static_cast<int>(width), static_cast<int>(height), desc.Format)) {
        return true;
    }
    // A frame may still have the format from before HDR was switched.
    picture_.SetColor(desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? color_ : DisplayColor{});
    const D3D11_BOX box{0, 0, 0, width, height, 1};
    const gpu::d3d11::ContextLock lock(hwctx_);
    hwctx_->device_context->CopySubresourceRegion(picture_.image.texture(), 0, 0, 0, 0, texture.Get(), 0, &box);
    picture_.valid = true;
    return true;
}

}  // namespace

std::unique_ptr<PictureSource> CreateWindowSource(AVD3D11VADeviceContext* hwctx, const CaptureTarget& target) {
    if (!target.Window()) {
        return nullptr;
    }
    auto source = std::make_unique<WindowSource>(hwctx, target.Window());
    return source->Start() ? std::move(source) : nullptr;
}

}  // namespace mvp::capture::win