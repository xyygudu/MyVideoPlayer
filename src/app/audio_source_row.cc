#include "audio_source_row.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>

#include "app_theme.h"
#include "form_layout.h"
#include "level_meter.h"
#include "toggle_switch.h"

namespace {

constexpr int kMaxVolumePercent = 200;

}  // namespace

AudioSourceRow::AudioSourceRow(mvp::AudioDeviceKind kind, const QString& title, bool enabled_by_default,
                               QWidget* parent)
    : QWidget(parent), kind_(kind) {
    auto* device_row = new QWidget(this);
    device_combo_ = new QComboBox(device_row);
    device_combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    enabled_box_ = new ToggleSwitch(device_row);
    enabled_box_->setAccessibleName(title);
    enabled_box_->setChecked(enabled_by_default);
    auto* device_layout = new QHBoxLayout(device_row);
    device_layout->setContentsMargins(0, 0, 0, 0);
    device_layout->setSpacing(ui_theme::kCardPadding);
    device_layout->addWidget(device_combo_, 1);
    device_layout->addWidget(enabled_box_);

    level_row_ = new QWidget(this);
    volume_slider_ = new QSlider(Qt::Horizontal, level_row_);
    volume_slider_->setRange(0, kMaxVolumePercent);
    volume_slider_->setValue(100);
    volume_slider_->setFixedWidth(140);
    volume_label_ = new QLabel(level_row_);
    volume_label_->setFixedWidth(40);
    meter_ = new LevelMeter(level_row_);
    auto* level_layout = new QHBoxLayout(level_row_);
    level_layout->setContentsMargins(0, 0, 0, 0);
    level_layout->setSpacing(ui_theme::kFormColumnSpacing);
    level_layout->addWidget(volume_slider_);
    level_layout->addWidget(volume_label_);
    level_layout->addWidget(meter_, 1);

    auto* name = new QLabel(title, this);
    name->setObjectName(QStringLiteral("RowTitle"));
    auto* grid = new form_layout::FormGrid(this);
    grid->setContentsMargins(ui_theme::kCardPadding, 12, ui_theme::kCardPadding, 12);
    grid->setVerticalSpacing(6);  // The volume belongs to the device above it.
    grid->AddRow(name, device_row);
    grid->AddRow(nullptr, level_row_);
    connect(enabled_box_, &QCheckBox::toggled, this, &AudioSourceRow::UpdateEnabled);
    connect(volume_slider_, &QSlider::valueChanged, this, [this](int percent) {
        ShowVolume(percent);
        emit VolumeChanged(percent / 100.0f);
    });
    ShowVolume(volume_slider_->value());
    RefreshDevices();
    UpdateEnabled();
}

mvp::AudioCaptureOptions AudioSourceRow::Options() const {
    mvp::AudioCaptureOptions options;
    options.enabled = enabled_box_->isChecked() && device_combo_->count() > 0;
    options.device_id = device_combo_->currentData().toString().toStdString();
    options.volume = volume_slider_->value() / 100.0f;
    return options;
}

void AudioSourceRow::SetLevel(float peak) { meter_->SetPeak(peak); }

void AudioSourceRow::ResetLevel() { meter_->Reset(); }

void AudioSourceRow::RefreshDevices() {
    const QString selected = device_combo_->currentData().toString();
    const QSignalBlocker blocker(device_combo_);
    device_combo_->clear();
    const std::vector<mvp::AudioDeviceInfo> devices = mvp::CaptureDevices::AudioDevices(kind_);
    for (const mvp::AudioDeviceInfo& device : devices) {
        if (device.is_default) {
            // 系统默认（…）: follows Windows when the default device changes.
            device_combo_->insertItem(0, QStringLiteral("\u7CFB\u7EDF\u9ED8\u8BA4\uFF08%1\uFF09")
                                             .arg(QString::fromStdString(device.name)),
                                      QString());
        }
        device_combo_->addItem(QString::fromStdString(device.name), QString::fromStdString(device.id));
    }
    const int index = device_combo_->findData(selected);
    device_combo_->setCurrentIndex(index >= 0 ? index : 0);
    UpdateEnabled();
}

void AudioSourceRow::LoadSettings(const QSettings& settings, const QString& prefix) {
    enabled_box_->setChecked(settings.value(prefix + "enabled", enabled_box_->isChecked()).toBool());
    const int index = device_combo_->findData(settings.value(prefix + "device", QString()).toString());
    device_combo_->setCurrentIndex(index >= 0 ? index : 0);
    volume_slider_->setValue(settings.value(prefix + "volume", 100).toInt());
}

void AudioSourceRow::SaveSettings(QSettings& settings, const QString& prefix) const {
    settings.setValue(prefix + "enabled", enabled_box_->isChecked());
    settings.setValue(prefix + "device", device_combo_->currentData().toString());
    settings.setValue(prefix + "volume", volume_slider_->value());
}

void AudioSourceRow::SetLocked(bool locked) {
    locked_ = locked;
    UpdateEnabled();
}

void AudioSourceRow::UpdateEnabled() {
    const bool has_devices = device_combo_->count() > 0;
    enabled_box_->setEnabled(has_devices && !locked_);
    const bool on = has_devices && enabled_box_->isChecked();
    device_combo_->setEnabled(on && !locked_);
    level_row_->setVisible(on);
    if (!has_devices) {
        // 未找到设备
        enabled_box_->setToolTip(QStringLiteral("\u672A\u627E\u5230\u8BBE\u5907"));
    }
}

void AudioSourceRow::ShowVolume(int percent) { volume_label_->setText(QStringLiteral("%1%").arg(percent)); }
