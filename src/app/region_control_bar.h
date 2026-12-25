#ifndef MVP_APP_REGION_CONTROL_BAR_H_
#define MVP_APP_REGION_CONTROL_BAR_H_

#include <QPoint>
#include <QString>
#include <QWidget>

#include "mvp/capture_devices.h"

class QLabel;
class QPushButton;

/// Companion floating capsule shown beside `RegionFrame` in idle staging mode:
/// displays physical `W x H`, drags the region when pulled by its body, and
/// gives one-click access to re-select, restore the main window or start
/// recording. Always on top and excluded from capture.
class RegionControlBar : public QWidget {
    Q_OBJECT

  public:
    RegionControlBar();

    /// Updates the `W x H` readout and positions the bar around `area` with
    /// three-tier screen-edge avoidance.
    void ShowAround(const mvp::DesktopRect& area);
    void SetStartToolTip(const QString& tip);

  signals:
    void ReselectClicked();
    void ShowMainClicked();
    void StartClicked();
    void MoveStarted(const QPoint& global_pos);
    void MoveUpdated(const QPoint& global_pos);
    void MoveFinished();

  protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

  private:
    void BuildUi();

    QLabel* size_label_{nullptr};
    QPushButton* reselect_button_{nullptr};
    QPushButton* main_button_{nullptr};
    QPushButton* start_button_{nullptr};
    bool dragging_{false};
};

#endif  // MVP_APP_REGION_CONTROL_BAR_H_
