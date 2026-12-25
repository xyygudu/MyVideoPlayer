#include "capture/win/capture_target.h"

#include <spdlog/spdlog.h>

namespace mvp::capture::win {
namespace {

constexpr int kMinCaptureSize = 16;

bool Contains(const DesktopRect& outer, const DesktopRect& inner) {
    return inner.x >= outer.x && inner.y >= outer.y && inner.x + inner.width <= outer.x + outer.width &&
           inner.y + inner.height <= outer.y + outer.height;
}

std::string RectText(const DesktopRect& rect) {
    return std::to_string(rect.width) + "x" + std::to_string(rect.height) + " at (" + std::to_string(rect.x) + "," +
           std::to_string(rect.y) + ")";
}

}  // namespace

bool CaptureTarget::Resolve(const VideoCaptureOptions& options) {
    *this = {};
    const std::vector<MonitorInfo> monitors = EnumerateMonitors();
    if (options.mode == CaptureMode::kMonitor) {
        for (const MonitorInfo& m : monitors) {
            if (m.id == options.monitor_id || (options.monitor_id.empty() && m.primary)) rect_ = m.bounds;
        }
    } else if (options.mode == CaptureMode::kRegion) {
        rect_ = options.region;
    } else {
        window_ = reinterpret_cast<HWND>(options.window_id);
        if (const auto frame = WindowFrame(window_)) rect_ = *frame;
    }
    // 4:2:0 chroma needs even sizes: drop the last odd row/column.
    rect_.width &= ~1;
    rect_.height &= ~1;
    if (rect_.width < kMinCaptureSize || rect_.height < kMinCaptureSize) {
        SPDLOG_ERROR("ScreenSource: nothing to capture (target {})", RectText(rect_));
        return false;
    }
    for (const MonitorInfo& m : monitors) {
        if (!window_ && Contains(m.bounds, rect_)) monitor_ = m;
    }
    return true;
}

bool CaptureTarget::Follow() {
    if (!window_) {
        return true;
    }
    const auto frame = WindowFrame(window_);
    if (!frame) {
        if (!window_lost_) SPDLOG_INFO("ScreenSource: window minimized or closed, holding the last image");
        window_lost_ = true;
        return false;
    }
    window_lost_ = false;
    rect_.x = frame->x;
    rect_.y = frame->y;
    return true;
}

std::string CaptureTarget::Description() const {
    return RectText(rect_) + (monitor_ ? " on " + monitor_->id : "");
}

}  // namespace mvp::capture::win