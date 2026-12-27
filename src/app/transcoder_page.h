#ifndef MVP_APP_TRANSCODER_PAGE_H_
#define MVP_APP_TRANSCODER_PAGE_H_

#include <memory>

#include <QString>
#include <QWidget>

#include "mvp/transcoder.h"

class QLineEdit;
class QComboBox;
class QSpinBox;
class QProgressBar;
class QLabel;
class QPushButton;
class IconButton;
class QAbstractButton;
class SourceDropZone;
class StatusCard;

/// Transcoder page: source drop zone, output and basic/advanced parameters
/// wired to mvp::TranscodeOptions, progress reporting, start/cancel. Scoped to only
/// the capabilities mvp::Transcoder currently implements (see the
/// transcoder-ui spec) — no trim/passthrough/two-pass/hardware-encode
/// controls.
///
/// Progress/completion can arrive on a worker or synchronously on the
/// owner thread. Always queue both to the GUI thread and check the run
/// number there before touching widgets.
class TranscoderPage : public QWidget {
    Q_OBJECT

  public:
    explicit TranscoderPage(QWidget* parent = nullptr);
    ~TranscoderPage() override;

  private slots:
    void OnBrowseSource();
    void OnBrowseOutput();
    void OnContainerChanged(int index);
    void OnQualityPresetChanged(int index);
    void OnRateControlModeChanged(int index);
    void OnAdvancedToggled();
    void OnStartOrCancelClicked();

  private:
    friend class TranscoderPageTest;

    void SetupUi();
    QWidget* BuildSourceSection();
    QWidget* BuildOutputSection();
    QWidget* BuildOutputPathRow(QWidget* parent);
    QWidget* BuildAdvancedHeader(QWidget* parent);
    QWidget* BuildAdvancedForm(QWidget* parent);
    QWidget* BuildStatusCard();
    mvp::TranscodeOptions BuildOptionsFromUi() const;
    void SetSource(const QString& path);
    void SetOutputPath(const QString& path);
    bool ConfirmOutput(const QString& source, const QString& output);
    void RefreshEncoderOptions();
    void SetRunningState(bool running);
    void HandleProgress(quint64 run, double percent);
    void HandleCompletion(quint64 run, mvp::TranscodeResult result);

    SourceDropZone* source_zone_{nullptr};
    QLineEdit* output_path_edit_{nullptr};
    QAbstractButton* browse_source_btn_{nullptr};  // In source_zone_
    IconButton* browse_output_btn_{nullptr};
    QComboBox* container_combo_{nullptr};
    QComboBox* video_encoder_combo_{nullptr};
    QComboBox* audio_encoder_combo_{nullptr};
    QComboBox* quality_preset_combo_{nullptr};

    QWidget* advanced_body_{nullptr};
    IconButton* advanced_chevron_{nullptr};
    QComboBox* rate_control_combo_{nullptr};
    QLabel* rate_value_label_{nullptr};  // Names whichever of the next two is shown
    QSpinBox* crf_spin_{nullptr};
    QSpinBox* bitrate_spin_{nullptr};
    QSpinBox* gop_spin_{nullptr};
    QSpinBox* max_b_frames_spin_{nullptr};
    QSpinBox* audio_bitrate_spin_{nullptr};

    QPushButton* start_cancel_btn_{nullptr};
    StatusCard* status_card_{nullptr};
    QLabel* status_label_{nullptr};  // Headline of status_card_
    QPushButton* reveal_btn_{nullptr};
    QWidget* progress_row_{nullptr};
    QProgressBar* progress_bar_{nullptr};

    QString resolved_video_preset_{"medium"};
    QString finished_path_;  // Output of the latest run
    std::unique_ptr<mvp::Transcoder> transcoder_;
    quint64 run_id_{0};
    bool running_{false};
};

#endif  // MVP_APP_TRANSCODER_PAGE_H_
