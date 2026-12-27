#include "camera_section.h"

#include <algorithm>

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <spdlog/spdlog.h>

#include "app_theme.h"
#include "card.h"
#include "form_layout.h"
#include "mvp/camera_preview.h"
#include "setting_row.h"
#include "toggle_switch.h"

namespace {

constexpr int kPreviewWidth = 240;
constexpr int kPreviewHeight = 135;
// Items of size_combo_ (小 / 中 / 大) and corner_combo_, in order.
constexpr double kWidthRatios[] = {0.18, 0.25, 0.33};
constexpr mvp::OverlayCorner kCorners[] = {mvp::OverlayCorner::kBottomRight, mvp::OverlayCorner::kBottomLeft,
                                           mvp::OverlayCorner::kTopRight, mvp::OverlayCorner::kTopLeft};

}  // namespace

CameraSection::CameraSection(QWidget* parent) : QWidget(parent), preview_(std::make_unique<mvp::CameraPreview>()) {
    auto* card = new Card(this);
    enabled_box_ = new ToggleSwitch(card);
    enabled_row_ = new SettingRow(QStringLiteral("叠加摄像头画面"), QString(), enabled_box_, card);
    card->AddRow(enabled_row_);
    details_ = BuildDetails();
    card->AddRow(details_);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(card);
    connect(enabled_box_, &QCheckBox::toggled, this, &CameraSection::UpdatePreview);
    connect(device_combo_, &QComboBox::currentIndexChanged, this, &CameraSection::UpdatePreview);
    RefreshDevices();
}

CameraSection::~CameraSection() {
    preview_.reset();  // Joins the threads that post to this object
}

QWidget* CameraSection::BuildDetails() {
    auto* details = new QWidget(this);
    auto* row = new QHBoxLayout(details);
    row->setContentsMargins(ui_theme::kCardPadding, ui_theme::kCardPadding, ui_theme::kCardPadding,
                            ui_theme::kCardPadding);
    row->setSpacing(ui_theme::kCardPadding);
    row->addWidget(BuildControls(), 1, Qt::AlignVCenter);
    preview_label_ = new QLabel(details);
    preview_label_->setFixedSize(kPreviewWidth, kPreviewHeight);
    preview_label_->setAlignment(Qt::AlignCenter);
    preview_label_->setStyleSheet(QStringLiteral("background: #1F2329; color: #9AA0AA; border-radius: 6px;"));
    row->addWidget(preview_label_);
    return details;
}

QWidget* CameraSection::BuildControls() {
    auto* controls = new QWidget(this);
    device_combo_ = new QComboBox(controls);
    corner_combo_ = new QComboBox(controls);
    corner_combo_->addItems({QStringLiteral("右下角"), QStringLiteral("左下角"), QStringLiteral("右上角"),
                             QStringLiteral("左上角")});
    size_combo_ = new QComboBox(controls);
    size_combo_->addItems({QStringLiteral("小"), QStringLiteral("中"), QStringLiteral("大")});
    size_combo_->setCurrentIndex(1);
    mirror_box_ = new ToggleSwitch(controls);
    mirror_box_->setAccessibleName(QStringLiteral("镜像画面"));
    mirror_box_->setChecked(true);

    auto* grid = new form_layout::FormGrid(controls);
    grid->AddRow(new QLabel(QStringLiteral("摄像头："), controls), device_combo_);
    grid->AddHalves(new QLabel(QStringLiteral("位置："), controls), corner_combo_,
                    new QLabel(QStringLiteral("大小："), controls), size_combo_);
    grid->AddRow(new QLabel(QStringLiteral("镜像画面："), controls), mirror_box_);
    return controls;
}

mvp::CameraOverlayOptions CameraSection::Options() const {
    mvp::CameraOverlayOptions options;
    options.enabled = enabled_box_->isChecked() && device_combo_->count() > 0;
    options.device_id = device_combo_->currentData().toString().toStdString();
    options.corner = kCorners[std::clamp(corner_combo_->currentIndex(), 0, 3)];
    options.width_ratio = kWidthRatios[std::clamp(size_combo_->currentIndex(), 0, 2)];
    options.mirror = mirror_box_->isChecked();
    return options;
}

void CameraSection::SetPreviewAllowed(bool allowed) {
    preview_allowed_ = allowed;
    UpdatePreview();
}

void CameraSection::ReleaseCamera() {
    SetPreviewAllowed(false);
    preview_->Stop([this, session = preview_session_] {
        const auto released = [this, session] {
            if (session == preview_session_) {  // Else the preview has begun again
                emit CameraReleased();
            }
        };
        QMetaObject::invokeMethod(this, released, Qt::QueuedConnection);
    });
}

void CameraSection::RefreshDevices() {
    const QString selected = device_combo_->currentData().toString();
    {
        const QSignalBlocker blocker(device_combo_);
        device_combo_->clear();
        for (const mvp::CameraInfo& camera : mvp::CaptureDevices::Cameras()) {
            device_combo_->addItem(QString::fromStdString(camera.name), QString::fromStdString(camera.id));
        }
        const int index = device_combo_->findData(selected);
        device_combo_->setCurrentIndex(index >= 0 ? index : 0);
    }
    const bool has_cameras = device_combo_->count() > 0;
    enabled_box_->setEnabled(has_cameras);
    enabled_row_->SetNote(has_cameras ? QStringLiteral("在录像的一角显示摄像头画面。") : QStringLiteral("未找到摄像头。"));
    UpdatePreview();
}

void CameraSection::UpdatePreview() {
    const bool on = enabled_box_->isChecked() && device_combo_->count() > 0;
    details_->setVisible(on);
    if (!on || !preview_allowed_) {
        StopPreview();
        preview_label_->setText(QStringLiteral("预览已暂停"));
        return;
    }
    const std::string id = device_combo_->currentData().toString().toStdString();
    if (previewing_id_ != id) {
        StartPreview(id);
    }
}

void CameraSection::StartPreview(const std::string& id) {
    previewing_id_ = id;
    const int session = ++preview_session_;
    preview_label_->setText(QStringLiteral("\u6B63\u5728\u6253\u5F00\u6444\u50CF\u5934\u2026"));  // 正在打开摄像头…
    const auto on_frame = [this, session](const mvp::CapturedFrame& frame) {
        if (frame_pending_.exchange(true)) {
            return;  // The GUI has not shown the previous frame yet
        }
        const QImage image(frame.rgba.data(), frame.width, frame.height, frame.width * 4, QImage::Format_RGBA8888);
        QMetaObject::invokeMethod(
            this, [this, session, copy = image.copy()] { ShowFrame(session, copy); }, Qt::QueuedConnection);
    };
    const auto on_failed = [this, session] {
        QMetaObject::invokeMethod(this, [this, session] { ShowOpenFailure(session); }, Qt::QueuedConnection);
    };
    preview_->Start(id, kPreviewWidth * 2, on_frame, on_failed);
}

void CameraSection::StopPreview() {
    if (!previewing_id_) {
        return;
    }
    preview_->Stop();
    previewing_id_.reset();
    ++preview_session_;
}

void CameraSection::ShowOpenFailure(int session) {
    if (session == preview_session_) {
        StopPreview();  // The next UpdatePreview() tries again
        preview_label_->setText(QStringLiteral("\u65E0\u6CD5\u6253\u5F00\u6444\u50CF\u5934"));  // 无法打开摄像头
    }
}

void CameraSection::ShowFrame(int session, const QImage& image) {
    frame_pending_ = false;
    if (session != preview_session_) {
        return;  // Stopped while the frame was queued
    }
    const qreal dpr = devicePixelRatioF();
    QPixmap pixmap = QPixmap::fromImage(mirror_box_->isChecked() ? image.mirrored(true, false) : image)
                         .scaled(preview_label_->size() * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    pixmap.setDevicePixelRatio(dpr);
    preview_label_->setPixmap(pixmap);
}

void CameraSection::LoadSettings(const QSettings& settings) {
    const int device = device_combo_->findData(settings.value("recorder/camera/device").toString());
    if (device >= 0) {
        device_combo_->setCurrentIndex(device);
    }
    corner_combo_->setCurrentIndex(std::clamp(settings.value("recorder/camera/corner", 0).toInt(), 0, 3));
    size_combo_->setCurrentIndex(std::clamp(settings.value("recorder/camera/size", 1).toInt(), 0, 2));
    mirror_box_->setChecked(settings.value("recorder/camera/mirror", true).toBool());
    enabled_box_->setChecked(settings.value("recorder/camera/enabled", false).toBool());
}

void CameraSection::SaveSettings(QSettings& settings) const {
    settings.setValue("recorder/camera/enabled", enabled_box_->isChecked());
    settings.setValue("recorder/camera/device", device_combo_->currentData().toString());
    settings.setValue("recorder/camera/corner", corner_combo_->currentIndex());
    settings.setValue("recorder/camera/size", size_combo_->currentIndex());
    settings.setValue("recorder/camera/mirror", mirror_box_->isChecked());
}
