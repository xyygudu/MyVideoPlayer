// Windows implementation of capture::ScreenSource in system memory: grabs the
// target area with DXGI desktop duplication or GDI, and draws the cursor.
#include "capture/screen_source.h"

#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <cstring>
#include <memory>
#include <optional>
#include <string>

#include <spdlog/spdlog.h>

#include "capture/win/capture_target.h"
#include "capture/win/cursor.h"
#include "capture/win/gpu_screen_source.h"
#include "capture/win/screen_grabbers.h"

namespace mvp::capture {
namespace {

class WinScreenSource : public ScreenSource {
  public:
    explicit WinScreenSource(VideoCaptureOptions options) : options_(std::move(options)) {}
    ~WinScreenSource() override { Close(); }

    bool Open() override;
    void Close() override;
    int Width() const override { return target_.Rect().width; }
    int Height() const override { return target_.Rect().height; }
    PixelFormat Format() const override { return PixelFormat::kRGB32; }
    std::string Description() const override;
    bool Grab(MediaFrame* frame) override;

  private:
    std::unique_ptr<win::ScreenGrabber> CreateGrabber();
    void UpdateCanvas();

    const VideoCaptureOptions options_;
    std::optional<win::ScopedDpiAwareness> dpi_;
    std::optional<win::ScopedTimerResolution> timer_;
    win::CaptureTarget target_;
    std::unique_ptr<win::ScreenGrabber> grabber_;
    win::DesktopCanvas canvas_;
    win::CursorReader cursor_;
    MediaFramePool pool_;
};

bool WinScreenSource::Open() {
    dpi_.emplace();
    timer_.emplace();
    if (!target_.Resolve(options_) || !canvas_.Create(Width(), Height())) {
        return false;
    }
    grabber_ = CreateGrabber();
    return true;
}

void WinScreenSource::Close() {
    grabber_.reset();
    canvas_.Release();
    timer_.reset();
    dpi_.reset();
}

std::unique_ptr<win::ScreenGrabber> WinScreenSource::CreateGrabber() {
    // A followed window may cross monitors: only GDI can grab any area.
    if (options_.method != ScreenCaptureMethod::kGdi && target_.Monitor()) {
        if (auto dxgi = win::DxgiGrabber::Create(*target_.Monitor(), Width(), Height())) {
            return dxgi;
        }
    }
    if (options_.method == ScreenCaptureMethod::kDesktopDuplication) {
        SPDLOG_WARN("ScreenSource: desktop duplication unavailable for {}, using GDI", target_.Description());
    }
    return std::make_unique<win::GdiGrabber>();
}

std::string WinScreenSource::Description() const {
    return (grabber_ ? grabber_->Name() : std::string("no grabber")) + ", " + target_.Description();
}

void WinScreenSource::UpdateCanvas() {
    if (!grabber_->Grab(target_.Rect(), &canvas_)) {
        SPDLOG_WARN("ScreenSource: {} stopped working, switching to GDI", grabber_->Name());
        grabber_ = std::make_unique<win::GdiGrabber>();
        grabber_->Grab(target_.Rect(), &canvas_);
    }
    if (options_.capture_cursor) {
        if (const auto cursor = cursor_.Read(target_.Rect(), options_.highlight_clicks)) {
            win::PaintCursor(*cursor, &canvas_);
        }
    }
    GdiFlush();
}

bool WinScreenSource::Grab(MediaFrame* frame) {
    if (target_.Follow()) {
        UpdateCanvas();
    }
    *frame = pool_.Acquire(Width(), Height(), AV_PIX_FMT_BGRA);
    if (!frame->IsValid()) {
        SPDLOG_WARN("ScreenSource: out of frame memory");
        return true;
    }
    const size_t row_bytes = static_cast<size_t>(Width()) * 4;
    for (int y = 0; y < Height(); ++y) {
        std::memcpy(frame->PlaneData(0) + static_cast<ptrdiff_t>(y) * frame->PlaneLinesize(0),
                    canvas_.bits() + static_cast<ptrdiff_t>(y) * canvas_.stride(), row_bytes);
    }
    return true;
}

}  // namespace

std::unique_ptr<ScreenSource> CreateScreenSource(const VideoCaptureOptions& options, gpu::GpuDevice* device) {
    if (device && options.method != ScreenCaptureMethod::kGdi) {
        return win::CreateGpuScreenSource(options, device);
    }
    return std::make_unique<WinScreenSource>(options);
}

}  // namespace mvp::capture