#include "capture/win/screen_grabbers.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include <spdlog/spdlog.h>

#include "gpu/d3d11_render.h"
#include "video/pixel_ops.h"

namespace mvp::capture::win {

// --- DesktopCanvas ---

DesktopCanvas::~DesktopCanvas() { Release(); }

bool DesktopCanvas::Create(int width, int height) {
    Release();
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;  // Top-down rows
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    dc_ = CreateCompatibleDC(nullptr);
    bitmap_ = dc_ ? CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!bitmap_ || !bits) {
        SPDLOG_ERROR("DesktopCanvas: cannot allocate a {}x{} bitmap", width, height);
        Release();
        return false;
    }
    previous_ = SelectObject(dc_, bitmap_);
    bits_ = static_cast<uint8_t*>(bits);
    width_ = width;
    height_ = height;
    return true;
}

void DesktopCanvas::Release() {
    if (dc_ && previous_) SelectObject(dc_, previous_);
    if (bitmap_) DeleteObject(bitmap_);
    if (dc_) DeleteDC(dc_);
    dc_ = nullptr;
    bitmap_ = nullptr;
    previous_ = nullptr;
    bits_ = nullptr;
    width_ = height_ = 0;
}

// --- GdiGrabber ---

GdiGrabber::GdiGrabber() : screen_dc_(GetDC(nullptr)) {}

GdiGrabber::~GdiGrabber() {
    if (screen_dc_) ReleaseDC(nullptr, screen_dc_);
}

bool GdiGrabber::Grab(const DesktopRect& rect, DesktopCanvas* canvas) {
    // CAPTUREBLT includes layered windows (menus, tooltips) like ffmpeg's gdigrab.
    if (!BitBlt(canvas->dc(), 0, 0, canvas->width(), canvas->height(), screen_dc_, rect.x, rect.y,
                SRCCOPY | CAPTUREBLT)) {
        // Fails transiently on the secure desktop (UAC, lock screen): keep the last image.
        SPDLOG_DEBUG("GdiGrabber: BitBlt failed ({})", GetLastError());
    }
    return true;
}

// --- DxgiGrabber ---

std::unique_ptr<DxgiGrabber> DxgiGrabber::Create(const MonitorInfo& monitor, int width, int height) {
    ComPtr<ID3D11Device> device = gpu::d3d11::CreateDeviceForDisplay(monitor.id);
    if (!device) {
        return nullptr;
    }
    std::unique_ptr<DxgiGrabber> grabber(new DxgiGrabber(std::move(device), monitor, width, height));
    return grabber->CreateStaging() && grabber->duplicator_.Start() ? std::move(grabber) : nullptr;
}

DxgiGrabber::DxgiGrabber(ComPtr<ID3D11Device> device, const MonitorInfo& monitor, int width, int height)
    : monitor_(monitor),
      width_(width),
      height_(height),
      device_(std::move(device)),
      duplicator_(device_.Get(), monitor.id, /*accepts_hdr=*/false) {
    device_->GetImmediateContext(&context_);
}

bool DxgiGrabber::CreateStaging() {
    D3D11_TEXTURE2D_DESC staging{};
    staging.Width = static_cast<UINT>(width_);
    staging.Height = static_cast<UINT>(height_);
    staging.MipLevels = staging.ArraySize = 1;
    staging.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    staging.SampleDesc.Count = 1;
    staging.Usage = D3D11_USAGE_STAGING;
    staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    return SUCCEEDED(device_->CreateTexture2D(&staging, nullptr, &staging_));
}

bool DxgiGrabber::Grab(const DesktopRect& rect, DesktopCanvas* canvas) {
    const bool alive = duplicator_.Acquire([&](ID3D11Texture2D* desktop, const D3D11_TEXTURE2D_DESC& desc) {
        has_image_ |= CopyDesktopArea(context_.Get(), desktop, desc, monitor_.bounds, rect, staging_.Get());
    });
    if (alive && has_image_) {
        CopyStagingTo(canvas);
    }
    return alive;
}

void DxgiGrabber::CopyStagingTo(DesktopCanvas* canvas) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return;
    const auto* src = static_cast<const uint8_t*>(mapped.pData);
    const size_t row_bytes = static_cast<size_t>(std::min(width_, canvas->width())) * 4;
    const int rows = std::min(height_, canvas->height());
    for (int y = 0; y < rows; ++y) {
        std::memcpy(canvas->bits() + static_cast<ptrdiff_t>(y) * canvas->stride(),
                    src + static_cast<size_t>(y) * mapped.RowPitch, row_bytes);
    }
    context_->Unmap(staging_.Get(), 0);
}

// --- Helpers ---

bool CopyDesktopArea(ID3D11DeviceContext* context, ID3D11Texture2D* desktop, const D3D11_TEXTURE2D_DESC& desc,
                     const DesktopRect& monitor, const DesktopRect& area, ID3D11Texture2D* target) {
    D3D11_BOX box{};
    box.left = static_cast<UINT>(std::max(0, area.x - monitor.x));
    box.top = static_cast<UINT>(std::max(0, area.y - monitor.y));
    box.right = std::min<UINT>(box.left + static_cast<UINT>(area.width), desc.Width);
    box.bottom = std::min<UINT>(box.top + static_cast<UINT>(area.height), desc.Height);
    box.back = 1;
    if (box.right <= box.left || box.bottom <= box.top) {
        return false;
    }
    context->CopySubresourceRegion(target, 0, 0, 0, 0, desktop, 0, &box);
    return true;
}

void PaintCursor(const CursorState& cursor, DesktopCanvas* canvas) {
    if (cursor.halo) {
        GdiFlush();  // The grabbed pixels must be in memory before touching them.
        const pixel_ops::BgraImage image{canvas->bits(), canvas->width(), canvas->height(), canvas->stride()};
        pixel_ops::BlendDiscBgra(image, cursor.position.x, cursor.position.y, cursor.halo->radius, cursor.halo->rgb,
                                 cursor.halo->alpha);
    }
    DrawIconEx(canvas->dc(), cursor.origin.x, cursor.origin.y, cursor.shape, 0, 0, 0, nullptr, DI_NORMAL);
    GdiFlush();
}

}  // namespace mvp::capture::win