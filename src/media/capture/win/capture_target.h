#ifndef MVP_CAPTURE_WIN_CAPTURE_TARGET_H_
#define MVP_CAPTURE_WIN_CAPTURE_TARGET_H_

#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <optional>
#include <string>

#include "mvp/record_options.h"

namespace mvp::capture::win {

/// The desktop area a recording covers: a monitor, a region, or wherever a
/// window currently is. Needs per-monitor DPI awareness on the calling thread.
class CaptureTarget {
  public:
    /// Finds the area; false (and logged) when it is empty or gone.
    bool Resolve(const VideoCaptureOptions& options);
    /// Follows the window, if the target is one; its size stays as resolved.
    /// False while the window is minimized or closed: keep the last image.
    bool Follow();

    /// Even width and height, as encoders want them.
    const DesktopRect& Rect() const { return rect_; }
    /// The monitor holding the whole area, unless the target can move away
    /// from it; nullopt then.
    const std::optional<MonitorInfo>& Monitor() const { return monitor_; }
    /// The window, if the target is one.
    HWND Window() const { return window_; }
    /// "1280x720 at (0,0) on \\.\DISPLAY1", for logs.
    std::string Description() const;

  private:
    DesktopRect rect_;
    std::optional<MonitorInfo> monitor_;
    HWND window_{nullptr};
    bool window_lost_{false};
};

}  // namespace mvp::capture::win

#endif  // MVP_CAPTURE_WIN_CAPTURE_TARGET_H_