#ifndef MVP_APP_REGION_GEOMETRY_H_
#define MVP_APP_REGION_GEOMETRY_H_

#include <optional>
#include <vector>

#include "mvp/capture_devices.h"

/// Pure geometry rules for the interactive recording region frame and its
/// companion control bar. Kept free of Qt types so unit tests can exercise
/// every hit-test, monitor-clamping and edge-avoidance case directly.
namespace region_geometry {

struct IntPoint {
    int x{0};
    int y{0};
};

struct IntSize {
    int width{0};
    int height{0};
};

using IntRect = mvp::DesktopRect;

/// Hit-test zones on the outer band of `RegionFrame` in interactive mode.
enum class HitZone {
    kNone,  // Inside the hollow capture area or outside the widget
    kMove,  // Border segment between resize handles
    kTopLeft,
    kTop,
    kTopRight,
    kRight,
    kBottomRight,
    kBottom,
    kBottomLeft,
    kLeft,
};

inline constexpr int kInteractiveMargin = 10;     // Logical px around the capture rect
inline constexpr int kInteractiveBorder = 2;      // Logical px
inline constexpr int kLockedBorder = 3;           // Logical px
inline constexpr int kHandleSize = 8;             // Logical px square handle
inline constexpr int kMinRegionSize = 16;         // Physical/logical min side
inline constexpr int kMinEdgeForMidHandles = 36;  // Hide midpoint handles below this

/// Visual handle rectangles in `RegionFrame` local coordinates.
/// All rectangles lie strictly outside `[margin, margin + inner_size)`.
std::vector<IntRect> FrameHandleRects(IntSize inner_size, int margin = kInteractiveMargin);

/// Classifies `local_pos` within a `RegionFrame` of inner size `inner_size`
/// and outer band `margin`. The inner capture rectangle always returns kNone.
HitZone HitTestFrame(IntSize inner_size, IntPoint local_pos, int margin = kInteractiveMargin);

/// Clamps `rect` so its size is at least `min_size` (bounded by `monitor`)
/// and its bounds lie completely inside `monitor`.
mvp::DesktopRect ClampToMonitor(mvp::DesktopRect rect, const mvp::DesktopRect& monitor,
                                int min_size = kMinRegionSize);

/// Ensures `rect` lies inside one of `monitors` (preferring the monitor
/// holding its center, else the primary monitor). Nullopt if `monitors` is empty.
std::optional<mvp::DesktopRect> ClampToMonitors(mvp::DesktopRect rect,
                                                const std::vector<mvp::MonitorInfo>& monitors,
                                                int min_size = kMinRegionSize);

/// Applies drag delta `(dx, dy)` to `start` according to `zone`, keeping the
/// opposite edges anchored, size >= `min_size`, and bounds inside `monitor`.
mvp::DesktopRect ClampResize(const mvp::DesktopRect& start, HitZone zone, int dx, int dy,
                             const mvp::DesktopRect& monitor, int min_size = kMinRegionSize);

/// Drags start on the band outside the region, so a cursor stopped by the
/// screen edge leaves a gap the region could never close. Pulls the sides
/// that `zone` moves onto each edge of `monitor` the cursor has reached.
mvp::DesktopRect SnapToReachedEdges(mvp::DesktopRect rect, HitZone zone, IntPoint cursor,
                                    const mvp::DesktopRect& monitor);

/// Three-tier edge-avoiding position (global logical coordinates) for the
/// companion control bar: above top-left -> below bottom-left -> inside top-left,
/// horizontally clamped within `screen_available`.
IntPoint ComputeControlBarPosition(const IntRect& inner_rect, int frame_margin,
                                   IntSize bar_size, const IntRect& screen_available);

}  // namespace region_geometry

#endif  // MVP_APP_REGION_GEOMETRY_H_
