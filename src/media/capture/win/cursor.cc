#include "capture/win/cursor.h"

namespace mvp::capture::win {
namespace {

constexpr int kHaloRadius = 18;  // At 100 % scaling
constexpr uint32_t kLeftClickColor = 0xFFC400;
constexpr uint32_t kRightClickColor = 0x4AA3FF;
constexpr float kHaloAlpha = 0.45f;

std::optional<ClickHalo> ReadClickHalo() {
    const bool left = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool right = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    if (!left && !right) {
        return std::nullopt;
    }
    return ClickHalo{MulDiv(kHaloRadius, static_cast<int>(GetDpiForSystem()), 96),
                     left ? kLeftClickColor : kRightClickColor, kHaloAlpha};
}

}  // namespace

std::optional<CursorState> CursorReader::Read(const DesktopRect& area, bool highlight_clicks) {
    CURSORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetCursorInfo(&info) || !(info.flags & CURSOR_SHOWING) || !info.hCursor) {
        return std::nullopt;
    }
    const POINT hotspot = Hotspot(info.hCursor);
    CursorState state;
    state.shape = info.hCursor;
    state.position = {info.ptScreenPos.x - area.x, info.ptScreenPos.y - area.y};
    state.origin = {state.position.x - hotspot.x, state.position.y - hotspot.y};
    if (highlight_clicks) {
        state.halo = ReadClickHalo();
    }
    return state;
}

POINT CursorReader::Hotspot(HCURSOR cursor) {
    if (cursor == cached_cursor_) {
        return cached_hotspot_;
    }
    ICONINFO icon{};
    POINT hotspot{0, 0};
    if (GetIconInfo(cursor, &icon)) {
        hotspot = {static_cast<LONG>(icon.xHotspot), static_cast<LONG>(icon.yHotspot)};
        if (icon.hbmMask) DeleteObject(icon.hbmMask);
        if (icon.hbmColor) DeleteObject(icon.hbmColor);
    }
    cached_cursor_ = cursor;
    cached_hotspot_ = hotspot;
    return hotspot;
}

}  // namespace mvp::capture::win