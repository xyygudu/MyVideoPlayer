#include "region_geometry.h"

#include <algorithm>

namespace region_geometry {
namespace {

constexpr int kCornerExtraReach = 6;   // Logical px past `margin` for corner grabs
constexpr int kMidHitHalfSpan = 7;     // Logical px -> 14 px hit width on midpoints
constexpr int kBarGap = 6;             // Logical px between frame and companion bar
constexpr int kScreenEdgePadding = 4;  // Logical px inset from screen work area edges
constexpr int kEdgeReach = 3;          // Physical px: logical cursor positions round on scaled screens

bool ContainsPoint(const IntRect& rect, IntPoint pt) {
    return pt.x >= rect.x && pt.x < rect.x + rect.width &&
           pt.y >= rect.y && pt.y < rect.y + rect.height;
}

bool AdjustsLeft(HitZone zone) {
    return zone == HitZone::kTopLeft || zone == HitZone::kLeft || zone == HitZone::kBottomLeft;
}

bool AdjustsRight(HitZone zone) {
    return zone == HitZone::kTopRight || zone == HitZone::kRight || zone == HitZone::kBottomRight;
}

bool AdjustsTop(HitZone zone) {
    return zone == HitZone::kTopLeft || zone == HitZone::kTop || zone == HitZone::kTopRight;
}

bool AdjustsBottom(HitZone zone) {
    return zone == HitZone::kBottomLeft || zone == HitZone::kBottom || zone == HitZone::kBottomRight;
}

HitZone HitTestCorners(IntSize outer, IntPoint pt, int reach) {
    const bool near_left = pt.x < reach;
    const bool near_right = pt.x >= outer.width - reach;
    const bool near_top = pt.y < reach;
    const bool near_bottom = pt.y >= outer.height - reach;
    if (near_left && near_top) return HitZone::kTopLeft;
    if (near_right && near_top) return HitZone::kTopRight;
    if (near_right && near_bottom) return HitZone::kBottomRight;
    if (near_left && near_bottom) return HitZone::kBottomLeft;
    return HitZone::kNone;
}

HitZone HitTestMidpoints(IntSize inner, int margin, IntPoint pt) {
    const int mid_x = margin + inner.width / 2;
    const int mid_y = margin + inner.height / 2;
    if (inner.width >= kMinEdgeForMidHandles &&
        pt.x >= mid_x - kMidHitHalfSpan && pt.x < mid_x + kMidHitHalfSpan) {
        if (pt.y < margin) return HitZone::kTop;
        if (pt.y >= margin + inner.height) return HitZone::kBottom;
    }
    if (inner.height >= kMinEdgeForMidHandles &&
        pt.y >= mid_y - kMidHitHalfSpan && pt.y < mid_y + kMidHitHalfSpan) {
        if (pt.x < margin) return HitZone::kLeft;
        if (pt.x >= margin + inner.width) return HitZone::kRight;
    }
    return HitZone::kNone;
}

}  // namespace

std::vector<IntRect> FrameHandleRects(IntSize inner_size, int margin) {
    const int s = std::min(kHandleSize, margin);
    const int left = margin - s;
    const int top = margin - s;
    const int right = margin + inner_size.width;
    const int bottom = margin + inner_size.height;
    std::vector<IntRect> handles = {
        {left, top, s, s},
        {right, top, s, s},
        {right, bottom, s, s},
        {left, bottom, s, s},
    };
    if (inner_size.width >= kMinEdgeForMidHandles) {
        const int mid_x = margin + (inner_size.width - s) / 2;
        handles.push_back({mid_x, top, s, s});
        handles.push_back({mid_x, bottom, s, s});
    }
    if (inner_size.height >= kMinEdgeForMidHandles) {
        const int mid_y = margin + (inner_size.height - s) / 2;
        handles.push_back({left, mid_y, s, s});
        handles.push_back({right, mid_y, s, s});
    }
    return handles;
}

HitZone HitTestFrame(IntSize inner_size, IntPoint local_pos, int margin) {
    if (inner_size.width <= 0 || inner_size.height <= 0 || margin <= 0) {
        return HitZone::kNone;
    }
    const IntRect outer{0, 0, inner_size.width + 2 * margin, inner_size.height + 2 * margin};
    const IntRect inner{margin, margin, inner_size.width, inner_size.height};
    if (!ContainsPoint(outer, local_pos) || ContainsPoint(inner, local_pos)) {
        return HitZone::kNone;
    }
    const int corner_reach = margin + std::min(kCornerExtraReach, inner_size.width / 2);
    const int reach = std::min(corner_reach, margin + inner_size.height / 2);
    if (const HitZone corner = HitTestCorners({outer.width, outer.height}, local_pos, reach);
        corner != HitZone::kNone) {
        return corner;
    }
    if (const HitZone mid = HitTestMidpoints(inner_size, margin, local_pos); mid != HitZone::kNone) {
        return mid;
    }
    return HitZone::kMove;
}

mvp::DesktopRect ClampToMonitor(mvp::DesktopRect rect, const mvp::DesktopRect& monitor, int min_size) {
    if (monitor.IsEmpty()) {
        return {};
    }
    const int eff_min_w = std::min(std::max(1, min_size), monitor.width);
    const int eff_min_h = std::min(std::max(1, min_size), monitor.height);
    rect.width = std::clamp(rect.width, eff_min_w, monitor.width);
    rect.height = std::clamp(rect.height, eff_min_h, monitor.height);
    rect.x = std::clamp(rect.x, monitor.x, monitor.x + monitor.width - rect.width);
    rect.y = std::clamp(rect.y, monitor.y, monitor.y + monitor.height - rect.height);
    return rect;
}

std::optional<mvp::DesktopRect> ClampToMonitors(mvp::DesktopRect rect,
                                                const std::vector<mvp::MonitorInfo>& monitors,
                                                int min_size) {
    if (monitors.empty() || rect.IsEmpty()) {
        return std::nullopt;
    }
    const IntPoint center{rect.x + rect.width / 2, rect.y + rect.height / 2};
    for (const mvp::MonitorInfo& monitor : monitors) {
        if (ContainsPoint(monitor.bounds, center)) {
            return ClampToMonitor(rect, monitor.bounds, min_size);
        }
    }
    for (const mvp::MonitorInfo& monitor : monitors) {
        if (monitor.primary) {
            return ClampToMonitor(rect, monitor.bounds, min_size);
        }
    }
    return ClampToMonitor(rect, monitors.front().bounds, min_size);
}

mvp::DesktopRect ClampResize(const mvp::DesktopRect& start, HitZone zone, int dx, int dy,
                             const mvp::DesktopRect& monitor, int min_size) {
    if (monitor.IsEmpty() || start.IsEmpty()) {
        return {};
    }
    if (zone == HitZone::kNone) {
        return ClampToMonitor(start, monitor, min_size);
    }
    if (zone == HitZone::kMove) {
        return ClampToMonitor({start.x + dx, start.y + dy, start.width, start.height}, monitor, min_size);
    }
    const int eff_min_w = std::min(std::max(1, min_size), monitor.width);
    const int eff_min_h = std::min(std::max(1, min_size), monitor.height);
    int left = start.x;
    int top = start.y;
    int right = start.x + start.width;
    int bottom = start.y + start.height;
    if (AdjustsLeft(zone)) left = std::clamp(left + dx, monitor.x, right - eff_min_w);
    if (AdjustsRight(zone)) right = std::clamp(right + dx, left + eff_min_w, monitor.x + monitor.width);
    if (AdjustsTop(zone)) top = std::clamp(top + dy, monitor.y, bottom - eff_min_h);
    if (AdjustsBottom(zone)) bottom = std::clamp(bottom + dy, top + eff_min_h, monitor.y + monitor.height);
    return {left, top, right - left, bottom - top};
}

mvp::DesktopRect SnapToReachedEdges(mvp::DesktopRect rect, HitZone zone, IntPoint cursor,
                                    const mvp::DesktopRect& monitor) {
    const int monitor_right = monitor.x + monitor.width;
    const int monitor_bottom = monitor.y + monitor.height;
    const bool at_left = cursor.x < monitor.x + kEdgeReach;
    const bool at_top = cursor.y < monitor.y + kEdgeReach;
    const bool at_right = cursor.x >= monitor_right - kEdgeReach;
    const bool at_bottom = cursor.y >= monitor_bottom - kEdgeReach;
    if (zone == HitZone::kMove) {
        if (at_left) rect.x = monitor.x;
        if (at_top) rect.y = monitor.y;
        if (at_right) rect.x = monitor_right - rect.width;
        if (at_bottom) rect.y = monitor_bottom - rect.height;
        return rect;
    }
    if (at_left && AdjustsLeft(zone)) {
        rect.width += rect.x - monitor.x;
        rect.x = monitor.x;
    }
    if (at_top && AdjustsTop(zone)) {
        rect.height += rect.y - monitor.y;
        rect.y = monitor.y;
    }
    if (at_right && AdjustsRight(zone)) rect.width = monitor_right - rect.x;
    if (at_bottom && AdjustsBottom(zone)) rect.height = monitor_bottom - rect.y;
    return rect;
}

IntPoint ComputeControlBarPosition(const IntRect& inner_rect, int frame_margin,
                                   IntSize bar_size, const IntRect& screen_available) {
    const int screen_bottom = screen_available.y + screen_available.height;
    const int above_y = inner_rect.y - frame_margin - kBarGap - bar_size.height;
    const int below_y = inner_rect.y + inner_rect.height + frame_margin + kBarGap;
    int y = std::max(screen_available.y + kScreenEdgePadding, inner_rect.y + kBarGap);
    if (above_y >= screen_available.y) {
        y = above_y;
    } else if (below_y + bar_size.height <= screen_bottom) {
        y = below_y;
    }
    const int min_x = screen_available.x + kScreenEdgePadding;
    const int max_x = std::max(min_x,
                               screen_available.x + screen_available.width - bar_size.width - kScreenEdgePadding);
    const int x = std::clamp(inner_rect.x, min_x, max_x);
    return {x, y};
}

}  // namespace region_geometry
