#include "capture/win/gpu_screen_source.h"

#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <optional>
#include <string>
#include <utility>

#include <spdlog/spdlog.h>

#include "capture/win/capture_target.h"
#include "capture/win/cursor.h"
#include "capture/win/desktop_duplicator.h"
#include "capture/win/screen_grabbers.h"
#include "gpu/d3d11_render.h"
#include "gpu/gpu_device.h"
// Bytecode generated from gpu/shaders/*.hlsl by fxc at build time.
#include "gpu/shaders/kDesktopComposePs.h"

namespace mvp::capture::win {
namespace {

using Microsoft::WRL::ComPtr;

struct ComposeConstants {  // Mirrors cbuffer ComposeConstants (desktop_compose_ps.hlsl)
    int32_t cursor_origin[2]{};
    int32_t cursor_size[2]{};
    int32_t halo_center[2]{};
    float halo_radius{0.0f};
    float halo_alpha{0.0f};
    float halo_color[3]{};
    float sdr_white{0.0f};
};
static_assert(sizeof(ComposeConstants) == 48, "cbuffer layout");

/// A texture shaders read, filled by copies.
struct SourceTexture {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;

    bool Create(ID3D11Device* device, int width, int height, DXGI_FORMAT format, const D3D11_SUBRESOURCE_DATA* data);
};

bool SourceTexture::Create(ID3D11Device* device, int width, int height, DXGI_FORMAT format,
                           const D3D11_SUBRESOURCE_DATA* data) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    return SUCCEEDED(device->CreateTexture2D(&desc, data, texture.ReleaseAndGetAddressOf())) &&
           SUCCEEDED(device->CreateShaderResourceView(texture.Get(), nullptr, view.ReleaseAndGetAddressOf()));
}

/// A cursor shape as GDI draws it on black and on white, from which the
/// compose shader derives it on any background.
class CursorTextures {
  public:
    /// False when the shape cannot be read; `cursor` is only touched when it changed.
    bool Update(ID3D11Device* device, HCURSOR cursor);

    int width() const { return width_; }
    int height() const { return height_; }
    ID3D11ShaderResourceView* on_black() const { return on_black_.view.Get(); }
    ID3D11ShaderResourceView* on_white() const { return on_white_.view.Get(); }

  private:
    bool ReadSize(HCURSOR cursor);
    bool Render(ID3D11Device* device, HCURSOR cursor, int background, SourceTexture* out) const;

    HCURSOR cursor_{nullptr};
    bool valid_{false};
    int width_{0};
    int height_{0};
    SourceTexture on_black_;
    SourceTexture on_white_;
};

bool CursorTextures::Update(ID3D11Device* device, HCURSOR cursor) {
    if (cursor != cursor_) {
        cursor_ = cursor;
        valid_ = ReadSize(cursor) && Render(device, cursor, BLACK_BRUSH, &on_black_) &&
                 Render(device, cursor, WHITE_BRUSH, &on_white_);
    }
    return valid_;
}

bool CursorTextures::ReadSize(HCURSOR cursor) {
    ICONINFO icon{};
    if (!GetIconInfo(cursor, &icon)) {
        return false;
    }
    BITMAP bitmap{};
    GetObjectW(icon.hbmColor ? icon.hbmColor : icon.hbmMask, sizeof(bitmap), &bitmap);
    width_ = bitmap.bmWidth;
    height_ = icon.hbmColor ? bitmap.bmHeight : bitmap.bmHeight / 2;  // AND and XOR masks, stacked
    if (icon.hbmColor) DeleteObject(icon.hbmColor);
    if (icon.hbmMask) DeleteObject(icon.hbmMask);
    return width_ > 0 && height_ > 0;
}

bool CursorTextures::Render(ID3D11Device* device, HCURSOR cursor, int background, SourceTexture* out) const {
    DesktopCanvas canvas;
    if (!canvas.Create(width_, height_)) {
        return false;
    }
    const RECT area{0, 0, width_, height_};
    FillRect(canvas.dc(), &area, static_cast<HBRUSH>(GetStockObject(background)));
    DrawIconEx(canvas.dc(), 0, 0, cursor, 0, 0, 0, nullptr, DI_NORMAL);
    GdiFlush();
    const D3D11_SUBRESOURCE_DATA data{canvas.bits(), static_cast<UINT>(canvas.stride()), 0};
    return out->Create(device, width_, height_, DXGI_FORMAT_B8G8R8X8_UNORM, &data);
}

class GpuScreenSource : public ScreenSource {
  public:
    GpuScreenSource(VideoCaptureOptions options, gpu::GpuDevice* device)
        : options_(std::move(options)), device_(device), hwctx_(gpu::d3d11::DeviceHwctx(device->DeviceRef())) {}
    ~GpuScreenSource() override { Close(); }

    bool Open() override;
    void Close() override;
    int Width() const override { return target_.Rect().width; }
    int Height() const override { return target_.Rect().height; }
    PixelFormat Format() const override { return device_->Domain(); }
    std::string Description() const override;
    bool Grab(MediaFrame* frame) override;

  private:
    /// Brings desktop_ up to date.
    void UpdateDesktop();
    bool UpdateByDuplication();
    void UpdateByGdi();
    /// Makes desktop_ hold textures of `format`.
    bool PrepareDesktop(DXGI_FORMAT format);
    ComposeConstants DescribePicture(bool with_cursor);
    bool Compose(const AVFrame* target, const ComposeConstants& constants);

    const VideoCaptureOptions options_;
    gpu::GpuDevice* const device_;
    AVD3D11VADeviceContext* const hwctx_;
    std::optional<ScopedDpiAwareness> dpi_;
    std::optional<ScopedTimerResolution> timer_;
    CaptureTarget target_;

    std::optional<DesktopDuplicator> duplicator_;  // Empty: GDI
    GdiGrabber gdi_;
    DesktopCanvas canvas_;  // GDI only
    SourceTexture desktop_;  // The latest image of the area
    DXGI_FORMAT desktop_format_{DXGI_FORMAT_UNKNOWN};
    bool has_image_{false};
    float sdr_white_{0.0f};  // Of desktop_; 0: 8-bit sRGB

    CursorReader cursor_reader_;
    CursorTextures cursor_;
    std::unique_ptr<gpu::d3d11::FullscreenPass> compose_;
    AVBufferRefPtr frames_;
};

bool GpuScreenSource::Open() {
    dpi_.emplace();
    timer_.emplace();
    if (!target_.Resolve(options_)) {
        return false;
    }
    frames_ = gpu::d3d11::CreateRenderFramePool(device_->DeviceRef(), AV_PIX_FMT_BGRA, Width(), Height());
    compose_ = gpu::d3d11::FullscreenPass::Create(hwctx_->device, kDesktopComposePs, sizeof(kDesktopComposePs),
                                                  sizeof(ComposeConstants));
    if (!frames_ || !compose_) {
        return false;
    }
    if (target_.Monitor()) {
        duplicator_.emplace(hwctx_->device, target_.Monitor()->id, /*accepts_hdr=*/true);
        if (!duplicator_->Start()) duplicator_.reset();
    }
    return true;
}

void GpuScreenSource::Close() {
    duplicator_.reset();
    canvas_.Release();
    desktop_ = {};
    desktop_format_ = DXGI_FORMAT_UNKNOWN;
    has_image_ = false;
    compose_.reset();
    frames_.reset();
    timer_.reset();
    dpi_.reset();
}

std::string GpuScreenSource::Description() const {
    const bool hdr = duplicator_ && duplicator_->Color().hdr;
    return std::string(duplicator_ ? "DXGI desktop duplication" : "GDI") + (hdr ? " (HDR)" : "") + " on the GPU, " +
           target_.Description();
}

void GpuScreenSource::UpdateDesktop() {
    if (duplicator_ && !UpdateByDuplication()) {
        SPDLOG_WARN("ScreenSource: desktop duplication stopped working, switching to GDI");
        duplicator_.reset();
    }
    if (!duplicator_) {
        UpdateByGdi();
    }
}

bool GpuScreenSource::UpdateByDuplication() {
    return duplicator_->Acquire([this](ID3D11Texture2D* image, const D3D11_TEXTURE2D_DESC& desc) {
        if (!PrepareDesktop(desc.Format)) return;
        const DisplayColor& color = duplicator_->Color();
        sdr_white_ = color.hdr ? color.sdr_white : 0.0f;
        const gpu::d3d11::ContextLock lock(hwctx_);
        has_image_ |= CopyDesktopArea(hwctx_->device_context, image, desc, target_.Monitor()->bounds, target_.Rect(),
                                      desktop_.texture.Get());
    });
}

void GpuScreenSource::UpdateByGdi() {
    if (canvas_.width() == 0 && !canvas_.Create(Width(), Height())) return;
    if (!PrepareDesktop(DXGI_FORMAT_B8G8R8A8_UNORM)) return;
    gdi_.Grab(target_.Rect(), &canvas_);
    GdiFlush();
    sdr_white_ = 0.0f;
    has_image_ = true;
    const gpu::d3d11::ContextLock lock(hwctx_);
    hwctx_->device_context->UpdateSubresource(desktop_.texture.Get(), 0, nullptr, canvas_.bits(),
                                              static_cast<UINT>(canvas_.stride()), 0);
}

bool GpuScreenSource::PrepareDesktop(DXGI_FORMAT format) {
    if (desktop_format_ == format) {
        return true;
    }
    has_image_ = false;
    desktop_format_ = DXGI_FORMAT_UNKNOWN;
    if (!desktop_.Create(hwctx_->device, Width(), Height(), format, nullptr)) {
        SPDLOG_ERROR("ScreenSource: cannot create a {}x{} texture", Width(), Height());
        return false;
    }
    desktop_format_ = format;
    return true;
}

bool GpuScreenSource::Grab(MediaFrame* frame) {
    *frame = MediaFrame();
    const bool present = target_.Follow();
    if (present) {
        UpdateDesktop();
    }
    AVFramePtr target;
    if (!has_image_ || av_hwframe_get_buffer(frames_.get(), target.get(), 0) < 0) {
        return true;
    }
    if (!Compose(target.get(), DescribePicture(present && options_.capture_cursor))) {
        return false;
    }
    *frame = MediaFrame(target.get());
    return true;
}

ComposeConstants GpuScreenSource::DescribePicture(bool with_cursor) {
    ComposeConstants constants;
    constants.sdr_white = sdr_white_;
    const auto cursor =
        with_cursor ? cursor_reader_.Read(target_.Rect(), options_.highlight_clicks) : std::nullopt;
    if (!cursor) {
        return constants;
    }
    if (cursor_.Update(hwctx_->device, cursor->shape)) {
        constants.cursor_origin[0] = cursor->origin.x;
        constants.cursor_origin[1] = cursor->origin.y;
        constants.cursor_size[0] = cursor_.width();
        constants.cursor_size[1] = cursor_.height();
    }
    if (cursor->halo) {
        constants.halo_center[0] = cursor->position.x;
        constants.halo_center[1] = cursor->position.y;
        constants.halo_radius = static_cast<float>(cursor->halo->radius);
        constants.halo_alpha = cursor->halo->alpha;
        for (int c = 0; c < 3; ++c) {
            constants.halo_color[c] = static_cast<float>(cursor->halo->rgb >> (16 - 8 * c) & 0xFF) / 255.0f;
        }
    }
    return constants;
}

bool GpuScreenSource::Compose(const AVFrame* target, const ComposeConstants& constants) {
    ComPtr<ID3D11RenderTargetView> view;
    const HRESULT hr =
        hwctx_->device->CreateRenderTargetView(gpu::d3d11::FrameTexture(target), nullptr, &view);
    if (FAILED(hr)) {
        SPDLOG_ERROR("ScreenSource: rendering failed ({}, device state {})", HresultString(hr),
                     HresultString(hwctx_->device->GetDeviceRemovedReason()));
        return false;
    }
    const gpu::d3d11::ContextLock lock(hwctx_);
    compose_->Draw(hwctx_->device_context, view.Get(), static_cast<UINT>(Width()), static_cast<UINT>(Height()),
                   {desktop_.view.Get(), cursor_.on_black(), cursor_.on_white()}, &constants);
    return true;
}

}  // namespace

std::unique_ptr<ScreenSource> CreateGpuScreenSource(const VideoCaptureOptions& options, gpu::GpuDevice* device) {
    return std::make_unique<GpuScreenSource>(options, device);
}

}  // namespace mvp::capture::win