#include "transcoder_page.h"

#include <filesystem>

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

#include <spdlog/spdlog.h>

#include "icon_button.h"
#include "app_theme.h"
#include "mvp/container_probe.h"
#include "shared_ui.h"

namespace {

using shared_ui::LoadSvgIcon;
using shared_ui::MakeSectionHeader;

struct QualityPreset {
    int crf;
    const char* encoder_preset;
};

// 高质量 / 均衡 / 快速 — indices match quality_preset_combo_'s items.
constexpr QualityPreset kQualityPresets[3] = {
    {18, "slow"},
    {23, "medium"},
    {28, "fast"},
};

}  // namespace

TranscoderPage::TranscoderPage(QWidget* parent) : QWidget(parent) {
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, ui_theme::kBgContent);
    setPalette(pal);
    setStyleSheet(shared_ui::FormStyleSheet());
    SetupUi();
}

TranscoderPage::~TranscoderPage() = default;

void TranscoderPage::SetupUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(ui_theme::kContentPadding, ui_theme::kContentPadding,
                               ui_theme::kContentPadding, ui_theme::kContentPadding);
    layout->setSpacing(20);
    layout->addWidget(BuildFileSection());
    layout->addWidget(BuildBasicSection());
    layout->addWidget(BuildAdvancedSection());
    layout->addWidget(BuildActionSection());
    layout->addStretch(1);
}

QWidget* TranscoderPage::BuildFileSection() {
    auto* container = new QWidget(this);
    auto* v = new QVBoxLayout(container);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(10);
    v->addWidget(MakeSectionHeader(QStringLiteral("\u6587\u4EF6"), container));  // 文件

    auto* source_row = new QHBoxLayout();
    source_row->setSpacing(8);
    source_row->addWidget(new QLabel(QStringLiteral("\u8F93\u5165\u6587\u4EF6\uFF1A"), container));
    source_path_edit_ = new QLineEdit(container);
    source_path_edit_->setReadOnly(true);
    source_path_edit_->setPlaceholderText(
        QStringLiteral("\u9009\u62E9\u8981\u8F6C\u7801\u7684\u89C6\u9891\u6587\u4EF6\u2026"));
    source_row->addWidget(source_path_edit_, 1);
    browse_source_btn_ = new IconButton(IconButton::IconKind::kOpenFolder, container);
    browse_source_btn_->setFixedSize(30, 30);
    browse_source_btn_->SetCustomIcon(LoadSvgIcon(QStringLiteral(":/icons/file_open.svg"), 18));
    connect(browse_source_btn_, &QAbstractButton::clicked, this, &TranscoderPage::OnBrowseSource);
    source_row->addWidget(browse_source_btn_);
    v->addLayout(source_row);

    auto* output_row = new QHBoxLayout();
    output_row->setSpacing(8);
    output_row->addWidget(new QLabel(QStringLiteral("\u8F93\u51FA\u6587\u4EF6\uFF1A"), container));
    output_path_edit_ = new QLineEdit(container);
    output_path_edit_->setReadOnly(true);
    output_path_edit_->setPlaceholderText(
        QStringLiteral("\u9009\u62E9\u8F93\u51FA\u4F4D\u7F6E\u2026"));
    output_row->addWidget(output_path_edit_, 1);
    browse_output_btn_ = new IconButton(IconButton::IconKind::kOpenFolder, container);
    browse_output_btn_->setFixedSize(30, 30);
    browse_output_btn_->SetCustomIcon(LoadSvgIcon(QStringLiteral(":/icons/file_open.svg"), 18));
    connect(browse_output_btn_, &QAbstractButton::clicked, this, &TranscoderPage::OnBrowseOutput);
    output_row->addWidget(browse_output_btn_);
    v->addLayout(output_row);

    return container;
}

QWidget* TranscoderPage::BuildBasicSection() {
    auto* group = new QWidget(this);
    auto* v = new QVBoxLayout(group);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(10);
    v->addWidget(MakeSectionHeader(QStringLiteral("\u57FA\u7840\u8BBE\u7F6E"), group));  // 基础设置

    auto* form = new QFormLayout();
    form->setVerticalSpacing(10);
    form->setHorizontalSpacing(12);

    container_combo_ = new QComboBox(group);
    container_combo_->addItems({"mp4", "mkv"});
    connect(container_combo_, &QComboBox::currentIndexChanged, this,
            &TranscoderPage::OnContainerChanged);
    form->addRow(QStringLiteral("\u5BB9\u5668\u683C\u5F0F\uFF1A"), container_combo_);

    video_encoder_combo_ = new QComboBox(group);
    form->addRow(QStringLiteral("\u89C6\u9891\u7F16\u7801\u5668\uFF1A"), video_encoder_combo_);

    audio_encoder_combo_ = new QComboBox(group);
    form->addRow(QStringLiteral("\u97F3\u9891\u7F16\u7801\u5668\uFF1A"), audio_encoder_combo_);

    quality_preset_combo_ = new QComboBox(group);
    quality_preset_combo_->addItems({QStringLiteral("\u9AD8\u8D28\u91CF"),
                                     QStringLiteral("\u5747\u8861"),
                                     QStringLiteral("\u5FEB\u901F")});
    quality_preset_combo_->setCurrentIndex(1);  // 均衡 — matches EncodeParams defaults
    connect(quality_preset_combo_, &QComboBox::currentIndexChanged, this,
            &TranscoderPage::OnQualityPresetChanged);
    form->addRow(QStringLiteral("\u753B\u8D28\u9884\u8BBE\uFF1A"), quality_preset_combo_);

    v->addLayout(form);
    RefreshEncoderOptions();
    return group;
}

QWidget* TranscoderPage::BuildAdvancedSection() {
    auto* container = new QWidget(this);
    auto* v = new QVBoxLayout(container);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(10);
    v->addWidget(BuildAdvancedHeader(container));

    advanced_body_ = BuildAdvancedForm(container);
    advanced_body_->setVisible(false);
    v->addWidget(advanced_body_);
    return container;
}

QWidget* TranscoderPage::BuildAdvancedHeader(QWidget* parent) {
    auto* header = new QWidget(parent);
    header->setFixedHeight(24);
    auto* header_layout = new QHBoxLayout(header);
    header_layout->setContentsMargins(0, 0, 0, 0);
    header_layout->addWidget(
        MakeSectionHeader(QStringLiteral("\u9AD8\u7EA7\u8BBE\u7F6E"), header));  // 高级设置
    header_layout->addStretch(1);

    advanced_chevron_ = new IconButton(IconButton::IconKind::kChevronRight, header);
    advanced_chevron_->setFixedSize(18, 18);
    advanced_chevron_->SetCustomIcon(
        LoadSvgIcon(QStringLiteral(":/icons/chevron_right.svg"), 16));
    connect(advanced_chevron_, &QAbstractButton::clicked, this,
            &TranscoderPage::OnAdvancedToggled);
    header_layout->addWidget(advanced_chevron_);
    return header;
}

QWidget* TranscoderPage::BuildAdvancedForm(QWidget* parent) {
    auto* body = new QWidget(parent);
    advanced_form_ = new QFormLayout(body);
    advanced_form_->setVerticalSpacing(10);
    advanced_form_->setHorizontalSpacing(12);
    advanced_form_->setContentsMargins(0, 4, 0, 0);

    rate_control_combo_ = new QComboBox(body);
    rate_control_combo_->addItems({QStringLiteral("CRF\uFF08\u6052\u5B9A\u8D28\u91CF\uFF09"),
                                   QStringLiteral("\u76EE\u6807\u7801\u7387")});
    connect(rate_control_combo_, &QComboBox::currentIndexChanged, this,
            &TranscoderPage::OnRateControlModeChanged);
    advanced_form_->addRow(QStringLiteral("\u7801\u7387\u63A7\u5236\uFF1A"), rate_control_combo_);

    crf_spin_ = new QSpinBox(body);
    crf_spin_->setRange(0, 51);
    crf_spin_->setValue(23);
    advanced_form_->addRow(QStringLiteral("CRF\uFF1A"), crf_spin_);

    bitrate_spin_ = new QSpinBox(body);
    bitrate_spin_->setRange(100, 100000);
    bitrate_spin_->setValue(2000);
    bitrate_spin_->setSuffix(" kbps");
    advanced_form_->addRow(QStringLiteral("\u76EE\u6807\u7801\u7387\uFF1A"), bitrate_spin_);
    advanced_form_->setRowVisible(bitrate_spin_, false);

    gop_spin_ = new QSpinBox(body);
    gop_spin_->setRange(1, 1000);
    gop_spin_->setValue(250);
    advanced_form_->addRow(QStringLiteral("GOP \u5927\u5C0F\uFF1A"), gop_spin_);

    max_b_frames_spin_ = new QSpinBox(body);
    max_b_frames_spin_->setRange(0, 16);
    max_b_frames_spin_->setValue(2);
    advanced_form_->addRow(QStringLiteral("\u6700\u5927 B \u5E27\u6570\uFF1A"), max_b_frames_spin_);

    audio_bitrate_spin_ = new QSpinBox(body);
    audio_bitrate_spin_->setRange(32, 512);
    audio_bitrate_spin_->setValue(128);
    audio_bitrate_spin_->setSuffix(" kbps");
    advanced_form_->addRow(QStringLiteral("\u97F3\u9891\u7801\u7387\uFF1A"), audio_bitrate_spin_);

    return body;
}

QWidget* TranscoderPage::BuildActionSection() {
    auto* container = new QWidget(this);
    auto* v = new QVBoxLayout(container);
    v->setContentsMargins(0, 4, 0, 0);
    v->setSpacing(10);

    start_cancel_btn_ = new QPushButton(QStringLiteral("\u5F00\u59CB\u8F6C\u7801"), container);
    start_cancel_btn_->setObjectName(QStringLiteral("PrimaryButton"));
    start_cancel_btn_->setFixedHeight(38);
    start_cancel_btn_->setEnabled(false);
    connect(start_cancel_btn_, &QPushButton::clicked, this,
            &TranscoderPage::OnStartOrCancelClicked);
    v->addWidget(start_cancel_btn_);

    progress_bar_ = new QProgressBar(container);
    progress_bar_->setRange(0, 100);
    progress_bar_->setTextVisible(false);
    v->addWidget(progress_bar_);

    status_label_ = new QLabel(QStringLiteral("\u5C1A\u672A\u5F00\u59CB"), container);
    status_label_->setStyleSheet(QStringLiteral("color: %1;").arg(ui_theme::kTextSecondary.name()));
    v->addWidget(status_label_);

    return container;
}

void TranscoderPage::OnBrowseSource() {
    QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("\u9009\u62E9\u8F93\u5165\u6587\u4EF6"), QString(),
        "Video Files (*.mp4 *.avi *.mkv *.mov *.flv *.wmv);;All Files (*)");
    if (path.isEmpty()) return;
    source_path_edit_->setText(path);

    QFileInfo info(path);
    SetOutputPath(info.dir().filePath(info.completeBaseName() + "_transcoded." +
                                      container_combo_->currentText()));
    start_cancel_btn_->setEnabled(true);
}

void TranscoderPage::OnContainerChanged(int /*index*/) {
    QString path = output_path_edit_->text();
    if (!path.isEmpty()) {
        path.chop(QFileInfo(path).suffix().size());
        path += container_combo_->currentText();
    }
    SetOutputPath(path);
}

void TranscoderPage::OnBrowseOutput() {
    const QStringList filters = {"MP4 (*.mp4)", "MKV (*.mkv)"};
    QString filter = filters.at(container_combo_->currentIndex());
    // Native save dialogs may append the filter suffix even to an explicit
    // extension. Keep the typed name and defer overwrite confirmation to Start.
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("\u9009\u62E9\u8F93\u51FA\u4F4D\u7F6E"), output_path_edit_->text(),
        filters.join(";;"), &filter,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontConfirmOverwrite);
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) {
        if (!path.endsWith('.')) path += '.';
        path += container_combo_->itemText(filters.indexOf(filter));
    }
    SetOutputPath(path);
}

void TranscoderPage::SetOutputPath(const QString& path) {
    if (!path.isEmpty()) {
        const int index = container_combo_->findText(QFileInfo(path).suffix().toLower());
        if (index < 0) {
            QMessageBox::warning(this, QStringLiteral("不支持的输出格式"),
                                 QStringLiteral("请选择 MP4 或 MKV 文件。"));
            return;
        }
        const QSignalBlocker blocker(container_combo_);
        container_combo_->setCurrentIndex(index);
    }
    output_path_edit_->setText(path);
    RefreshEncoderOptions();
}

bool TranscoderPage::ConfirmOutput(const QString& source, const QString& output) {
    const auto target = QFileInfo(output).filesystemFilePath();
    std::error_code error;
    const bool exists = std::filesystem::exists(target, error);
    if (source == output ||
        (exists &&
         std::filesystem::equivalent(QFileInfo(source).filesystemFilePath(), target, error))) {
        QMessageBox::warning(this, QStringLiteral("输出文件冲突"),
                             QStringLiteral("输入和输出不能是同一文件，请更换输出位置。"));
        return false;
    }
    if (error) {
        QMessageBox::warning(this, QStringLiteral("无法检查文件"),
                             QStringLiteral("无法确认输入和输出是否为同一文件，请检查文件权限。"));
        return false;
    }
    if (!exists) return true;
    return QMessageBox::question(this, QStringLiteral("替换已有文件"),
                                 QStringLiteral("目标文件已存在，是否替换？\n%1").arg(output),
                                 QMessageBox::Yes | QMessageBox::No,
                                 QMessageBox::No) == QMessageBox::Yes;
}

void TranscoderPage::OnQualityPresetChanged(int index) {
    if (index < 0 || index >= 3) return;
    crf_spin_->setValue(kQualityPresets[index].crf);
    resolved_video_preset_ = QString::fromLatin1(kQualityPresets[index].encoder_preset);
}

void TranscoderPage::OnRateControlModeChanged(int index) {
    bool is_bitrate = (index == 1);
    advanced_form_->setRowVisible(crf_spin_, !is_bitrate);
    advanced_form_->setRowVisible(bitrate_spin_, is_bitrate);
}

void TranscoderPage::OnAdvancedToggled() {
    bool now_visible = !advanced_body_->isVisible();
    advanced_body_->setVisible(now_visible);
    advanced_chevron_->SetCustomIcon(
        LoadSvgIcon(now_visible ? QStringLiteral(":/icons/chevron_down.svg")
                                : QStringLiteral(":/icons/chevron_right.svg"),
                    16));
    advanced_chevron_->SetIconKind(now_visible ? IconButton::IconKind::kChevronDown
                                               : IconButton::IconKind::kChevronRight);
}

mvp::TranscodeOptions TranscoderPage::BuildOptionsFromUi() const {
    mvp::TranscodeOptions options;

    options.video.codec_name = video_encoder_combo_->currentText().toStdString();
    options.video.preset = resolved_video_preset_.toStdString();
    if (rate_control_combo_->currentIndex() == 1) {
        options.video.rate_control = mvp::RateControlMode::kBitrate;
        options.video.bitrate_bps = static_cast<int64_t>(bitrate_spin_->value()) * 1000;
    } else {
        options.video.rate_control = mvp::RateControlMode::kCrf;
        options.video.crf = crf_spin_->value();
    }
    options.video.gop_size = gop_spin_->value();
    options.video.max_b_frames = max_b_frames_spin_->value();

    options.audio.codec_name = audio_encoder_combo_->currentText().toStdString();
    options.audio.bitrate_bps = static_cast<int64_t>(audio_bitrate_spin_->value()) * 1000;

    return options;
}

void TranscoderPage::RefreshEncoderOptions() {
    mvp::ContainerCodecCaps caps =
        mvp::ContainerProbe::Query(container_combo_->currentText().toStdString());

    // Repopulates a combo from the container's supported codecs, keeping the
    // current selection if it's still valid, otherwise falling back to the
    // container's default — a stale, no-longer-valid selection is never
    // silently kept.
    auto refresh_combo = [](QComboBox* combo, const std::vector<std::string>& codecs,
                            const std::string& default_codec) {
        QString previous = combo->currentText();
        const QSignalBlocker blocker(combo);
        combo->clear();
        for (const std::string& name : codecs) {
            combo->addItem(QString::fromStdString(name));
        }
        int keep_index = combo->findText(previous);
        if (keep_index >= 0) {
            combo->setCurrentIndex(keep_index);
        } else {
            int default_index = combo->findText(QString::fromStdString(default_codec));
            combo->setCurrentIndex(default_index >= 0 ? default_index : 0);
        }
    };

    refresh_combo(video_encoder_combo_, caps.video_codecs, caps.default_video_codec);
    refresh_combo(audio_encoder_combo_, caps.audio_codecs, caps.default_audio_codec);
}

void TranscoderPage::SetRunningState(bool running) {
    running_ = running;
    start_cancel_btn_->setText(running ? QStringLiteral("\u53D6\u6D88")
                                       : QStringLiteral("\u5F00\u59CB\u8F6C\u7801"));
    start_cancel_btn_->setEnabled(true);
    browse_source_btn_->setEnabled(!running);
    browse_output_btn_->setEnabled(!running);
    container_combo_->setEnabled(!running);
    video_encoder_combo_->setEnabled(!running);
    audio_encoder_combo_->setEnabled(!running);
    quality_preset_combo_->setEnabled(!running);
    advanced_body_->setEnabled(!running);
}

void TranscoderPage::OnStartOrCancelClicked() {
    if (running_) {
        start_cancel_btn_->setEnabled(false);
        transcoder_->Cancel();
        return;
    }

    const QString source = source_path_edit_->text();
    const QString output = output_path_edit_->text();
    if (!ConfirmOutput(source, output)) return;

    const quint64 run = ++run_id_;
    transcoder_ = std::make_unique<mvp::Transcoder>();
    transcoder_->SetInput(source.toStdString());
    transcoder_->SetOutput(output.toStdString(), BuildOptionsFromUi());
    transcoder_->SetProgressCallback([this, run](double pct) {
        QMetaObject::invokeMethod(
            this, [this, run, pct] { HandleProgress(run, pct); }, Qt::QueuedConnection);
    });
    transcoder_->SetCompletionCallback([this, run](mvp::TranscodeResult result) {
        QMetaObject::invokeMethod(
            this, [this, run, result] { HandleCompletion(run, result); }, Qt::QueuedConnection);
    });

    progress_bar_->setValue(0);
    status_label_->setText(QStringLiteral("\u8F6C\u7801\u4E2D..."));
    SetRunningState(true);
    // Failed Start and Cancel also post completion. Only that notification
    // restores the controls, even when the callback was synchronous.
    if (!transcoder_->Start()) {
        start_cancel_btn_->setEnabled(false);
        SPDLOG_ERROR("TranscoderPage: Transcoder::Start failed");
    }
}

void TranscoderPage::HandleProgress(quint64 run, double percent) {
    if (!running_ || run != run_id_) return;
    progress_bar_->setValue(qRound(percent));
}

void TranscoderPage::HandleCompletion(quint64 run, mvp::TranscodeResult result) {
    if (!running_ || run != run_id_) return;
    SetRunningState(false);
    switch (result) {
        case mvp::TranscodeResult::kSucceeded:
            progress_bar_->setValue(100);
            status_label_->setText(QStringLiteral("\u8F6C\u7801\u6210\u529F"));
            break;
        case mvp::TranscodeResult::kCancelled:
            status_label_->setText(QStringLiteral("\u5DF2\u53D6\u6D88"));
            break;
        case mvp::TranscodeResult::kFailed:
            status_label_->setText(
                QStringLiteral("\u8F6C\u7801\u5931\u8D25\uFF0C\u8BF7\u67E5\u770B\u65E5\u5FD7"));
            break;
    }
}
