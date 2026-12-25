#ifndef MVP_CAPTURE_WIN_CURSOR_H_
#define MVP_CAPTURE_WIN_CURSOR_H_

#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <cstdint>
#include <optional>

namespace mvp::capture::win {

/// A translucent disc behind the cursor while a mouse button is held.
struct ClickHalo {
    int radius{0};
    uint32_t rgb{0};
    float alpha{0.0f};
};

/// The mouse cursor over a captured area; positions are relative to it.
struct CursorState {
    HCURSOR shape{nullptr};
    POINT position{0, 0};  // Of the hotspot
    POINT origin{0, 0};    // Top-left corner of the image
    std::optional<ClickHalo> halo;
};

/// Reads the cursor; remembers the last shape's hotspot.
class CursorReader {
  public:
    /// Nullopt while the cursor is hidden.
    std::optional<CursorState> Read(const DesktopRect& area, bool highlight_clicks);

  private:
    POINT Hotspot(HCURSOR cursor);

    HCURSOR cached_cursor_{nullptr};
    POINT cached_hotspot_{0, 0};
};

}  // namespace mvp::capture::win

#endif  // MVP_CAPTURE_WIN_CURSOR_H_