// Pictures of an area of the screen: desktop duplication and GDI.
#include "capture/win/picture_source.h"

#include <spdlog/spdlog.h>

#include "capture/win/desktop_duplicator.h"
#include "capture/win/screen_grabbers.h"

namespace mvp::capture::win {

// --- SourceTexture ---

bool SourceTexture::Prepare(ID3D11Device* device, int width, int height, DXGI_FORMAT format) {
    if (texture_ && width == width_ && height == height_ && format == format_) {
        return true;
    }
    return CreateFrom(device, width, height, format, nullptr);
}

bool SourceTexture::CreateFrom(ID3D11Device* device, int width, int height, DXGI_FORMAT format,
                               const D3D11_SUBRESOURCE_DATA* pixels) {
    *this = {};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device->CreateTexture2D(&desc, pixels, &texture_)) ||
        FAILED(device->CreateShaderResourceView(texture_.Get(), nullptr, &view_))) {
        SPDLOG_ERROR("ScreenSource: cannot create a {}x{} texture", width, height);
        *this = {};
        return false;
    }
    width_ = width;
    height_ = height;
    format_ = format;
    return true;
}

namespace {

class DuplicationSource : public PictureSource {
  public:
    DuplicationSource(AVD3D11VADeviceContext* hwctx, const MonitorInfo& monitor)
        : PictureSource(hwctx), monitor_(monitor), duplicator_(hwctx->device, monitor.id, /*accepts_hdr=*/true) {}

    bool Start() { return duplicator_.Start(); }
    bool Update(const CaptureTarget& target) override;
    std::string Name() const override {
        return std::string("DXGI desktop duplication") + (duplicator_.Color().hdr ? " (HDR)" : "");
    }

  private:
    const MonitorInfo monitor_;
    DesktopDuplicator duplicator_;
};

bool DuplicationSource::Update(const CaptureTarget& target) {
    return duplicator_.Acquire([&](ID3D11Texture2D* desktop, const D3D11_TEXTURE2D_DESC& desc) {
        const DesktopRect& area = target.Rect();
        picture_.valid = false;
        if (!picture_.image.Prepare(hwctx_->device, area.width, area.height, desc.Format)) return;
        const DisplayColor& color = duplicator_.Color();
        picture_.sdr_white = color.hdr ? color.sdr_white : 0.0f;
        const gpu::d3d11::ContextLock lock(hwctx_);
        picture_.valid = CopyDesktopArea(hwctx_->device_context, desktop, desc, monitor_.bounds, area,
                                         picture_.image.texture());
    });
}

class GdiSource : public PictureSource {
  public:
    explicit GdiSource(AVD3D11VADeviceContext* hwctx) : PictureSource(hwctx) {}

    bool Update(const CaptureTarget& target) override;
    std::string Name() const override { return "GDI"; }

  private:
    GdiGrabber gdi_;
    DesktopCanvas canvas_;
};

bool GdiSource::Update(const CaptureTarget& target) {
    const DesktopRect& area = target.Rect();
    if ((canvas_.width() == 0 && !canvas_.Create(area.width, area.height)) ||
        !picture_.image.Prepare(hwctx_->device, area.width, area.height, DXGI_FORMAT_B8G8R8A8_UNORM)) {
        return true;  // There is no other way left: try again next time
    }
    gdi_.Grab(area, &canvas_);
    GdiFlush();
    const gpu::d3d11::ContextLock lock(hwctx_);
    hwctx_->device_context->UpdateSubresource(picture_.image.texture(), 0, nullptr, canvas_.bits(),
                                              static_cast<UINT>(canvas_.stride()), 0);
    picture_.valid = true;
    return true;
}

}  // namespace

std::unique_ptr<PictureSource> CreateDuplicationSource(AVD3D11VADeviceContext* hwctx, const CaptureTarget& target) {
    if (!target.Monitor()) {
        return nullptr;
    }
    auto source = std::make_unique<DuplicationSource>(hwctx, *target.Monitor());
    return source->Start() ? std::move(source) : nullptr;
}

std::unique_ptr<PictureSource> CreateGdiSource(AVD3D11VADeviceContext* hwctx) {
    return std::make_unique<GdiSource>(hwctx);
}

}  // namespace mvp::capture::win