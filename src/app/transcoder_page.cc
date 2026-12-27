#include "transcoder_page.h"

#include <filesystem>

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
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

#include "app_theme.h"
#include "card.h"
#include "form_layout.h"
#include "icon_button.h"
#include "mvp/container_probe.h"
#include "setting_row.h"
#include "shared_ui.h"
#include "source_drop_zone.h"
#include "status_card.h"

namespace {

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

QSpinBox* MakeSpinBox(int minimum, int maximum, int value, const QString& suffix, QWidget* parent) {
    auto* spin = new QSpinBox(parent);
    spin->setRange(minimum, maximum);
    spin->setValue(value);
    spin->setSuffix(suffix);
    return spin;
}

}  // namespace

TranscoderPage::TranscoderPage(QWidget* parent) : QWidget(parent) { SetupUi(); }

TranscoderPage::~TranscoderPage() = default;

void TranscoderPage::SetupUi() {
    auto* column = new QWidget(this);
    auto* layout = new QVBoxLayout(column);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(ui_theme::kFormSectionSpacing);
    layout->addWidget(BuildSourceSection());
    layout->addWidget(BuildOutputSection());
    layout->addWidget(BuildStatusCard());
    layout->addStretch(1);
    form_layout::SetUpPage(this, column);
    RefreshEncoderOptions();
}

QWidget* TranscoderPage::BuildSourceSection() {
    QVBoxLayout* body = nullptr;
    QWidget* section = form_layout::MakeSection(QStringLiteral("输入"), this, &body);
    source_zone_ = new SourceDropZone(section);
    browse_source_btn_ = source_zone_->browse_button();
    connect(source_zone_, &SourceDropZone::BrowseRequested, this, &TranscoderPage::OnBrowseSource);
    connect(source_zone_, &SourceDropZone::FileDropped, this, &TranscoderPage::SetSource);
    body->addWidget(source_zone_);
    return section;
}

QWidget* TranscoderPage::BuildOutputSection() {
    QVBoxLayout* body = nullptr;
    QWidget* section = form_layout::MakeSection(QStringLiteral("输出"), this, &body);
    auto* card = new Card(section);

    container_combo_ = new QComboBox(card);
    container_combo_->addItems({"mp4", "mkv"});
    connect(container_combo_, &QComboBox::currentIndexChanged, this, &TranscoderPage::OnContainerChanged);
    quality_preset_combo_ = new QComboBox(card);
    quality_preset_combo_->addItems({QStringLiteral("高质量"), QStringLiteral("均衡"), QStringLiteral("快速")});
    quality_preset_combo_->setCurrentIndex(1);  // 均衡 — matches EncodeParams defaults
    connect(quality_preset_combo_, &QComboBox::currentIndexChanged, this, &TranscoderPage::OnQualityPresetChanged);
    video_encoder_combo_ = new QComboBox(card);
    audio_encoder_combo_ = new QComboBox(card);

    form_layout::FormGrid* grid = form_layout::AddForm(card);
    grid->AddRow(new QLabel(QStringLiteral("保存为："), card), BuildOutputPathRow(card));
    grid->AddHalves(new QLabel(QStringLiteral("容器格式："), card), container_combo_,
                    new QLabel(QStringLiteral("画质预设："), card), quality_preset_combo_);
    grid->AddHalves(new QLabel(QStringLiteral("视频编码器："), card), video_encoder_combo_,
                    new QLabel(QStringLiteral("音频编码器："), card), audio_encoder_combo_);

    card->AddRow(BuildAdvancedHeader(card));
    advanced_body_ = BuildAdvancedForm(card);
    advanced_body_->setVisible(false);
    card->AddRow(advanced_body_);
    body->addWidget(card);
    return section;
}

QWidget* TranscoderPage::BuildOutputPathRow(QWidget* parent) {
    auto* row = new QWidget(parent);
    output_path_edit_ = new QLineEdit(row);
    output_path_edit_->setReadOnly(true);
    output_path_edit_->setPlaceholderText(QStringLiteral("选择视频后自动填写，也可以自己选择位置"));
    browse_output_btn_ = new IconButton(QStringLiteral(":/icons/folder.svg"), ui_theme::kIconSize, row);
    browse_output_btn_->setFixedSize(32, 32);
    browse_output_btn_->setToolTip(QStringLiteral("选择输出位置"));
    connect(browse_output_btn_, &QAbstractButton::clicked, this, &TranscoderPage::OnBrowseOutput);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    layout->addWidget(output_path_edit_, 1);
    layout->addWidget(browse_output_btn_);
    return row;
}

QWidget* TranscoderPage::BuildAdvancedHeader(QWidget* parent) {
    advanced_chevron_ = new IconButton(QStringLiteral(":/icons/chevron_right.svg"), ui_theme::kIconSize, parent);
    advanced_chevron_->setFixedSize(24, 24);
    connect(advanced_chevron_, &QAbstractButton::clicked, this, &TranscoderPage::OnAdvancedToggled);
    auto* header = new SettingRow(QStringLiteral("高级设置"), QStringLiteral("码率控制、GOP、B 帧与音频码率"),
                                  advanced_chevron_, parent);
    header->SetClickTarget(advanced_chevron_);
    header->setCursor(Qt::PointingHandCursor);
    return header;
}

QWidget* TranscoderPage::BuildAdvancedForm(QWidget* parent) {
    auto* body = new QWidget(parent);
    rate_control_combo_ = new QComboBox(body);
    rate_control_combo_->addItems({QStringLiteral("CRF\uFF08\u6052\u5B9A\u8D28\u91CF\uFF09"),
                                   QStringLiteral("\u76EE\u6807\u7801\u7387")});
    connect(rate_control_combo_, &QComboBox::currentIndexChanged, this,
            &TranscoderPage::OnRateControlModeChanged);

    crf_spin_ = MakeSpinBox(0, 51, 23, QString(), body);
    bitrate_spin_ = MakeSpinBox(100, 100000, 2000, QStringLiteral(" kbps"), body);
    gop_spin_ = MakeSpinBox(1, 1000, 250, QString(), body);
    max_b_frames_spin_ = MakeSpinBox(0, 16, 2, QString(), body);
    audio_bitrate_spin_ = MakeSpinBox(32, 512, 128, QStringLiteral(" kbps"), body);

    // The CRF and the target bitrate take turns in one field.
    rate_value_label_ = new QLabel(body);
    auto* rate_value = new QWidget(body);
    auto* rate_value_layout = new QHBoxLayout(rate_value);
    rate_value_layout->setContentsMargins(0, 0, 0, 0);
    rate_value_layout->addWidget(crf_spin_);
    rate_value_layout->addWidget(bitrate_spin_);
    OnRateControlModeChanged(rate_control_combo_->currentIndex());

    auto* grid = new form_layout::FormGrid(body);
    grid->setContentsMargins(ui_theme::kCardPadding, 14, ui_theme::kCardPadding, 14);
    grid->AddHalves(new QLabel(QStringLiteral("\u7801\u7387\u63A7\u5236\uFF1A"), body), rate_control_combo_,  // 码率控制：
                    rate_value_label_, rate_value);
    grid->AddHalves(new QLabel(QStringLiteral("GOP \u5927\u5C0F\uFF1A"), body), gop_spin_,  // GOP 大小：
                    new QLabel(QStringLiteral("\u6700\u5927 B \u5E27\u6570\uFF1A"), body), max_b_frames_spin_);
    grid->AddHalves(new QLabel(QStringLiteral("\u97F3\u9891\u7801\u7387\uFF1A"), body), audio_bitrate_spin_);  // 音频码率：
    return body;
}

QWidget* TranscoderPage::BuildStatusCard() {
    status_card_ = new StatusCard(this);
    status_label_ = status_card_->headline_label();
    reveal_btn_ = new QPushButton(QStringLiteral("在文件夹中显示"), status_card_);
    reveal_btn_->setObjectName(QStringLiteral("SecondaryButton"));
    reveal_btn_->setFixedHeight(40);
    reveal_btn_->hide();
    connect(reveal_btn_, &QPushButton::clicked, this, [this] { shared_ui::RevealInFolder(finished_path_); });
    start_cancel_btn_ = new QPushButton(QStringLiteral("开始转码"), status_card_);
    start_cancel_btn_->setObjectName(QStringLiteral("PrimaryButton"));
    start_cancel_btn_->setFixedSize(136, 40);
    start_cancel_btn_->setEnabled(false);
    connect(start_cancel_btn_, &QPushButton::clicked, this, &TranscoderPage::OnStartOrCancelClicked);
    status_card_->AddButton(reveal_btn_);
    status_card_->AddButton(start_cancel_btn_);
    status_card_->SetStatus(ui_theme::kSwitchOff, QStringLiteral("尚未开始"), QStringLiteral("先选择要转码的视频"));

    progress_row_ = new QWidget(status_card_);
    progress_bar_ = new QProgressBar(progress_row_);
    progress_bar_->setRange(0, 100);
    progress_bar_->setTextVisible(false);
    auto* layout = new QVBoxLayout(progress_row_);
    layout->setContentsMargins(ui_theme::kCardPadding, 14, ui_theme::kCardPadding, 14);
    layout->addWidget(progress_bar_);
    progress_row_->hide();
    status_card_->AddRow(progress_row_);
    return status_card_;
}

void TranscoderPage::OnBrowseSource() {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择输入文件"), QString(),
        "Video Files (*.mp4 *.avi *.mkv *.mov *.flv *.wmv);;All Files (*)");
    if (!path.isEmpty()) SetSource(path);
}

void TranscoderPage::SetSource(const QString& path) {
    source_zone_->SetFile(path);
    const QFileInfo info(path);
    SetOutputPath(info.dir().filePath(info.completeBaseName() + "_transcoded." + container_combo_->currentText()));
    start_cancel_btn_->setEnabled(true);
    progress_row_->hide();
    reveal_btn_->hide();
    status_card_->SetStatus(ui_theme::kSuccess, QStringLiteral("准备就绪"));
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
    crf_spin_->setVisible(!is_bitrate);
    bitrate_spin_->setVisible(is_bitrate);
    // 目标码率：
    rate_value_label_->setText(is_bitrate ? QStringLiteral("\u76EE\u6807\u7801\u7387\uFF1A")
                                          : QStringLiteral("CRF\uFF1A"));
}

void TranscoderPage::OnAdvancedToggled() {
    bool now_visible = !advanced_body_->isVisible();
    advanced_body_->setVisible(now_visible);
    advanced_chevron_->SetIcon(now_visible ? QStringLiteral(":/icons/chevron_down.svg")
                                           : QStringLiteral(":/icons/chevron_right.svg"));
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
    source_zone_->SetLocked(running);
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

    const QString source = source_zone_->path();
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

    finished_path_ = output;
    progress_bar_->setValue(0);
    progress_row_->show();
    reveal_btn_->hide();
    status_card_->SetStatus(ui_theme::kAccent, QStringLiteral("转码中..."), QStringLiteral("0%"));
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
    status_card_->SetStatus(ui_theme::kAccent, QStringLiteral("转码中..."),
                            QStringLiteral("%1%").arg(progress_bar_->value()));
}

void TranscoderPage::HandleCompletion(quint64 run, mvp::TranscodeResult result) {
    if (!running_ || run != run_id_) return;
    SetRunningState(false);
    switch (result) {
        case mvp::TranscodeResult::kSucceeded:
            progress_bar_->setValue(100);
            reveal_btn_->show();
            status_card_->SetStatus(ui_theme::kSuccess, QStringLiteral("转码成功"),
                                    QDir::toNativeSeparators(finished_path_));
            break;
        case mvp::TranscodeResult::kCancelled:
            status_card_->SetStatus(ui_theme::kSwitchOff, QStringLiteral("已取消"));
            break;
        case mvp::TranscodeResult::kFailed:
            status_card_->SetStatus(ui_theme::kDanger, QStringLiteral("转码失败"), QStringLiteral("请查看日志"));
            break;
    }
}
