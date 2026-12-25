#ifndef MVP_APP_RECORDING_CONTROLLER_H_
#define MVP_APP_RECORDING_CONTROLLER_H_

#include <cstdint>
#include <memory>
#include <optional>

#include <QObject>
#include <QString>

#include "mvp/recorder.h"

class CountdownOverlay;
class QScreen;
class QTimer;
class RecordingToolbar;
class RegionControlBar;
class RegionFrame;

/// Runs one recording at a time for the UI: the countdown, mvp::Recorder
/// and the on-screen helpers (a frame around the recorded area, the
/// floating toolbar). Brings the recorder's completion, which arrives on an
/// internal thread, over to the GUI thread.
///
/// GUI thread only.
class RecordingController : public QObject {
    Q_OBJECT

  public:
    enum class Phase { kIdle, kCountdown, kRecording, kPaused, kStopping };

    /// What to show around a recording.
    struct Presentation {
        int countdown_seconds{0};
        mvp::DesktopRect area;     // What is recorded (physical pixels)
        bool outline{false};       // Frame `area` while recording
        uint64_t follow_window{0}; // Window mode: the frame follows this window
    };

    explicit RecordingController(QObject* parent = nullptr);
    ~RecordingController() override;

    /// Sets the desktop region to show interactively while idle (`nullopt` hides
    /// the staging frame and companion bar).
    void SetStagingRegion(std::optional<mvp::DesktopRect> region);
    void SetStartHotkeyHint(const QString& tip);
    void HideAllOverlays();

    /// Runs the countdown, if any, then starts recording; StartFailed() if
    /// the recorder cannot start.
    void Start(const mvp::RecordOptions& options, const Presentation& presentation);
    void TogglePause();
    /// Ends the recording, or cancels the countdown.
    void Stop();

    Phase phase() const { return phase_; }
    /// The sources of the current or last recording.
    mvp::RecordingSources Sources() const;
    void SetVolume(mvp::AudioSourceKind source, float volume);

  signals:
    void PhaseChanged(RecordingController::Phase phase);
    /// The recorder opens its devices as soon as this returns: whoever holds
    /// one frees it now (connect directly).
    void AboutToRecord();
    void StatsUpdated(const mvp::RecordingStats& stats);
    void Finished(const QString& path, mvp::RecordResult result);
    void StartFailed();
    void StagingRegionEdited(const mvp::DesktopRect& area);
    void ReselectRequested();
    void ShowMainRequested();
    void StartRequested();

  private:
    void ConnectOverlays();
    void BeginRecording();
    void LockOutlineFrame();
    void ShowRecordingToolbar();
    void SyncIdleOverlay();
    void OnStatsTick();
    void OnCompleted(mvp::RecordResult result);
    void SetPhase(Phase phase);
    QScreen* TargetScreen() const;

    std::unique_ptr<mvp::Recorder> recorder_;
    mvp::RecordOptions options_;
    Presentation presentation_;
    std::optional<mvp::DesktopRect> staging_region_;
    Phase phase_{Phase::kIdle};

    // Top-level windows, hence owned here rather than by a parent widget.
    std::unique_ptr<CountdownOverlay> countdown_;
    std::unique_ptr<RegionFrame> frame_;
    std::unique_ptr<RegionControlBar> control_bar_;
    std::unique_ptr<RecordingToolbar> toolbar_;
    QTimer* stats_timer_{nullptr};
};

#endif  // MVP_APP_RECORDING_CONTROLLER_H_
