#include "recorder_page.h"

#include <algorithm>
#include <cstdint>

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QStyle>
#include <QThread>
#include <QVBoxLayout>

#include <spdlog/spdlog.h>

#include "app_theme.h"
#include "audio_source_row.h"
#include "camera_section.h"
#include "capture_area_section.h"
#include "card.h"
#include "form_layout.h"
#include "global_hotkeys.h"
#include "icon_button.h"
#include "recent_recordings.h"
#include "setting_row.h"
#include "shared_ui.h"
#include "status_card.h"
#include "toggle_switch.h"

namespace {

using form_layout::MakeSection;
using Phase = RecordingController::Phase;

constexpr int kStartStopHotkeyId = 1;
constexpr int kPauseHotkeyId = 2;
constexpr int kStartStopKey = 9;  // Ctrl+Shift+F9 (Alt+F9 and Ctrl+Shift+R are often taken)
constexpr int kPauseKey = 10;     // Ctrl+Shift+F10
constexpr int kCountdownSeconds = 3;
constexpr int64_t kAudioBitrate = 160000;
constexpr int kFrameRates[] = {15, 24, 30, 60};
constexpr int kQualityCrf[] = {18, 23, 28};  // 高 / 标准 / 省空间
constexpr mvp::ScreenCaptureMethod kMethods[] = {mvp::ScreenCaptureMethod::kAuto,
                                                 mvp::ScreenCaptureMethod::kDesktopDuplication,
                                                 mvp::ScreenCaptureMethod::kGdi};

QString EncoderLabel(const std::string& codec) {
    if (codec == "h264_nvenc") return QStringLiteral("NVIDIA NVENC\uFF08\u786C\u4EF6\uFF09");    // （硬件）
    if (codec == "h264_qsv") return QStringLiteral("Intel Quick Sync\uFF08\u786C\u4EF6\uFF09");
    if (codec == "h264_amf") return QStringLiteral("AMD AMF\uFF08\u786C\u4EF6\uFF09");
    if (codec == "libx264") return QStringLiteral("x264\uFF08CPU\uFF09");
    return QString::fromStdString(codec);
}

QString DefaultFolder() {
    return QStandardPaths::writableLocation(QStandardPaths::MoviesLocation) + QStringLiteral("/MyVideoPlayer");
}

QPushButton* MakeMainButton(const QString& object_name, int width, QWidget* parent) {
    auto* button = new QPushButton(parent);
    button->setObjectName(object_name);
    button->setFixedSize(width, 40);
    button->setIconSize({18, 18});
    return button;
}
}  // namespace

RecorderPage::RecorderPage(QWidget* parent) : QWidget(parent) {
    controller_ = new RecordingController(this);
    form_layout::SetUpPage(this, BuildContent());

    ConnectController();
    LoadSettings();
    SetupHotkeys();
    ProbeEncoders();
    OnPhaseChanged(Phase::kIdle);
}

RecorderPage::~RecorderPage() {
    SaveSettings();
    if (encoder_probe_) {
        encoder_probe_->wait();
    }
}

QWidget* RecorderPage::BuildContent() {
    auto* content = new QWidget(this);
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(ui_theme::kFormSectionSpacing);
    column->addWidget(BuildStatusCard());

    QVBoxLayout* area_body = nullptr;
    column->addWidget(MakeSection(QStringLiteral("录制区域"), content, &area_body));
    area_section_ = new CaptureAreaSection(content);
    area_body->addWidget(area_section_);

    column->addWidget(BuildVideoSection());
    column->addWidget(BuildAudioSection());

    QVBoxLayout* camera_body = nullptr;
    column->addWidget(MakeSection(QStringLiteral("摄像头"), content, &camera_body));
    camera_section_ = new CameraSection(content);
    camera_body->addWidget(camera_section_);

    column->addWidget(BuildOutputSection());
    recent_ = new RecentRecordings(content);
    connect(recent_, &RecentRecordings::PlayRequested, this, &RecorderPage::PlayRequested);
    column->addWidget(recent_);
    column->addStretch(1);
    return content;
}

QWidget* RecorderPage::BuildStatusCard() {
    status_card_ = new StatusCard(this);
    pause_button_ = MakeMainButton(QStringLiteral("SecondaryButton"), 96, status_card_);
    connect(pause_button_, &QPushButton::clicked, controller_, &RecordingController::TogglePause);
    start_button_ = MakeMainButton(QStringLiteral("PrimaryButton"), 136, status_card_);
    connect(start_button_, &QPushButton::clicked, this, &RecorderPage::OnStartStop);
    play_button_ = MakeMainButton(QStringLiteral("SecondaryButton"), 96, status_card_);
    play_button_->setText(QStringLiteral("播放"));
    connect(play_button_, &QPushButton::clicked, this, [this] { emit PlayRequested(finished_path_); });
    status_card_->AddButton(play_button_);
    status_card_->AddButton(pause_button_);
    status_card_->AddButton(start_button_);

    warning_label_ = new QLabel(status_card_);
    warning_label_->setWordWrap(true);
    warning_label_->setContentsMargins(ui_theme::kCardPadding, 10, ui_theme::kCardPadding, 10);
    warning_label_->setStyleSheet(QStringLiteral("color: #C77700;"));
    warning_label_->hide();
    status_card_->AddRow(warning_label_);

    hotkey_row_ = new QWidget(status_card_);
    status_card_->AddRow(hotkey_row_);
    return status_card_;
}

QWidget* RecorderPage::BuildVideoSection() {
    QVBoxLayout* body = nullptr;
    video_section_ = MakeSection(QStringLiteral("画面"), this, &body);
    auto* card = new Card(video_section_);
    fps_combo_ = new QComboBox(card);
    for (int fps : kFrameRates) {
        fps_combo_->addItem(QStringLiteral("%1 fps").arg(fps), fps);
    }
    fps_combo_->setCurrentIndex(2);
    quality_combo_ = new QComboBox(card);
    quality_combo_->addItems({QStringLiteral("高（文件较大）"), QStringLiteral("标准"), QStringLiteral("省空间")});
    quality_combo_->setCurrentIndex(1);
    encoder_combo_ = new QComboBox(card);
    encoder_combo_->addItem(EncoderLabel("libx264"), QStringLiteral("libx264"));
    method_combo_ = new QComboBox(card);
    method_combo_->addItems({QStringLiteral("自动"), QStringLiteral("桌面复制（DXGI）"),
                             QStringLiteral("GDI（兼容性好）")});
    method_combo_->setToolTip(QStringLiteral("录制窗口时，「自动」只录窗口本身，不受遮挡影响，但不含它弹出的菜单；"
                                             "其他方式录窗口所在的屏幕区域"));
    connect(method_combo_, &QComboBox::currentIndexChanged, this, &RecorderPage::UpdateHighlightsBox);

    form_layout::FormGrid* grid = form_layout::AddForm(card);
    grid->AddHalves(new QLabel(QStringLiteral("帧率："), card), fps_combo_,
                    new QLabel(QStringLiteral("画质："), card), quality_combo_);
    grid->AddHalves(new QLabel(QStringLiteral("编码器："), card), encoder_combo_,
                    new QLabel(QStringLiteral("捕获方式："), card), method_combo_);
    AddVideoSwitches(card);
    body->addWidget(card);
    return video_section_;
}

void RecorderPage::AddVideoSwitches(Card* card) {
    cursor_box_ = new ToggleSwitch(card);
    cursor_box_->setChecked(true);
    clicks_box_ = new ToggleSwitch(card);
    connect(cursor_box_, &QCheckBox::toggled, clicks_box_, &QCheckBox::setEnabled);
    highlights_box_ = new ToggleSwitch(card);
    highlights_row_ = new SettingRow(QStringLiteral("保留 HDR 高光层次"), QString(), highlights_box_, card);
    card->AddRow(new SettingRow(QStringLiteral("录制鼠标指针"), QString(), cursor_box_, card));
    card->AddRow(new SettingRow(QStringLiteral("高亮鼠标点击"), QStringLiteral("按下鼠标时在指针处显示标记。"),
                                clicks_box_, card));
    card->AddRow(highlights_row_);
}

void RecorderPage::UpdateHighlightsBox() {
    const bool gdi = kMethods[std::clamp(method_combo_->currentIndex(), 0, 2)] == mvp::ScreenCaptureMethod::kGdi;
    const bool hdr = mvp::CaptureDevices::HasHdrMonitor();
    highlights_box_->setEnabled(hdr && !gdi);
    if (!hdr) {
        highlights_row_->SetNote(QStringLiteral("没有显示器开启 HDR。"));
    } else if (gdi) {
        highlights_row_->SetNote(QStringLiteral("GDI 方式不支持。"));
    } else {
        highlights_row_->SetNote(QStringLiteral("压缩比白色更亮的部分，而不是变成一片白；接近白色的普通内容会稍微变暗。"
                                                "录像仍是普通视频。"));
    }
}

QWidget* RecorderPage::BuildAudioSection() {
    QVBoxLayout* body = nullptr;
    QWidget* section = MakeSection(QStringLiteral("声音"), this, &body);
    auto* card = new Card(section);
    system_row_ = new AudioSourceRow(mvp::AudioDeviceKind::kOutput, QStringLiteral("系统声音"), true, card);
    mic_row_ = new AudioSourceRow(mvp::AudioDeviceKind::kInput, QStringLiteral("麦克风"), false, card);
    connect(system_row_, &AudioSourceRow::VolumeChanged, this,
            [this](float volume) { controller_->SetVolume(mvp::AudioSourceKind::kSystemAudio, volume); });
    connect(mic_row_, &AudioSourceRow::VolumeChanged, this,
            [this](float volume) { controller_->SetVolume(mvp::AudioSourceKind::kMicrophone, volume); });
    card->AddRow(system_row_);
    card->AddRow(mic_row_);
    body->addWidget(card);
    auto* note = new QLabel(QStringLiteral("系统声音即耳机或扬声器正在播放的声音；音量在录制中也可调整。"), section);
    note->setObjectName(QStringLiteral("RowNote"));
    body->addWidget(note);
    return section;
}

QWidget* RecorderPage::BuildOutputSection() {
    QVBoxLayout* body = nullptr;
    output_section_ = MakeSection(QStringLiteral("输出"), this, &body);
    auto* card = new Card(output_section_);
    container_combo_ = new QComboBox(card);
    container_combo_->addItem(QStringLiteral("MP4（通用）"), QStringLiteral("mp4"));
    container_combo_->addItem(QStringLiteral("MKV（中断也能保留已录内容）"), QStringLiteral("mkv"));
    form_layout::FormGrid* grid = form_layout::AddForm(card);
    grid->AddRow(new QLabel(QStringLiteral("保存到："), card), BuildFolderRow(card));
    grid->AddHalves(new QLabel(QStringLiteral("格式："), card), container_combo_);

    countdown_box_ = new ToggleSwitch(card);
    countdown_box_->setChecked(true);
    minimize_box_ = new ToggleSwitch(card);
    minimize_box_->setChecked(true);
    card->AddRow(new SettingRow(QStringLiteral("开始前倒计时"), QStringLiteral("点击开始后等待 3 秒再录制。"),
                                countdown_box_, card));
    card->AddRow(new SettingRow(QStringLiteral("录制时最小化本窗口"), QString(), minimize_box_, card));
    body->addWidget(card);
    return output_section_;
}

QWidget* RecorderPage::BuildFolderRow(QWidget* parent) {
    auto* row = new QWidget(parent);
    folder_edit_ = new QLineEdit(row);
    folder_edit_->setReadOnly(true);
    auto* browse = new IconButton(QStringLiteral(":/icons/folder.svg"), ui_theme::kIconSize, row);
    browse->setFixedSize(32, 32);
    browse->setToolTip(QStringLiteral("选择保存位置"));
    connect(browse, &QAbstractButton::clicked, this, [this] {
        const QString folder =
            QFileDialog::getExistingDirectory(this, QStringLiteral("选择保存位置"), folder_edit_->text());
        if (!folder.isEmpty()) folder_edit_->setText(QDir::toNativeSeparators(folder));
    });
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    layout->addWidget(folder_edit_, 1);
    layout->addWidget(browse);
    return row;
}

void RecorderPage::ConnectController() {
    connect(controller_, &RecordingController::PhaseChanged, this, &RecorderPage::OnPhaseChanged);
    connect(controller_, &RecordingController::StatsUpdated, this, &RecorderPage::OnStats);
    connect(controller_, &RecordingController::Finished, this, &RecorderPage::OnFinished);
    connect(controller_, &RecordingController::CameraNeeded, camera_section_, &CameraSection::ReleaseCamera);
    connect(camera_section_, &CameraSection::CameraReleased, controller_, &RecordingController::OnCameraReleased);
    connect(controller_, &RecordingController::DevicesReady, this, &RecorderPage::ReportMissingSources);
    connect(controller_, &RecordingController::DevicesFreed, this, &RecorderPage::UpdateCameraPreview);
    connect(controller_, &RecordingController::StartFailed, this, [this] {
        RestoreMainWindow();
        status_card_->SetStatus(ui_theme::kDanger, QStringLiteral("录制启动失败"), QStringLiteral("请查看日志"));
    });
    connect(controller_, &RecordingController::StagingRegionEdited, area_section_,
            &CaptureAreaSection::SetRegion);
    connect(controller_, &RecordingController::ReselectRequested, area_section_,
            &CaptureAreaSection::PickRegion);
    connect(controller_, &RecordingController::ShowMainRequested, this, &RecorderPage::RestoreMainWindow);
    connect(controller_, &RecordingController::StartRequested, this, &RecorderPage::OnStartStop);
    connect(area_section_, &CaptureAreaSection::AreaChanged, this, &RecorderPage::SyncStagingOverlay);
    connect(area_section_, &CaptureAreaSection::PickingChanged, this, &RecorderPage::SyncStagingOverlay);
}

void RecorderPage::SetupHotkeys() {
    hotkeys_ = new GlobalHotkeys(this);
    const bool start_ok = hotkeys_->RegisterCtrlShiftF(kStartStopHotkeyId, kStartStopKey);
    const bool pause_ok = hotkeys_->RegisterCtrlShiftF(kPauseHotkeyId, kPauseKey);
    connect(hotkeys_, &GlobalHotkeys::Activated, this, [this](int id) {
        if (id == kStartStopHotkeyId) {
            OnStartStop();
        } else if (id == kPauseHotkeyId) {
            controller_->TogglePause();
        }
    });
    ShowHotkeys(start_ok && pause_ok);    const QString start_key = GlobalHotkeys::Text(kStartStopKey);
    start_button_->setToolTip(start_key);
    pause_button_->setToolTip(GlobalHotkeys::Text(kPauseKey));
    controller_->SetStartHotkeyHint(
        QStringLiteral("\u5F00\u59CB\u5F55\u5236 (%1)").arg(start_key));
}

void RecorderPage::ShowHotkeys(bool registered) {
    auto* layout = new QHBoxLayout(hotkey_row_);
    layout->setContentsMargins(ui_theme::kCardPadding, 10, ui_theme::kCardPadding, 10);
    layout->setSpacing(8);
    const auto add_label = [this, layout](const char* object_name, const QString& text) {
        auto* label = new QLabel(text, hotkey_row_);
        label->setObjectName(QLatin1String(object_name));
        layout->addWidget(label);
        return label;
    };
    add_label("KeyCap", GlobalHotkeys::Text(kStartStopKey));
    add_label("RowNote", QStringLiteral("开始 / 停止"));
    layout->addSpacing(12);
    add_label("KeyCap", GlobalHotkeys::Text(kPauseKey));
    add_label("RowNote", QStringLiteral("暂停 / 继续"));
    layout->addStretch(1);
    if (!registered) {
        add_label("RowNote", QStringLiteral("部分被其他程序占用，未生效"))
            ->setStyleSheet(QStringLiteral("color: #C77700;"));
    }
}

void RecorderPage::ProbeEncoders() {
    // Opening every hardware encoder takes a moment: off the GUI thread.
    QThread* probe = QThread::create([this] { probed_encoders_ = mvp::CaptureDevices::VideoEncoders(); });
    encoder_probe_ = probe;
    connect(probe, &QThread::finished, this, &RecorderPage::PopulateEncoders);
    connect(probe, &QThread::finished, probe, &QObject::deleteLater);
    probe->start(QThread::LowPriority);
}

void RecorderPage::PopulateEncoders() {
    // Without a saved choice the first, i.e. a hardware encoder when there is one.
    const QString saved = QSettings().value("recorder/video/encoder").toString();
    const QSignalBlocker blocker(encoder_combo_);
    encoder_combo_->clear();
    for (const std::string& codec : probed_encoders_) {
        encoder_combo_->addItem(EncoderLabel(codec), QString::fromStdString(codec));
    }
    if (encoder_combo_->count() == 0) {
        encoder_combo_->addItem(EncoderLabel("libx264"), QStringLiteral("libx264"));
    }
    const int index = encoder_combo_->findData(saved);
    encoder_combo_->setCurrentIndex(index >= 0 ? index : 0);
}

void RecorderPage::OnStartStop() {
    switch (controller_->phase()) {
        case Phase::kIdle:
            StartRecording();
            break;
        case Phase::kCountdown:
        case Phase::kStarting:
        case Phase::kRecording:
        case Phase::kPaused:
            controller_->Stop();
            break;
        case Phase::kStopping:
            break;
    }
}

void RecorderPage::StartRecording() {
    mvp::RecordOptions options;
    QString problem;
    if (!BuildOptions(&options, &problem)) {
        SPDLOG_INFO("UI: cannot record yet: {}", problem.toStdString());
        status_card_->SetStatus(ui_theme::kWarning, QStringLiteral("还不能开始"), problem);
        RestoreMainWindow();
        return;
    }
    SPDLOG_INFO("UI: start recording to '{}'", options.output_path);
    SaveSettings();
    warning_label_->hide();
    requested_ = options;

    RecordingController::Presentation presentation;
    presentation.countdown_seconds = countdown_box_->isChecked() ? kCountdownSeconds : 0;
    presentation.area = area_section_->Area();
    presentation.outline = area_section_->Mode() != mvp::CaptureMode::kMonitor;
    presentation.follow_window = area_section_->Mode() == mvp::CaptureMode::kWindow ? area_section_->WindowId() : 0;
    if (minimize_box_->isChecked()) {
        window()->showMinimized();
    }
    controller_->Start(options, presentation);
}

bool RecorderPage::BuildOptions(mvp::RecordOptions* options, QString* problem) const {
    if (!area_section_->Fill(&options->video, problem)) {
        return false;
    }
    options->video.frame_rate = fps_combo_->currentData().toInt();
    options->video.capture_cursor = cursor_box_->isChecked();
    options->video.highlight_clicks = cursor_box_->isChecked() && clicks_box_->isChecked();
    options->video.method = kMethods[std::clamp(method_combo_->currentIndex(), 0, 2)];
    options->video.compress_highlights = highlights_box_->isChecked();
    options->system_audio = system_row_->Options();
    options->microphone = mic_row_->Options();
    options->camera = camera_section_->Options();
    options->video_encoder.codec_name = encoder_combo_->currentData().toString().toStdString();
    options->video_encoder.crf = kQualityCrf[std::clamp(quality_combo_->currentIndex(), 0, 2)];
    options->audio_encoder.codec_name = "aac";
    options->audio_encoder.rate_control = mvp::RateControlMode::kBitrate;
    options->audio_encoder.bitrate_bps = kAudioBitrate;
    if (!QDir().mkpath(folder_edit_->text())) {
        // 无法创建输出文件夹
        *problem = QStringLiteral("\u65E0\u6CD5\u521B\u5EFA\u8F93\u51FA\u6587\u4EF6\u5939");
        return false;
    }
    const qint64 free_bytes = QStorageInfo(folder_edit_->text()).bytesAvailable();
    if (free_bytes >= 0 && free_bytes < options->min_free_bytes) {
        // 磁盘空间不足（剩余 %1），请更换保存位置
        *problem = QStringLiteral("\u78C1\u76D8\u7A7A\u95F4\u4E0D\u8DB3\uFF08\u5269\u4F59 %1\uFF09\uFF0C"
                                  "\u8BF7\u66F4\u6362\u4FDD\u5B58\u4F4D\u7F6E").arg(shared_ui::FormatBytes(free_bytes));
        return false;
    }
    options->output_path = NextOutputPath().toStdString();
    return true;
}

QString RecorderPage::NextOutputPath() const {
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss"));
    const QString name = QStringLiteral("\u5F55\u5C4F_%1.%2").arg(stamp, container_combo_->currentData().toString());
    return QDir(folder_edit_->text()).filePath(name);  // 录屏_<time>.<ext>
}

void RecorderPage::OnPhaseChanged(Phase phase) {
    const bool idle = phase == Phase::kIdle;
    const bool cancellable = phase == Phase::kCountdown || phase == Phase::kStarting;
    ShowStartButton(idle, cancellable);
    start_button_->setEnabled(phase != Phase::kStopping);
    pause_button_->setVisible(phase == Phase::kRecording || phase == Phase::kPaused);
    play_button_->hide();  // Until a recording has been saved
    pause_button_->setText(phase == Phase::kPaused ? QStringLiteral("继续") : QStringLiteral("暂停"));
    for (QWidget* locked : {static_cast<QWidget*>(area_section_), video_section_,
                            static_cast<QWidget*>(camera_section_), output_section_}) {
        locked->setEnabled(idle);
    }
    system_row_->SetLocked(!idle);
    mic_row_->SetLocked(!idle);
    UpdateCameraPreview();
    if (phase == Phase::kCountdown) {
        status_card_->SetStatus(ui_theme::kWarning, QStringLiteral("即将开始…"));
    } else if (phase == Phase::kStarting) {
        status_card_->SetStatus(ui_theme::kWarning, QStringLiteral("正在启动…"));
    } else if (phase == Phase::kStopping) {
        status_card_->SetStatus(ui_theme::kWarning, QStringLiteral("正在保存…"));
    } else if (idle) {
        status_card_->SetStatus(ui_theme::kSuccess, QStringLiteral("就绪"));  // How a recording ended follows
    }
}

void RecorderPage::ShowStartButton(bool idle, bool cancellable) {
    const bool stops = !idle && !cancellable;
    // The leading spaces keep the icon off the text.
    start_button_->setText(idle ? QStringLiteral("  开始录制") : cancellable ? QStringLiteral("取消")
                                                                             : QStringLiteral("  停止录制"));
    const QString icon = stops ? QStringLiteral(":/icons/stop.svg") : QStringLiteral(":/icons/record_dot.svg");
    start_button_->setIcon(cancellable ? QIcon() : shared_ui::LoadSvgIcon(icon, Qt::white));
    if (start_button_->property("danger").toBool() != stops) {
        start_button_->setProperty("danger", stops);
        start_button_->style()->unpolish(start_button_);  // Style sheets do not watch properties
        start_button_->style()->polish(start_button_);
    }
}

void RecorderPage::OnStats(const mvp::RecordingStats& stats) {
    system_row_->SetLevel(stats.system_audio_level);
    mic_row_->SetLevel(stats.microphone_level);
    const bool paused = controller_->phase() == Phase::kPaused;
    QString details = shared_ui::FormatBytes(stats.bytes_written);
    if (stats.frames_dropped > 0) {
        details += QStringLiteral("  ·  丢帧 %1").arg(stats.frames_dropped);
    }
    status_card_->SetStatus(paused ? ui_theme::kWarning : ui_theme::kDanger,
                            (paused ? QStringLiteral("已暂停  ") : QStringLiteral("录制中  ")) +
                                shared_ui::FormatDuration(stats.elapsed_seconds),
                            details);
}

void RecorderPage::OnFinished(const QString& path, mvp::RecordResult result) {
    system_row_->ResetLevel();
    mic_row_->ResetLevel();
    RestoreMainWindow();
    const QFileInfo file(path);
    const bool saved = file.exists() && file.size() > 0;
    const QString native = QDir::toNativeSeparators(path);
    if (result == mvp::RecordResult::kSucceeded) {
        status_card_->SetStatus(ui_theme::kSuccess, QStringLiteral("已保存"), native);
    } else if (result == mvp::RecordResult::kDiskFull) {
        status_card_->SetStatus(ui_theme::kWarning, QStringLiteral("磁盘空间不足，已提前停止并保存"), native);
    } else if (saved) {
        status_card_->SetStatus(ui_theme::kWarning, QStringLiteral("录制中断，已保存部分内容"), native);
    } else {
        status_card_->SetStatus(ui_theme::kDanger, QStringLiteral("录制失败"), QStringLiteral("请查看日志"));
    }
    if (saved) {
        finished_path_ = path;
        play_button_->show();
        recent_->Add(path);
    }
}

void RecorderPage::ReportMissingSources() {
    const mvp::RecordingSources sources = controller_->Sources();
    QStringList missing;
    if (requested_.system_audio.enabled && !sources.system_audio) missing << QStringLiteral("\u7CFB\u7EDF\u58F0\u97F3");
    if (requested_.microphone.enabled && !sources.microphone) missing << QStringLiteral("\u9EA6\u514B\u98CE");
    if (requested_.camera.enabled && !sources.camera) missing << QStringLiteral("\u6444\u50CF\u5934");
    if (missing.isEmpty()) {
        return;
    }
    // 未能打开%1，本次录制不包含它们
    warning_label_->setText(QStringLiteral("\u672A\u80FD\u6253\u5F00%1\uFF0C\u672C\u6B21\u5F55\u5236\u4E0D\u5305\u542B"
                                           "\u5B83\u4EEC").arg(missing.join(QStringLiteral("\u3001"))));
    warning_label_->show();
    controller_->ShowNotice(warning_label_->text());  // This window may be minimized.
}

// A camera usually serves one client at a time, and the recording comes first.
void RecorderPage::UpdateCameraPreview() {
    camera_section_->SetPreviewAllowed(controller_->DevicesFree() && isVisible() && !window()->isMinimized());
}

void RecorderPage::ShutdownOverlays() {
    shutting_down_ = true;
    controller_->HideAllOverlays();
}

void RecorderPage::SyncStagingOverlay() {
    const QWidget* top = window();
    const bool window_alive = top && (top->isVisible() || top->isMinimized());
    const bool should_stage = !shutting_down_ && window_alive && !isHidden() &&
                              area_section_->Mode() == mvp::CaptureMode::kRegion &&
                              !area_section_->IsPicking() && area_section_->Region().has_value();
    controller_->SetStagingRegion(should_stage ? area_section_->Region() : std::nullopt);
}

void RecorderPage::RestoreMainWindow() {
    QWidget* main_window = window();
    main_window->showNormal();
    main_window->raise();
    main_window->activateWindow();
}

void RecorderPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (controller_->phase() == Phase::kIdle) {
        area_section_->Refresh();
        UpdateHighlightsBox();
        system_row_->RefreshDevices();
        mic_row_->RefreshDevices();
        camera_section_->RefreshDevices();
        camera_section_->SetPreviewAllowed(controller_->DevicesFree());
    }
    recent_->Refresh();
    SyncStagingOverlay();
}

void RecorderPage::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    camera_section_->SetPreviewAllowed(false);
    SyncStagingOverlay();
}

void RecorderPage::LoadSettings() {
    QSettings settings;
    area_section_->LoadSettings(settings);
    fps_combo_->setCurrentIndex(std::max(0, fps_combo_->findData(settings.value("recorder/video/fps", 30).toInt())));
    quality_combo_->setCurrentIndex(std::clamp(settings.value("recorder/video/quality", 1).toInt(), 0, 2));
    method_combo_->setCurrentIndex(std::clamp(settings.value("recorder/video/method", 0).toInt(), 0, 2));
    cursor_box_->setChecked(settings.value("recorder/video/cursor", true).toBool());
    clicks_box_->setChecked(settings.value("recorder/video/clicks", false).toBool());
    highlights_box_->setChecked(settings.value("recorder/video/compress_highlights", false).toBool());
    system_row_->LoadSettings(settings, QStringLiteral("recorder/system_audio/"));
    mic_row_->LoadSettings(settings, QStringLiteral("recorder/microphone/"));
    camera_section_->LoadSettings(settings);
    const QString folder = settings.value("recorder/output/folder", DefaultFolder()).toString();
    folder_edit_->setText(QDir::toNativeSeparators(folder));
    const int container = container_combo_->findData(settings.value("recorder/output/container", "mp4").toString());
    container_combo_->setCurrentIndex(std::max(0, container));
    countdown_box_->setChecked(settings.value("recorder/output/countdown", true).toBool());
    minimize_box_->setChecked(settings.value("recorder/output/minimize", true).toBool());
}

void RecorderPage::SaveSettings() const {
    QSettings settings;
    area_section_->SaveSettings(settings);
    settings.setValue("recorder/video/fps", fps_combo_->currentData().toInt());
    settings.setValue("recorder/video/quality", quality_combo_->currentIndex());
    settings.setValue("recorder/video/encoder", encoder_combo_->currentData().toString());
    settings.setValue("recorder/video/method", method_combo_->currentIndex());
    settings.setValue("recorder/video/cursor", cursor_box_->isChecked());
    settings.setValue("recorder/video/clicks", clicks_box_->isChecked());
    settings.setValue("recorder/video/compress_highlights", highlights_box_->isChecked());
    system_row_->SaveSettings(settings, QStringLiteral("recorder/system_audio/"));
    mic_row_->SaveSettings(settings, QStringLiteral("recorder/microphone/"));
    camera_section_->SaveSettings(settings);
    settings.setValue("recorder/output/folder", folder_edit_->text());
    settings.setValue("recorder/output/container", container_combo_->currentData().toString());
    settings.setValue("recorder/output/countdown", countdown_box_->isChecked());
    settings.setValue("recorder/output/minimize", minimize_box_->isChecked());
}
