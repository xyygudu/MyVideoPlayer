#include "player_page.h"

#include <QFileDialog>
#include <QHBoxLayout>
#include <QSplitter>
#include <QVBoxLayout>

#include <spdlog/spdlog.h>

#include "effect_panel.h"
#include "hover_preview_loader.h"
#include "icon_button.h"
#include "app_theme.h"
#include "seek_preview_popup.h"
#include "seek_slider.h"
#include "video_widget.h"


namespace {

constexpr int kSliderSteps = 1000;

const char* kSliderStyle = R"(
QSlider::groove:horizontal { height: 4px; background: #E5E6EB; border-radius: 2px; }
QSlider::sub-page:horizontal { background: #4F7CFF; border-radius: 2px; }
QSlider::handle:horizontal {
    width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: #4F7CFF;
}
)";

}  // namespace

PlayerPage::PlayerPage(QWidget* parent) : QWidget(parent) {
    player_ = std::make_unique<mvp::MediaPlayer>();
    SetupUi();

    player_->SetWindowHandle(reinterpret_cast<void*>(video_widget_->winId()));
    video_widget_->SetResizeCallback(
        [this](int w, int h) { player_->NotifyWindowResized(w, h); });

    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &PlayerPage::OnTimerTick);
    timer_->start(100);
}

PlayerPage::~PlayerPage() {
    timer_->stop();
    video_widget_->SetVideoPlaying(false);
    player_->Close();
}

void PlayerPage::SetupUi() {
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    auto* outer_layout = new QVBoxLayout(this);
    outer_layout->setContentsMargins(0, 0, 0, 0);
    outer_layout->addWidget(splitter);

    auto* left = new QWidget(splitter);
    auto* main_layout = new QVBoxLayout(left);
    main_layout->setContentsMargins(0, 0, 0, 0);
    main_layout->setSpacing(0);

    video_widget_ = new VideoWidget(left);
    main_layout->addWidget(video_widget_, 1);
    main_layout->addWidget(BuildControlBar());

    effect_panel_ = new EffectPanel(splitter);

    splitter->addWidget(left);
    splitter->addWidget(effect_panel_);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    splitter->setSizes({720, 280});
    splitter->setStyleSheet(QStringLiteral("QSplitter::handle { background: %1; border-left: 1px solid %2; }")
                                .arg(ui_theme::kBgNav.name(), ui_theme::kBorder.name()));
}

QWidget* PlayerPage::BuildControlBar() {
    auto* control_widget = new QWidget(this);
    auto* control_layout = new QHBoxLayout(control_widget);
    control_layout->setContentsMargins(8, 4, 8, 4);

    open_btn_ = new IconButton(QStringLiteral(":/icons/folder.svg"), ui_theme::kIconSize, control_widget);
    open_btn_->setFixedSize(32, 32);
    connect(open_btn_, &QAbstractButton::clicked, this, &PlayerPage::OnOpenFile);
    control_layout->addWidget(open_btn_);

    play_pause_btn_ = new IconButton(QStringLiteral(":/icons/play.svg"), ui_theme::kIconSize, control_widget);
    play_pause_btn_->setFixedSize(32, 32);
    connect(play_pause_btn_, &QAbstractButton::clicked, this, &PlayerPage::OnPlayPause);
    control_layout->addWidget(play_pause_btn_);

    progress_slider_ = BuildProgressSlider(control_widget);
    control_layout->addWidget(progress_slider_, 1);

    time_label_ = new QLabel("00:00:00.00 / 00:00:00", control_widget);
    time_label_->setFixedWidth(180);
    control_layout->addWidget(time_label_);

    return control_widget;
}

SeekSlider* PlayerPage::BuildProgressSlider(QWidget* parent) {
    auto* slider = new SeekSlider(parent);
    slider->setRange(0, kSliderSteps);
    slider->setStyleSheet(kSliderStyle);
    connect(slider, &SeekSlider::sliderPressed, this, &PlayerPage::OnDragStarted);
    connect(slider, &SeekSlider::sliderMoved, this, &PlayerPage::OnDragMoved);
    connect(slider, &SeekSlider::sliderReleased, this, &PlayerPage::OnDragFinished);

    preview_popup_ = new SeekPreviewPopup(this);
    preview_loader_ = new HoverPreviewLoader(this);
    connect(slider, &SeekSlider::Hovered, this, &PlayerPage::OnHovered);
    connect(slider, &SeekSlider::HoverEnded, preview_popup_, &QWidget::hide);
    connect(preview_loader_, &HoverPreviewLoader::Loaded, preview_popup_, &SeekPreviewPopup::SetPicture);
    return slider;
}

void PlayerPage::OnOpenFile() {
    QString filepath = QFileDialog::getOpenFileName(
        this, QStringLiteral("\u6253\u5F00\u89C6\u9891\u6587\u4EF6"), QString(),
        "Video Files (*.mp4 *.avi *.mkv *.mov *.flv *.wmv *.webm *.ts *.m2ts);;All Files (*)");
    if (filepath.isEmpty()) return;
    OpenFile(filepath);
}

void PlayerPage::OpenFile(const QString& filepath) {
    SPDLOG_INFO("UI: open file '{}'", filepath.toStdString());
    player_->Close();
    preview_loader_->Clear();
    video_widget_->SetVideoPlaying(false);
    if (player_->Open(filepath.toStdString())) {
        player_->Play();
        preview_loader_->SetVideo(filepath, player_->Options().hardware_decode);
        video_widget_->SetVideoPlaying(true);
        ShowPlayButton(/*playing=*/true);
    }
    effect_panel_->RefreshFromPlayer(player_.get());
}

void PlayerPage::OnPlayPause() {
    if (player_->IsPlaying()) {
        SPDLOG_INFO("UI: pause");
        player_->Pause();
        ShowPlayButton(/*playing=*/false);
    } else {
        SPDLOG_INFO("UI: play");
        player_->Play();
        ShowPlayButton(/*playing=*/true);
    }
}

double PlayerPage::SecondsAt(int slider_value) const {
    return static_cast<double>(slider_value) / kSliderSteps * player_->Duration();
}

void PlayerPage::OnDragStarted() {
    // A drag shows stills: what would play between two seeks is only noise.
    resume_after_drag_ = player_->IsPlaying();
    player_->Pause();
}

void PlayerPage::OnDragMoved(int value) {
    if (player_->Duration() > 0) {
        player_->Seek(SecondsAt(value), mvp::SeekMode::kKeyframe);
    }
}

void PlayerPage::OnDragFinished() {
    if (player_->Duration() > 0) {
        player_->Seek(SecondsAt(progress_slider_->value()), mvp::SeekMode::kExact);
    }
    if (resume_after_drag_) {
        player_->Play();
    }
}

void PlayerPage::OnHovered(int value, int x) {
    if (player_->Duration() <= 0) {
        return;
    }
    const QRect bar(progress_slider_->mapToGlobal(QPoint(0, 0)), progress_slider_->size());
    const double seconds = SecondsAt(value);
    preview_popup_->ShowAbove(QPoint(bar.left() + x, bar.top()), bar, seconds);
    preview_loader_->Request(seconds);
}

void PlayerPage::OnTimerTick() {
    double duration = player_->Duration();
    double video_pos = player_->CurrentPosition();
    double fps = player_->VideoFps();
    auto state = player_->State();

    if (state != last_state_) {
        last_state_ = state;
        OnStateChanged(state);
    }
    if (state == mvp::PlaybackState::kError) {
        time_label_->setText(QStringLiteral("\u64AD\u653E\u51FA\u9519\uFF0C\u8BF7\u67E5\u770B\u65E5\u5FD7"));
        return;
    }

    if (!progress_slider_->isSliderDown() && duration > 0) {
        int slider_pos = static_cast<int>(video_pos / duration * kSliderSteps);
        progress_slider_->setValue(slider_pos);
    }

    if (fps > 0 && duration > 0) {
        int frame_in_second = static_cast<int>((video_pos - static_cast<int>(video_pos)) * fps);
        QString pos_str =
            FormatTime(video_pos) + QString(".%1").arg(frame_in_second, 2, 10, QChar('0'));
        time_label_->setText(pos_str + " / " + FormatTime(duration));
    } else {
        time_label_->setText(FormatTime(video_pos) + " / " + FormatTime(duration));
    }
}

void PlayerPage::OnStateChanged(mvp::PlaybackState state) {
    if (state != mvp::PlaybackState::kFinished && state != mvp::PlaybackState::kError) {
        return;  // User-driven transitions already updated the controls.
    }
    ShowPlayButton(/*playing=*/false);
}

void PlayerPage::ShowPlayButton(bool playing) {
    play_pause_btn_->SetIcon(playing ? QStringLiteral(":/icons/pause.svg") : QStringLiteral(":/icons/play.svg"));
}

QString PlayerPage::FormatTime(double seconds) const {
    int total = static_cast<int>(seconds);
    int h = total / 3600;
    int m = (total % 3600) / 60;
    int s = total % 60;
    return QString("%1:%2:%3")
        .arg(h, 2, 10, QChar('0'))
        .arg(m, 2, 10, QChar('0'))
        .arg(s, 2, 10, QChar('0'));
}
