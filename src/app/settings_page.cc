#include "settings_page.h"

#include <algorithm>

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QImage>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <spdlog/spdlog.h>

#include "app_theme.h"
#include "card.h"
#include "form_layout.h"
#include "mvp/logging.h"
#include "mvp/media_player.h"
#include "setting_row.h"
#include "toggle_switch.h"

namespace {

constexpr int kDiagnosticsRefreshMs = 500;

constexpr char kKeyHardwareDecode[] = "pipeline/hardware_decode";
constexpr char kKeyGpuEffects[] = "pipeline/gpu_effects";
constexpr char kKeyZeroCopy[] = "pipeline/zero_copy";
constexpr char kKeyLogLevel[] = "logging/level";

struct LogLevelEntry {
    mvp::logging::Level level;
    const char* name;
};

constexpr LogLevelEntry kLogLevels[] = {
    {mvp::logging::Level::kTrace, "Trace"}, {mvp::logging::Level::kDebug, "Debug"},
    {mvp::logging::Level::kInfo, "Info"},   {mvp::logging::Level::kWarn, "Warn"},
    {mvp::logging::Level::kError, "Error"},
};

QString StateName(mvp::PlaybackState state) {
    switch (state) {
        case mvp::PlaybackState::kIdle: return QStringLiteral("\u7A7A\u95F2");               // 空闲
        case mvp::PlaybackState::kReady: return QStringLiteral("\u5C31\u7EEA");              // 就绪
        case mvp::PlaybackState::kPlaying: return QStringLiteral("\u64AD\u653E\u4E2D");      // 播放中
        case mvp::PlaybackState::kPaused: return QStringLiteral("\u5DF2\u6682\u505C");       // 已暂停
        case mvp::PlaybackState::kFinished: return QStringLiteral("\u64AD\u653E\u7ED3\u675F");  // 播放结束
        case mvp::PlaybackState::kError: return QStringLiteral("\u9519\u8BEF");              // 错误
    }
    return {};
}

QPushButton* MakeButton(const QString& text, QWidget* parent) {
    auto* button = new QPushButton(text, parent);
    button->setObjectName(QStringLiteral("SecondaryButton"));
    return button;
}

// Adds a small caption with a value below it; returns the value's label.
QLabel* AddReading(QGridLayout* grid, int row, int column, const QString& caption, QWidget* parent) {
    auto* name = new QLabel(caption, parent);
    name->setObjectName(QStringLiteral("RowNote"));
    auto* value = new QLabel(parent);
    value->setObjectName(QStringLiteral("RowTitle"));
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* cell = new QVBoxLayout();
    cell->setSpacing(3);
    cell->addWidget(name);
    cell->addWidget(value);
    grid->addLayout(cell, row, column);
    grid->setColumnStretch(column, 1);
    return value;
}

}  // namespace

SettingsPage::SettingsPage(mvp::MediaPlayer* player, QWidget* parent)
    : QWidget(parent), player_(player) {
    auto* column = new QWidget(this);
    auto* layout = new QVBoxLayout(column);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(ui_theme::kFormSectionSpacing);
    layout->addWidget(BuildPipelineSection());
    layout->addWidget(BuildDiagnosticsSection());
    layout->addWidget(BuildLoggingSection());
    layout->addWidget(BuildDebugSection());
    layout->addStretch(1);
    form_layout::SetUpPage(this, column);

    refresh_timer_ = new QTimer(this);
    connect(refresh_timer_, &QTimer::timeout, this, &SettingsPage::RefreshDiagnostics);
    LoadSettings();
}

QWidget* SettingsPage::BuildPipelineSection() {
    QVBoxLayout* body = nullptr;
    QWidget* section = form_layout::MakeSection(QStringLiteral("解码与渲染"), this, &body);
    auto* card = new Card(section);
    hw_decode_box_ = new ToggleSwitch(card);
    gpu_effects_box_ = new ToggleSwitch(card);
    zero_copy_box_ = new ToggleSwitch(card);
    for (QCheckBox* box : {hw_decode_box_, gpu_effects_box_, zero_copy_box_}) {
        connect(box, &QCheckBox::toggled, this, &SettingsPage::ApplyPipelineOptions);
    }
    card->AddRow(new SettingRow(QStringLiteral("硬件解码"),
                                QStringLiteral("用显卡解码视频（D3D11VA）。关闭后使用 CPU 软件解码。"),
                                hw_decode_box_, card));
    card->AddRow(new SettingRow(QStringLiteral("GPU 特效处理"),
                                QStringLiteral("特效直接在显卡上执行。关闭后硬件帧先下载到内存，由 CPU 处理。"),
                                gpu_effects_box_, card));
    card->AddRow(new SettingRow(QStringLiteral("硬件帧零拷贝呈现"),
                                QStringLiteral("解码后的画面直接显示。关闭后先下载到内存，再上传为纹理。"),
                                zero_copy_box_, card));
    body->addWidget(card);
    auto* note = new QLabel(QStringLiteral("修改立即生效：已打开的文件会在当前位置重建播放管线。"), section);
    note->setObjectName(QStringLiteral("RowNote"));
    body->addWidget(note);
    return section;
}

QWidget* SettingsPage::BuildDiagnosticsSection() {
    QVBoxLayout* body = nullptr;
    QWidget* section = form_layout::MakeSection(QStringLiteral("当前管线"), this, &body);
    auto* card = new Card(section);
    auto* readings = new QWidget(card);
    auto* grid = new QGridLayout(readings);
    grid->setContentsMargins(ui_theme::kCardPadding, 14, ui_theme::kCardPadding, 14);
    grid->setHorizontalSpacing(ui_theme::kCardPadding);
    grid->setVerticalSpacing(16);
    state_label_ = AddReading(grid, 0, 0, QStringLiteral("播放状态"), readings);
    codec_label_ = AddReading(grid, 0, 1, QStringLiteral("视频编码"), readings);
    decoder_label_ = AddReading(grid, 0, 2, QStringLiteral("解码方式"), readings);
    renderer_label_ = AddReading(grid, 0, 3, QStringLiteral("渲染后端"), readings);
    frames_label_ = AddReading(grid, 1, 0, QStringLiteral("已呈现帧数"), readings);
    position_label_ = AddReading(grid, 1, 1, QStringLiteral("播放位置"), readings);
    duration_label_ = AddReading(grid, 1, 2, QStringLiteral("总时长"), readings);
    fps_label_ = AddReading(grid, 1, 3, QStringLiteral("帧率"), readings);
    card->AddRow(readings);
    body->addWidget(card);
    return section;
}

QWidget* SettingsPage::BuildLoggingSection() {
    QVBoxLayout* body = nullptr;
    QWidget* section = form_layout::MakeSection(QStringLiteral("日志"), this, &body);
    auto* card = new Card(section);
    log_level_combo_ = new QComboBox(card);
    log_level_combo_->setFixedWidth(140);
    for (const LogLevelEntry& entry : kLogLevels) {
        log_level_combo_->addItem(QString::fromLatin1(entry.name), static_cast<int>(entry.level));
    }
    connect(log_level_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &SettingsPage::ApplyLogLevel);
    card->AddRow(new SettingRow(QStringLiteral("日志级别"), QStringLiteral("只记录该级别及更严重的日志。"),
                                log_level_combo_, card));

    console_box_ = new ToggleSwitch(card);
    connect(console_box_, &QCheckBox::toggled, this,
            [](bool enabled) { mvp::logging::SetConsoleLoggingEnabled(enabled); });
    card->AddRow(new SettingRow(QStringLiteral("输出到控制台"), QString(), console_box_, card));

    const QString path = QString::fromStdString(mvp::logging::FileLogPath());
    auto* open_dir = MakeButton(QStringLiteral("打开日志目录"), card);
    open_dir->setEnabled(!path.isEmpty());
    connect(open_dir, &QPushButton::clicked, this, [path] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    });
    auto* file_row = new SettingRow(QStringLiteral("日志文件"),
                                    path.isEmpty() ? QStringLiteral("未启用") : QDir::toNativeSeparators(path),
                                    open_dir, card);
    file_row->note_label()->setTextInteractionFlags(Qt::TextSelectableByMouse);
    card->AddRow(file_row);
    body->addWidget(card);
    return section;
}

QWidget* SettingsPage::BuildDebugSection() {
    QVBoxLayout* body = nullptr;
    QWidget* section = form_layout::MakeSection(QStringLiteral("调试"), this, &body);
    auto* card = new Card(section);
    auto* capture = MakeButton(QStringLiteral("保存截图…"), card);
    connect(capture, &QPushButton::clicked, this, &SettingsPage::SaveScreenshot);
    auto* row = new SettingRow(QStringLiteral("当前帧截图"), QStringLiteral("把正在显示的画面（含特效）保存为 PNG。"),
                               capture, card);
    debug_status_label_ = row->note_label();
    debug_status_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    card->AddRow(row);
    body->addWidget(card);
    return section;
}

void SettingsPage::LoadSettings() {
    QSettings settings;
    const mvp::PlayerOptions defaults;
    {
        const QSignalBlocker b1(hw_decode_box_), b2(gpu_effects_box_), b3(zero_copy_box_);
        hw_decode_box_->setChecked(settings.value(kKeyHardwareDecode, defaults.hardware_decode).toBool());
        gpu_effects_box_->setChecked(settings.value(kKeyGpuEffects, defaults.gpu_effects).toBool());
        zero_copy_box_->setChecked(settings.value(kKeyZeroCopy, defaults.zero_copy).toBool());
    }
    ApplyPipelineOptions();

    const int saved_level = settings.value(kKeyLogLevel, static_cast<int>(mvp::logging::GetLevel())).toInt();
    const int index = std::max(0, log_level_combo_->findData(saved_level));
    {
        const QSignalBlocker blocker(log_level_combo_);
        log_level_combo_->setCurrentIndex(index);
    }
    ApplyLogLevel(index);

    const QSignalBlocker blocker(console_box_);
    console_box_->setChecked(mvp::logging::IsConsoleLoggingEnabled());
}

void SettingsPage::ApplyPipelineOptions() {
    mvp::PlayerOptions options;
    options.hardware_decode = hw_decode_box_->isChecked();
    options.gpu_effects = gpu_effects_box_->isChecked();
    options.zero_copy = zero_copy_box_->isChecked();
    // Both switches only concern hardware frames.
    gpu_effects_box_->setEnabled(options.hardware_decode);
    zero_copy_box_->setEnabled(options.hardware_decode);

    QSettings settings;
    settings.setValue(kKeyHardwareDecode, options.hardware_decode);
    settings.setValue(kKeyGpuEffects, options.gpu_effects);
    settings.setValue(kKeyZeroCopy, options.zero_copy);

    SPDLOG_INFO("UI: player options hardware_decode={} gpu_effects={} zero_copy={}", options.hardware_decode,
                options.gpu_effects, options.zero_copy);
    player_->SetOptions(options);
    RefreshDiagnostics();
}

void SettingsPage::ApplyLogLevel(int index) {
    const int level = log_level_combo_->itemData(index).toInt();
    mvp::logging::SetLevel(static_cast<mvp::logging::Level>(level));
    QSettings().setValue(kKeyLogLevel, level);
}

void SettingsPage::RefreshDiagnostics() {
    const mvp::PipelineInfo info = player_->GetPipelineInfo();
    const QString none = QStringLiteral("\u65E0");  // 无
    const bool has_video = !info.video_codec.empty();
    state_label_->setText(StateName(player_->State()));
    codec_label_->setText(has_video ? QString::fromStdString(info.video_codec) : none);
    if (!has_video) {
        decoder_label_->setText(none);
    } else if (info.hardware_decoding) {
        decoder_label_->setText(QStringLiteral("GPU (D3D11VA)"));
    } else {
        decoder_label_->setText(QStringLiteral("CPU (\u8F6F\u4EF6\u89E3\u7801)"));  // CPU (软件解码)
    }
    renderer_label_->setText(info.renderer.empty() ? none : QString::fromStdString(info.renderer));
    frames_label_->setText(QString::number(info.frames_presented));
    position_label_->setText(QStringLiteral("%1 s").arg(player_->CurrentPosition(), 0, 'f', 3));
    duration_label_->setText(QStringLiteral("%1 s").arg(player_->Duration(), 0, 'f', 3));
    fps_label_->setText(has_video ? QStringLiteral("%1 fps").arg(player_->VideoFps(), 0, 'f', 2) : none);
}

void SettingsPage::SaveScreenshot() {
    const mvp::CapturedFrame frame = player_->CaptureFrame();
    if (frame.width == 0) {
        debug_status_label_->setText(QStringLiteral("\u6CA1\u6709\u53EF\u622A\u56FE\u7684\u753B\u9762"));  // 没有可截图的画面
        return;
    }
    const QString suggested = QStringLiteral("frame_%1.png").arg(frame.pts, 0, 'f', 3);
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("\u4FDD\u5B58\u622A\u56FE"),  // 保存截图
                                                      suggested,
                                                      QStringLiteral("PNG \u56FE\u7247 (*.png)"));  // PNG 图片
    if (path.isEmpty()) {
        return;
    }
    const QImage image(frame.rgba.data(), frame.width, frame.height, frame.width * 4, QImage::Format_RGBA8888);
    const bool saved = image.save(path, "PNG");
    const QString prefix = saved ? QStringLiteral("\u5DF2\u4FDD\u5B58\uFF1A")    // 已保存：
                                 : QStringLiteral("\u4FDD\u5B58\u5931\u8D25\uFF1A");  // 保存失败：
    debug_status_label_->setText(prefix + QDir::toNativeSeparators(path));
}

void SettingsPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    RefreshDiagnostics();
    refresh_timer_->start(kDiagnosticsRefreshMs);
}

void SettingsPage::hideEvent(QHideEvent* event) {
    refresh_timer_->stop();
    QWidget::hideEvent(event);
}
