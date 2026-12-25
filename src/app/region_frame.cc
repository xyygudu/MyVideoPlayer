#include "region_frame.h"

#include <algorithm>

#include <QMouseEvent>
#include <QPainter>
#include <QRegion>
#include <QScreen>
#include <QWindow>

#include "app_theme.h"
#include "shared_ui.h"

namespace {

using region_geometry::HitZone;
using region_geometry::IntPoint;
using region_geometry::kInteractiveBorder;
using region_geometry::kInteractiveMargin;
using region_geometry::kLockedBorder;

const QColor kHitSurface{0, 0, 0, 1};  // Alpha 1/255: invisible, receives Win32 mouse hits
const QColor kRecordingColor{"#E5484D"};
const QColor kPausedColor{"#F5A623"};

Qt::CursorShape CursorForZone(HitZone zone) {
    switch (zone) {
        case HitZone::kTopLeft:
        case HitZone::kBottomRight:
            return Qt::SizeFDiagCursor;
        case HitZone::kTopRight:
        case HitZone::kBottomLeft:
            return Qt::SizeBDiagCursor;
        case HitZone::kLeft:
        case HitZone::kRight:
            return Qt::SizeHorCursor;
        case HitZone::kTop:
        case HitZone::kBottom:
            return Qt::SizeVerCursor;
        case HitZone::kMove:
            return Qt::SizeAllCursor;
        case HitZone::kNone:
            return Qt::ArrowCursor;
    }
    return Qt::ArrowCursor;
}

IntPoint PhysicalCursorOn(const desktop_mapping::ScreenMonitor& screen, const QPoint& global_pos) {
    const QPoint local = global_pos - screen.screen->geometry().topLeft();
    const mvp::DesktopRect pt = desktop_mapping::ToPhysical(screen, QRect(local, QSize(1, 1)));
    return {pt.x, pt.y};
}

std::optional<desktop_mapping::ScreenMonitor> ScreenContainingCursor(const QPoint& global_pos) {
    for (const desktop_mapping::ScreenMonitor& candidate : desktop_mapping::MatchScreens()) {
        if (candidate.screen->geometry().contains(global_pos)) {
            return candidate;
        }
    }
    return std::nullopt;
}

bool SameRect(const mvp::DesktopRect& a, const mvp::DesktopRect& b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

}  // namespace

RegionFrame::RegionFrame()
    : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
                           Qt::WindowDoesNotAcceptFocus) {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_QuitOnClose, false);
    setMouseTracking(true);
}

void RegionFrame::ShowAround(const mvp::DesktopRect& area) {
    const std::optional<desktop_mapping::ScreenMonitor> screen = desktop_mapping::ScreenAt(area);
    if (!screen) {
        hide();
        return;
    }
    area_ = area;
    inner_logical_ =
        desktop_mapping::ToLocal(*screen, area).translated(screen->screen->geometry().topLeft());
    create();
    if (windowHandle() && windowHandle()->screen() != screen->screen) {
        windowHandle()->setScreen(screen->screen);
    }
    setGeometry(inner_logical_.adjusted(-kInteractiveMargin, -kInteractiveMargin,
                                        kInteractiveMargin, kInteractiveMargin));
    if (!isVisible()) {
        show();
        shared_ui::ExcludeFromCapture(this);
        shared_ui::SetClickThrough(this, !interactive_);
    }
    update();
}

void RegionFrame::SetInteractive(bool interactive) {
    if (interactive_ == interactive) {
        return;
    }
    interactive_ = interactive;
    active_zone_ = HitZone::kNone;
    if (!interactive_) {
        unsetCursor();
    }
    if (isVisible()) {
        shared_ui::SetClickThrough(this, !interactive_);
    }
    update();
}

void RegionFrame::SetPaused(bool paused) {
    paused_ = paused;
    update();
}

void RegionFrame::BeginExternalMove(const QPoint& global_pos) {
    if (interactive_) {
        BeginDrag(HitZone::kMove, global_pos);
    }
}

void RegionFrame::UpdateExternalMove(const QPoint& global_pos) {
    if (interactive_ && active_zone_ == HitZone::kMove) {
        ApplyMove(global_pos);
    }
}

void RegionFrame::EndExternalMove() { active_zone_ = HitZone::kNone; }

void RegionFrame::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    if (interactive_) {
        PaintInteractive(painter);
    } else {
        PaintBorderRing(painter, kLockedBorder, paused_ ? kPausedColor : kRecordingColor);
    }
}

void RegionFrame::PaintInteractive(QPainter& painter) const {
    const QRect inner(kInteractiveMargin, kInteractiveMargin,
                      inner_logical_.width(), inner_logical_.height());
    painter.save();
    painter.setClipRegion(QRegion(rect()).subtracted(QRegion(inner)));
    painter.fillRect(rect(), kHitSurface);
    painter.restore();

    PaintBorderRing(painter, kInteractiveBorder, ui_theme::kAccent);

    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(QPen(ui_theme::kAccent, 1));
    painter.setBrush(Qt::white);
    const auto handles =
        region_geometry::FrameHandleRects({inner.width(), inner.height()}, kInteractiveMargin);
    for (const region_geometry::IntRect& h : handles) {
        painter.drawRect(QRect(h.x, h.y, h.width - 1, h.height - 1));
    }
}

void RegionFrame::PaintBorderRing(QPainter& painter, int thickness, const QColor& color) const {
    const int m = kInteractiveMargin;
    const int w = inner_logical_.width();
    const int h = inner_logical_.height();
    painter.fillRect(QRect(m - thickness, m - thickness, w + 2 * thickness, thickness), color);
    painter.fillRect(QRect(m - thickness, m + h, w + 2 * thickness, thickness), color);
    painter.fillRect(QRect(m - thickness, m, thickness, h), color);
    painter.fillRect(QRect(m + w, m, thickness, h), color);
}

void RegionFrame::mousePressEvent(QMouseEvent* event) {
    if (!interactive_ || event->button() != Qt::LeftButton) {
        return;
    }
    const QPoint local = event->position().toPoint();
    const HitZone zone = region_geometry::HitTestFrame(
        {inner_logical_.width(), inner_logical_.height()}, {local.x(), local.y()},
        kInteractiveMargin);
    if (zone != HitZone::kNone) {
        BeginDrag(zone, event->globalPosition().toPoint());
        event->accept();
    }
}

void RegionFrame::mouseMoveEvent(QMouseEvent* event) {
    if (!interactive_) {
        return;
    }
    if (active_zone_ == HitZone::kNone || !(event->buttons() & Qt::LeftButton)) {
        UpdateHoverCursor(event->position().toPoint());
        return;
    }
    const QPoint global = event->globalPosition().toPoint();
    if (active_zone_ == HitZone::kMove) {
        ApplyMove(global);
    } else {
        ApplyResize(global);
    }
}

void RegionFrame::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && active_zone_ != HitZone::kNone) {
        active_zone_ = HitZone::kNone;
        UpdateHoverCursor(event->position().toPoint());
    }
}

void RegionFrame::leaveEvent(QEvent* /*event*/) {
    if (active_zone_ == HitZone::kNone) {
        unsetCursor();
    }
}

void RegionFrame::BeginDrag(HitZone zone, const QPoint& global_pos) {
    drag_screen_ = desktop_mapping::ScreenAt(area_);
    if (!drag_screen_) {
        return;
    }
    active_zone_ = zone;
    drag_start_area_ = area_;
    const IntPoint cursor_phys = PhysicalCursorOn(*drag_screen_, global_pos);
    if (zone == HitZone::kMove) {
        drag_anchor_phys_ = {cursor_phys.x - area_.x, cursor_phys.y - area_.y};
    } else {
        drag_anchor_phys_ = cursor_phys;
    }
    setCursor(CursorForZone(zone));
}

void RegionFrame::ApplyMove(const QPoint& global_pos) {
    const auto target = ScreenContainingCursor(global_pos);
    const auto& screen = target ? *target : drag_screen_;
    if (!screen) {
        return;
    }
    const IntPoint cursor_phys = PhysicalCursorOn(*screen, global_pos);
    const int target_w = std::min(drag_start_area_.width, screen->monitor.bounds.width);
    const int target_h = std::min(drag_start_area_.height, screen->monitor.bounds.height);
    const int grab_x = std::clamp(drag_anchor_phys_.x, -kInteractiveMargin * 4, target_w);
    const int grab_y = std::clamp(drag_anchor_phys_.y, -kInteractiveMargin * 4, target_h);
    const mvp::DesktopRect candidate{cursor_phys.x - grab_x, cursor_phys.y - grab_y,
                                     target_w, target_h};
    const mvp::DesktopRect& bounds = screen->monitor.bounds;
    const mvp::DesktopRect next = region_geometry::SnapToReachedEdges(
        region_geometry::ClampToMonitor(candidate, bounds), HitZone::kMove, cursor_phys, bounds);
    if (!SameRect(next, area_)) {
        ShowAround(next);
        emit RegionEdited(next);
    }
}

void RegionFrame::ApplyResize(const QPoint& global_pos) {
    if (!drag_screen_) {
        return;
    }
    const IntPoint cursor_phys = PhysicalCursorOn(*drag_screen_, global_pos);
    const int dx = cursor_phys.x - drag_anchor_phys_.x;
    const int dy = cursor_phys.y - drag_anchor_phys_.y;
    const mvp::DesktopRect& bounds = drag_screen_->monitor.bounds;
    const mvp::DesktopRect next = region_geometry::SnapToReachedEdges(
        region_geometry::ClampResize(drag_start_area_, active_zone_, dx, dy, bounds), active_zone_, cursor_phys,
        bounds);
    if (!SameRect(next, area_)) {
        ShowAround(next);
        emit RegionEdited(next);
    }
}

void RegionFrame::UpdateHoverCursor(const QPoint& local_pos) {
    const HitZone zone = region_geometry::HitTestFrame(
        {inner_logical_.width(), inner_logical_.height()}, {local_pos.x(), local_pos.y()},
        kInteractiveMargin);
    if (zone == HitZone::kNone) {
        unsetCursor();
    } else {
        setCursor(CursorForZone(zone));
    }
}
