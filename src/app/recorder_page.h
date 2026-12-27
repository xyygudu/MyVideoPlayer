#ifndef MVP_APP_RECORDER_PAGE_H_
#define MVP_APP_RECORDER_PAGE_H_

#include <string>
#include <vector>

#include <QPointer>
#include <QString>
#include <QWidget>

#include "mvp/recorder.h"
#include "recording_controller.h"

class AudioSourceRow;
class CameraSection;
class CaptureAreaSection;
class Card;
class GlobalHotkeys;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QThread;
class RecentRecordings;
class SettingRow;
class StatusCard;

/// Screen recorder page: what to record (area, picture, sound, camera),
/// where to save it, start/pause/stop (also through global hotkeys while
/// another application has the focus) and the recent recordings. The form
/// persists through QSettings ("recorder/...").
///
/// The recording itself runs in RecordingController; this page turns the
/// form into mvp::RecordOptions and reflects the controller's state.
class RecorderPage : public QWidget {
    Q_OBJECT

  public:
    explicit RecorderPage(QWidget* parent = nullptr);
    ~RecorderPage() override;

    /// Hides any top-level desktop overlays before the main window closes.
    void ShutdownOverlays();

  signals:
    /// The user wants to watch a recording.
    void PlayRequested(const QString& path);

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private:
    QWidget* BuildContent();
    QWidget* BuildStatusCard();
    QWidget* BuildVideoSection();
    void AddVideoSwitches(Card* card);
    QWidget* BuildAudioSection();
    QWidget* BuildOutputSection();
    QWidget* BuildFolderRow(QWidget* parent);
    void ConnectController();
    void SetupHotkeys();
    void ShowHotkeys(bool registered);
    void ProbeEncoders();
    void PopulateEncoders();

    void OnStartStop();
    void StartRecording();
    bool BuildOptions(mvp::RecordOptions* options, QString* problem) const;
    QString NextOutputPath() const;
    void OnPhaseChanged(RecordingController::Phase phase);
    void ShowStartButton(bool idle, bool cancellable);
    void OnStats(const mvp::RecordingStats& stats);
    void OnFinished(const QString& path, mvp::RecordResult result);
    void ReportMissingSources();
    void UpdateCameraPreview();
    void UpdateHighlightsBox();
    void SyncStagingOverlay();
    void RestoreMainWindow();

    void LoadSettings();
    void SaveSettings() const;

    CaptureAreaSection* area_section_{nullptr};
    QWidget* video_section_{nullptr};
    QComboBox* fps_combo_{nullptr};
    QComboBox* quality_combo_{nullptr};
    QComboBox* encoder_combo_{nullptr};
    QComboBox* method_combo_{nullptr};
    QCheckBox* cursor_box_{nullptr};
    QCheckBox* clicks_box_{nullptr};
    QCheckBox* highlights_box_{nullptr};
    SettingRow* highlights_row_{nullptr};
    AudioSourceRow* system_row_{nullptr};
    AudioSourceRow* mic_row_{nullptr};
    CameraSection* camera_section_{nullptr};
    QWidget* output_section_{nullptr};
    QLineEdit* folder_edit_{nullptr};
    QComboBox* container_combo_{nullptr};
    QCheckBox* countdown_box_{nullptr};
    QCheckBox* minimize_box_{nullptr};
    QPushButton* start_button_{nullptr};
    QPushButton* pause_button_{nullptr};
    QPushButton* play_button_{nullptr};
    StatusCard* status_card_{nullptr};
    QLabel* warning_label_{nullptr};
    QWidget* hotkey_row_{nullptr};
    RecentRecordings* recent_{nullptr};

    RecordingController* controller_{nullptr};
    GlobalHotkeys* hotkeys_{nullptr};
    QPointer<QThread> encoder_probe_;
    std::vector<std::string> probed_encoders_;  // Written by the probe thread before it finishes
    QString finished_path_;                     // The recording play_button_ plays
    mvp::RecordOptions requested_;              // What the current recording was asked to capture
    bool shutting_down_{false};
};

#endif  // MVP_APP_RECORDER_PAGE_H_
