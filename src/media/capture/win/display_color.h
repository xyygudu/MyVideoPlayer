#ifndef MVP_CAPTURE_WIN_DISPLAY_COLOR_H_
#define MVP_CAPTURE_WIN_DISPLAY_COLOR_H_

#include <string>

namespace mvp::capture::win {

/// How Windows composes a monitor's desktop.
struct DisplayColor {
    /// HDR: the desktop is linear light where 1.0 means 80 nits. Reading it
    /// as 8-bit BGRA (IDXGIOutput1::DuplicateOutput) clips everything
    /// brighter, which is most of an ordinary desktop.
    bool hdr{false};
    /// Linear value of SDR white on an HDR desktop (3.0 = 240 nits).
    float sdr_white{1.0f};
    /// Linear value up to which highlights are told apart.
    float peak{1.0f};
};

/// The current state of monitor `monitor_id` (MonitorInfo::id). The user can
/// change it at any time; the duplication is lost when that happens.
DisplayColor QueryDisplayColor(const std::string& monitor_id);

bool AnyHdrDisplay();

}  // namespace mvp::capture::win

#endif  // MVP_CAPTURE_WIN_DISPLAY_COLOR_H_
