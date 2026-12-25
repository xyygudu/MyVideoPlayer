#ifndef MVP_APP_REGION_FRAME_H_
#define MVP_APP_REGION_FRAME_H_

#include <optional>

#include <QPoint>
#include <QRect>
#include <QWidget>

#include "desktop_mapping.h"
#include "mvp/capture_devices.h"
#include "region_geometry.h"

/// Surrounds the desktop area to record:
/// - Interactive mode (idle staging): hollow click-through interior, accent
///   border with 8 resize handles and border drag-to-move outside the area.
/// - Locked mode (countdown / recording / paused): full click-through border
///   drawn 3 px outside the area (red when active, amber when paused).
/// Always on top and excluded from screen capture.
class RegionFrame : public QWidget {
    Q_OBJECT

  public:
    RegionFrame();

    /// Surrounds `area` (physical desktop pixels); hidden when no screen shows it.
    void ShowAround(const mvp::DesktopRect& area);
    void SetInteractive(bool interactive);
    void SetPaused(bool paused);

    bool IsInteractive() const { return interactive_; }
    const mvp::DesktopRect& Area() const { return area_; }

    /// Moves the region from an external drag handle (e.g. RegionControlBar).
    void BeginExternalMove(const QPoint& global_pos);
    void UpdateExternalMove(const QPoint& global_pos);
    void EndExternalMove();

  signals:
    void RegionEdited(const mvp::DesktopRect& area);

  protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

  private:
    void PaintInteractive(class QPainter& painter) const;
    void PaintBorderRing(class QPainter& painter, int thickness, const QColor& color) const;
    void BeginDrag(region_geometry::HitZone zone, const QPoint& global_pos);
    void ApplyMove(const QPoint& global_pos);
    void ApplyResize(const QPoint& global_pos);
    void UpdateHoverCursor(const QPoint& local_pos);

    mvp::DesktopRect area_;
    QRect inner_logical_;
    bool interactive_{false};
    bool paused_{false};

    region_geometry::HitZone active_zone_{region_geometry::HitZone::kNone};
    mvp::DesktopRect drag_start_area_;
    std::optional<desktop_mapping::ScreenMonitor> drag_screen_;
    region_geometry::IntPoint drag_anchor_phys_;
};

#endif  // MVP_APP_REGION_FRAME_H_
