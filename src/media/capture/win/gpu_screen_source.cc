#include "capture/win/gpu_screen_source.h"

#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

#include <spdlog/spdlog.h>

#include "capture/win/capture_target.h"
#include "capture/win/cursor.h"
#include "capture/win/picture_source.h"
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
    float picture_origin[2]{};
    float picture_size[2]{};
    float picture_scale{1.0f};
    float padding[3]{};
};
static_assert(sizeof(ComposeConstants) == 80, "cbuffer layout");

/// How a picture of any size fits into the frame: pixel by pixel when there is
/// room, scaled down otherwise, and centered. Never scaled up.
struct Placement {
    float scale{1.0f};  // Picture pixels per frame pixel
    int x{0};
    int y{0};
};

Placement FitPicture(const SourceTexture& picture, int width, int height) {
    Placement place;
    // The frame drops a last odd row and column: cut them off, do not scale.
    if (picture.width() > width + 1 || picture.height() > height + 1) {
        place.scale = std::max(static_cast<float>(picture.width()) / width,
                               static_cast<float>(picture.height()) / height);
    }
    place.x = std::max(0, (width - static_cast<int>(std::lround(picture.width() / place.scale))) / 2);
    place.y = std::max(0, (height - static_cast<int>(std::lround(picture.height() / place.scale))) / 2);
    return place;
}

/// Whether the cursor points at `window` or something it owns (a menu).
bool PointsAt(HWND window) {
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return false;
    const HWND under = WindowFromPoint(cursor);
    return GetAncestor(under, GA_ROOT) == window || GetAncestor(under, GA_ROOTOWNER) == window;
}

/// A cursor shape as GDI draws it on black and on white, from which the
/// compose shader derives it on any background.
class CursorTextures {
  public:
    /// False when the shape cannot be read; `cursor` is only touched when it changed.
    bool Update(ID3D11Device* device, HCURSOR cursor);

    int width() const { return width_; }
    int height() const { return height_; }
    ID3D11ShaderResourceView* on_black() const { return on_black_.view(); }
    ID3D11ShaderResourceView* on_white() const { return on_white_.view(); }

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
    return out->CreateFrom(device, width_, height_, DXGI_FORMAT_B8G8R8X8_UNORM, &data);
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
    void Idle() override;

  private:
    std::unique_ptr<PictureSource> CreatePictureSource() const;
    void UpdatePicture();
    ComposeConstants DescribeFrame(bool with_cursor);
    void DescribeCursor(const Placement& place, ComposeConstants* constants);
    bool Compose(const AVFrame* target, const ComposeConstants& constants);

    const VideoCaptureOptions options_;
    gpu::GpuDevice* const device_;
    AVD3D11VADeviceContext* const hwctx_;
    std::optional<ScopedDpiAwareness> dpi_;
    std::optional<ScopedTimerResolution> timer_;
    CaptureTarget target_;

    std::unique_ptr<PictureSource> pictures_;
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
    pictures_ = CreatePictureSource();
    return true;
}

std::unique_ptr<PictureSource> GpuScreenSource::CreatePictureSource() const {
    std::unique_ptr<PictureSource> source;
    // In window mode, a method chosen by the user means the area of the screen.
    if (target_.Window() && options_.method == ScreenCaptureMethod::kAuto) {
        source = CreateWindowSource(hwctx_, target_);
    } else if (target_.Monitor()) {
        source = CreateDuplicationSource(hwctx_, target_);
    }
    return source ? std::move(source) : CreateGdiSource(hwctx_);
}

void GpuScreenSource::Close() {
    pictures_.reset();
    cursor_ = {};
    compose_.reset();
    frames_.reset();
    timer_.reset();
    dpi_.reset();
}

std::string GpuScreenSource::Description() const {
    return (pictures_ ? pictures_->Name() : std::string("nothing")) + " on the GPU, " + target_.Description();
}

void GpuScreenSource::UpdatePicture() {
    if (!pictures_->Update(target_)) {
        SPDLOG_WARN("ScreenSource: {} stopped working, switching to GDI", pictures_->Name());
        pictures_ = CreateGdiSource(hwctx_);
        pictures_->Update(target_);
    }
}

bool GpuScreenSource::Grab(MediaFrame* frame) {
    *frame = MediaFrame();
    const bool present = target_.Follow();
    if (present) {
        UpdatePicture();
    }
    AVFramePtr target;
    if (!pictures_->Latest().valid || av_hwframe_get_buffer(frames_.get(), target.get(), 0) < 0) {
        return true;
    }
    if (!Compose(target.get(), DescribeFrame(present && options_.capture_cursor))) {
        return false;
    }
    *frame = MediaFrame(target.get());
    return true;
}

void GpuScreenSource::Idle() {
    if (target_.Follow()) {
        pictures_->Idle(target_);
    }
}

ComposeConstants GpuScreenSource::DescribeFrame(bool with_cursor) {
    const Picture& picture = pictures_->Latest();
    const Placement place = FitPicture(picture.image, Width(), Height());
    ComposeConstants constants;
    constants.sdr_white = picture.sdr_white;
    constants.picture_origin[0] = static_cast<float>(place.x);
    constants.picture_origin[1] = static_cast<float>(place.y);
    constants.picture_size[0] = static_cast<float>(picture.image.width());
    constants.picture_size[1] = static_cast<float>(picture.image.height());
    constants.picture_scale = place.scale;
    // A cursor over another window that covers this one is not part of it.
    if (with_cursor && (!pictures_->ShowsWindowOnly() || PointsAt(target_.Window()))) {
        DescribeCursor(place, &constants);
    }
    return constants;
}

void GpuScreenSource::DescribeCursor(const Placement& place, ComposeConstants* constants) {
    const auto cursor = cursor_reader_.Read(target_.Rect(), options_.highlight_clicks);
    if (!cursor) {
        return;
    }
    // Follows the picture, at its own size.
    const int x = place.x + static_cast<int>(std::lround(cursor->position.x / place.scale));
    const int y = place.y + static_cast<int>(std::lround(cursor->position.y / place.scale));
    if (cursor_.Update(hwctx_->device, cursor->shape)) {
        constants->cursor_origin[0] = x - (cursor->position.x - cursor->origin.x);
        constants->cursor_origin[1] = y - (cursor->position.y - cursor->origin.y);
        constants->cursor_size[0] = cursor_.width();
        constants->cursor_size[1] = cursor_.height();
    }
    if (cursor->halo) {
        constants->halo_center[0] = x;
        constants->halo_center[1] = y;
        constants->halo_radius = static_cast<float>(cursor->halo->radius);
        constants->halo_alpha = cursor->halo->alpha;
        for (int c = 0; c < 3; ++c) {
            constants->halo_color[c] = static_cast<float>(cursor->halo->rgb >> (16 - 8 * c) & 0xFF) / 255.0f;
        }
    }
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
                   {pictures_->Latest().image.view(), cursor_.on_black(), cursor_.on_white()}, &constants);
    return true;
}

}  // namespace

std::unique_ptr<ScreenSource> CreateGpuScreenSource(const VideoCaptureOptions& options, gpu::GpuDevice* device) {
    return std::make_unique<GpuScreenSource>(options, device);
}

}  // namespace mvp::capture::win