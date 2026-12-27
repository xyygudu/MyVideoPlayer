#include "toggle_switch.h"

#include <QPainter>
#include <QVariantAnimation>

#include "app_theme.h"

namespace {

constexpr int kWidth = 36;
constexpr int kHeight = 20;
constexpr qreal kKnobMargin = 3.0;
constexpr int kSlideMs = 120;

QColor Blend(const QColor& from, const QColor& to, qreal t) {
    return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * t,
                            from.greenF() + (to.greenF() - from.greenF()) * t,
                            from.blueF() + (to.blueF() - from.blueF()) * t);
}

}  // namespace

ToggleSwitch::ToggleSwitch(QWidget* parent) : QCheckBox(parent), knob_(new QVariantAnimation(this)) {
    setFixedSize(kWidth, kHeight);
    setCursor(Qt::PointingHandCursor);
    knob_->setDuration(kSlideMs);
    knob_->setEasingCurve(QEasingCurve::OutCubic);
    knob_->setStartValue(0.0);
    knob_->setEndValue(0.0);
    connect(knob_, &QVariantAnimation::valueChanged, this, [this] { update(); });
}

void ToggleSwitch::checkStateSet() {
    QCheckBox::checkStateSet();
    MoveKnob();
}

void ToggleSwitch::nextCheckState() {
    QCheckBox::nextCheckState();
    MoveKnob();
}

void ToggleSwitch::MoveKnob() {
    const qreal target = isChecked() ? 1.0 : 0.0;
    const qreal current = knob_->currentValue().toReal();
    knob_->stop();
    knob_->setStartValue(isVisible() ? current : target);
    knob_->setEndValue(target);
    knob_->start();
}

bool ToggleSwitch::hitButton(const QPoint& pos) const { return rect().contains(pos); }

void ToggleSwitch::paintEvent(QPaintEvent* /*event*/) {
    const qreal position = knob_->currentValue().toReal();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(isEnabled() ? Blend(ui_theme::kSwitchOff, ui_theme::kAccent, position)
                                 : Blend(ui_theme::kBorder, ui_theme::kAccentDisabled, position));
    painter.drawRoundedRect(rect(), kHeight / 2.0, kHeight / 2.0);

    const qreal diameter = kHeight - 2 * kKnobMargin;
    const qreal travel = kWidth - 2 * kKnobMargin - diameter;
    painter.setBrush(Qt::white);
    painter.drawEllipse(QRectF(kKnobMargin + travel * position, kKnobMargin, diameter, diameter));

    if (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange)) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(ui_theme::kTextPrimary, 1));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), kHeight / 2.0, kHeight / 2.0);
    }
}
