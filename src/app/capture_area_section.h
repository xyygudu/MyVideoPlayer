#ifndef MVP_APP_CAPTURE_AREA_SECTION_H_
#define MVP_APP_CAPTURE_AREA_SECTION_H_

#include <cstdint>
#include <optional>
#include <vector>

#include <QString>
#include <QWidget>

#include "mvp/recorder.h"

class QComboBox;
class QLabel;
class QPushButton;
class QRadioButton;
class QSettings;
class QStackedWidget;
class RegionSelector;

/// "录制区域": record a whole monitor, a region picked on screen, or a
/// window (followed when it moves). Tiles choose between them; below, the
/// details of the choice. While the region is being picked the main window
/// steps aside so it does not cover the desktop.
class CaptureAreaSection : public QWidget {
    Q_OBJECT

  public:
    explicit CaptureAreaSection(QWidget* parent = nullptr);

    /// Sets the target fields of `options` (mode, monitor, region, window).
    /// False, with `problem` set, when the choice is incomplete.
    bool Fill(mvp::VideoCaptureOptions* options, QString* problem) const;
    /// The physical area that will be recorded; empty when unknown.
    mvp::DesktopRect Area() const;
    std::optional<mvp::DesktopRect> Region() const { return region_; }
    mvp::CaptureMode Mode() const;
    uint64_t WindowId() const;
    bool IsPicking() const { return picking_; }
    /// Updates the region from desktop frame dragging/resizing.
    void SetRegion(const mvp::DesktopRect& region);
    /// Minimizes the main window if needed and opens the frozen-screen picker.
    void PickRegion();
    /// Re-lists monitors and windows, clamping any existing region to active monitors.
    void Refresh();

    void LoadSettings(const QSettings& settings);
    void SaveSettings(QSettings& settings) const;

  signals:
    void AreaChanged();
    void PickingChanged(bool picking);

  private:
    QWidget* BuildTiles();
    QWidget* BuildRegionRow();
    QWidget* BuildWindowRow();
    void AddDetails(const QString& label, QWidget* field);
    void RefreshMonitors();
    void RefreshWindows();
    void OnRegionPicked(std::optional<mvp::DesktopRect> region);
    void ShowRegion();
    void ShowDetails();

    QRadioButton* monitor_radio_{nullptr};
    QRadioButton* region_radio_{nullptr};
    QRadioButton* window_radio_{nullptr};
    QStackedWidget* details_{nullptr};  // One page per mode, in the order of the tiles
    QComboBox* monitor_combo_{nullptr};
    QPushButton* pick_region_button_{nullptr};
    QLabel* region_label_{nullptr};
    QComboBox* window_combo_{nullptr};
    RegionSelector* selector_{nullptr};

    std::vector<mvp::MonitorInfo> monitors_;
    std::vector<mvp::WindowInfo> windows_;
    std::optional<mvp::DesktopRect> region_;
    bool picking_{false};
    bool restore_main_on_cancel_{false};
};

#endif  // MVP_APP_CAPTURE_AREA_SECTION_H_
