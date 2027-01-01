#ifndef MVP_APP_PLAYER_PAGE_H_
#define MVP_APP_PLAYER_PAGE_H_

#include <memory>

#include <QLabel>
#include <QTimer>
#include <QWidget>

#include "mvp/media_player.h"

class VideoWidget;
class EffectPanel;
class HoverPreviewLoader;
class IconButton;
class SeekPreviewPopup;
class SeekSlider;

/// Player page: video canvas + playback control bar + EffectPanel,
/// extracted (behavior-wise unchanged) from the old MainWindow. Owns the
/// mvp::MediaPlayer instance. See the player-ui spec's modified delta —
/// only the hosting widget and control-bar styling changed.
class PlayerPage : public QWidget {
    Q_OBJECT

  public:
    explicit PlayerPage(QWidget* parent = nullptr);
    ~PlayerPage() override;

    /// The page's player; lives as long as the page.
    mvp::MediaPlayer* player() const { return player_.get(); }

    /// Opens and plays a file, as if picked with the open button.
    void OpenFile(const QString& filepath);

  private slots:
    void OnOpenFile();
    void OnPlayPause();
    void OnDragStarted();
    void OnDragMoved(int value);
    void OnDragFinished();
    void OnHovered(int value, int x);
    void OnTimerTick();

  private:
    void SetupUi();
    QWidget* BuildControlBar();
    SeekSlider* BuildProgressSlider(QWidget* parent);
    /// Position in the video that a slider value stands for.
    double SecondsAt(int slider_value) const;
    QString FormatTime(double seconds) const;
    /// Updates controls when the player changed state on its own (EOS, error).
    void OnStateChanged(mvp::PlaybackState state);
    /// Shows what a click will do: pause while playing, otherwise play.
    void ShowPlayButton(bool playing);

    VideoWidget* video_widget_{nullptr};
    EffectPanel* effect_panel_{nullptr};
    IconButton* play_pause_btn_{nullptr};
    IconButton* open_btn_{nullptr};
    SeekSlider* progress_slider_{nullptr};
    SeekPreviewPopup* preview_popup_{nullptr};
    HoverPreviewLoader* preview_loader_{nullptr};
    QLabel* time_label_{nullptr};
    QTimer* timer_{nullptr};

    std::unique_ptr<mvp::MediaPlayer> player_;
    bool resume_after_drag_{false};
    mvp::PlaybackState last_state_{mvp::PlaybackState::kIdle};
};

#endif  // MVP_APP_PLAYER_PAGE_H_
