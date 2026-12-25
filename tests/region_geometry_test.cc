// Unit tests for pure recording-region geometry: hit zones, monitor clamping
// and companion control bar three-tier edge avoidance.
#include "region_geometry.h"

#include <vector>

#include <gtest/gtest.h>

namespace {

using region_geometry::ClampResize;
using region_geometry::ClampToMonitor;
using region_geometry::ClampToMonitors;
using region_geometry::ComputeControlBarPosition;
using region_geometry::FrameHandleRects;
using region_geometry::HitTestFrame;
using region_geometry::HitZone;
using region_geometry::IntPoint;
using region_geometry::IntRect;
using region_geometry::kInteractiveMargin;
using region_geometry::SnapToReachedEdges;

bool Overlaps(const IntRect& a, const IntRect& b) {
    return a.x < b.x + b.width && a.x + a.width > b.x &&
           a.y < b.y + b.height && a.y + a.height > b.y;
}

TEST(RegionGeometryTest, InteriorAndOutsideStayClickThrough) {
    const int m = kInteractiveMargin;
    const IntRect inner{m, m, 400, 300};
    EXPECT_EQ(HitTestFrame({400, 300}, {m, m}), HitZone::kNone);
    EXPECT_EQ(HitTestFrame({400, 300}, {m + 399, m + 299}), HitZone::kNone);
    EXPECT_EQ(HitTestFrame({400, 300}, {200, 150}), HitZone::kNone);
    EXPECT_EQ(HitTestFrame({400, 300}, {-1, 10}), HitZone::kNone);
    EXPECT_EQ(HitTestFrame({400, 300}, {400 + 2 * m, 10}), HitZone::kNone);

    const std::vector<IntRect> handles = FrameHandleRects({400, 300}, m);
    EXPECT_EQ(handles.size(), 8u);
    for (const IntRect& h : handles) {
        EXPECT_FALSE(Overlaps(h, inner));
    }
}

TEST(RegionGeometryTest, EightHandlesAndBorderSegmentsClassifyDistinctly) {
    const int m = kInteractiveMargin;
    const int w = 200;
    const int h = 120;
    EXPECT_EQ(HitTestFrame({w, h}, {2, 2}), HitZone::kTopLeft);
    EXPECT_EQ(HitTestFrame({w, h}, {w + 2 * m - 2, 2}), HitZone::kTopRight);
    EXPECT_EQ(HitTestFrame({w, h}, {w + 2 * m - 2, h + 2 * m - 2}), HitZone::kBottomRight);
    EXPECT_EQ(HitTestFrame({w, h}, {2, h + 2 * m - 2}), HitZone::kBottomLeft);

    EXPECT_EQ(HitTestFrame({w, h}, {m + w / 2, m / 2}), HitZone::kTop);
    EXPECT_EQ(HitTestFrame({w, h}, {m + w / 2, m + h + m / 2}), HitZone::kBottom);
    EXPECT_EQ(HitTestFrame({w, h}, {m / 2, m + h / 2}), HitZone::kLeft);
    EXPECT_EQ(HitTestFrame({w, h}, {m + w + m / 2, m + h / 2}), HitZone::kRight);

    // Border segments between corners and midpoints drag-move the whole region.
    EXPECT_EQ(HitTestFrame({w, h}, {m + 40, m / 2}), HitZone::kMove);
    EXPECT_EQ(HitTestFrame({w, h}, {m / 2, m + 25}), HitZone::kMove);
}

TEST(RegionGeometryTest, TinyRegionOmitsMidpointHandles) {
    const std::vector<IntRect> handles = FrameHandleRects({20, 20});
    EXPECT_EQ(handles.size(), 4u);
    const int m = kInteractiveMargin;
    EXPECT_EQ(HitTestFrame({20, 20}, {2, 2}), HitZone::kTopLeft);
    EXPECT_EQ(HitTestFrame({20, 20}, {20 + 2 * m - 2, 20 + 2 * m - 2}), HitZone::kBottomRight);
}

TEST(RegionGeometryTest, ResizeClampsToMonitorBoundsAndMinimumSize) {
    const mvp::DesktopRect monitor{0, 0, 1920, 1080};
    const mvp::DesktopRect start{100, 100, 300, 200};

    // Dragging top-left far past (0,0) stops at monitor origin, keeping bottom-right at (400,300).
    const mvp::DesktopRect expanded = ClampResize(start, HitZone::kTopLeft, -500, -500, monitor);
    EXPECT_EQ(expanded.x, 0);
    EXPECT_EQ(expanded.y, 0);
    EXPECT_EQ(expanded.width, 400);
    EXPECT_EQ(expanded.height, 300);

    // Dragging top-left past bottom-right stops at 16x16 anchored at (400,300).
    const mvp::DesktopRect shrunk = ClampResize(start, HitZone::kTopLeft, 600, 600, monitor);
    EXPECT_EQ(shrunk.x, 400 - 16);
    EXPECT_EQ(shrunk.y, 300 - 16);
    EXPECT_EQ(shrunk.width, 16);
    EXPECT_EQ(shrunk.height, 16);

    // Dragging bottom-right past monitor edge clamps to (1920,1080).
    const mvp::DesktopRect br = ClampResize(start, HitZone::kBottomRight, 2000, 2000, monitor);
    EXPECT_EQ(br.x, 100);
    EXPECT_EQ(br.y, 100);
    EXPECT_EQ(br.width, 1820);
    EXPECT_EQ(br.height, 980);
}

TEST(RegionGeometryTest, MonitorClampingRecoversUnpluggedAndNegativeScreens) {
    const std::vector<mvp::MonitorInfo> monitors = {
        {"DISPLAY2", {-1280, 0, 1280, 720}, false},
        {"DISPLAY1", {0, 0, 1920, 1080}, true},
    };
    // Region on negative-x secondary monitor stays on DISPLAY2 and shrinks if oversized.
    const auto on_secondary = ClampToMonitors({-1000, 100, 1600, 900}, monitors);
    ASSERT_TRUE(on_secondary.has_value());
    EXPECT_EQ(on_secondary->x, -1280);
    EXPECT_EQ(on_secondary->y, 0);
    EXPECT_EQ(on_secondary->width, 1280);
    EXPECT_EQ(on_secondary->height, 720);

    // Region saved on a now-unplugged third monitor at x=3000 falls back to primary.
    const auto recovered = ClampToMonitors({3200, 200, 800, 600}, monitors);
    ASSERT_TRUE(recovered.has_value());
    EXPECT_EQ(recovered->x, 1920 - 800);
    EXPECT_EQ(recovered->y, 200);
    EXPECT_EQ(recovered->width, 800);
    EXPECT_EQ(recovered->height, 600);
}

// The grab point lies outside the region, so without snapping the region
// would stop short of the edge by that distance.
TEST(RegionGeometryTest, DragsReachTheMonitorEdgesTheCursorStopsAt) {
    const mvp::DesktopRect monitor{-1280, 0, 1280, 720};
    const mvp::DesktopRect moved = SnapToReachedEdges({-900, 5, 400, 300}, HitZone::kMove, {-700, 0}, monitor);
    EXPECT_EQ(moved.x, -900);
    EXPECT_EQ(moved.y, 0);
    EXPECT_EQ(moved.height, 300);

    const mvp::DesktopRect grown =
        SnapToReachedEdges({-900, 100, 896, 616}, HitZone::kBottomRight, {-1, 719}, monitor);
    EXPECT_EQ(grown.x, -900);
    EXPECT_EQ(grown.y, 100);
    EXPECT_EQ(grown.width, 900);
    EXPECT_EQ(grown.height, 620);

    // A side the drag does not move stays put even with the cursor at its edge.
    const mvp::DesktopRect top_only = SnapToReachedEdges({-900, 5, 400, 300}, HitZone::kTop, {-1, 0}, monitor);
    EXPECT_EQ(top_only.y, 0);
    EXPECT_EQ(top_only.height, 305);
    EXPECT_EQ(top_only.width, 400);
}

TEST(RegionGeometryTest, ControlBarFlipsAboveBelowAndInsideScreenEdges) {
    const IntRect screen{0, 0, 1920, 1040};
    const int m = kInteractiveMargin;

    // Plenty of space above -> placed above top-left.
    const IntPoint above = ComputeControlBarPosition({300, 200, 800, 500}, m, {280, 34}, screen);
    EXPECT_EQ(above.x, 300);
    EXPECT_LT(above.y + 34, 200 - m);

    // Flush against top edge + near right edge -> flips below and clamps X inside screen.
    const IntPoint below = ComputeControlBarPosition({1800, 4, 100, 300}, m, {280, 34}, screen);
    EXPECT_GT(below.y, 4 + 300 + m);
    EXPECT_LE(below.x + 280, screen.width - 4);

    // Full-height region -> tucks inside top-left of region.
    const IntPoint inside = ComputeControlBarPosition({0, 0, 1920, 1040}, m, {280, 34}, screen);
    EXPECT_GE(inside.x, 4);
    EXPECT_EQ(inside.y, 6);
}

}  // namespace
