#include "param_slider.h"

#include <algorithm>
#include <cmath>

#include <QMouseEvent>
#include <QPainter>
#include <QStyle>

#include "app_theme.h"

namespace {

// The handle size matches shared_ui::FormStyleSheet(), which places it for the mouse.
constexpr int kHandleSize = 14;
constexpr int kGrooveHeight = 4;
constexpr int kHeight = 16;

}  // namespace

ParamSlider::ParamSlider(int maximum, int neutral, QWidget* parent)
    : QSlider(Qt::Horizontal, parent), neutral_(neutral) {
    setRange(0, maximum);
    setFixedHeight(kHeight);
}

qreal ParamSlider::HandleCenter(int value) const {
    return kHandleSize / 2.0 + QStyle::sliderPositionFromValue(minimum(), maximum(), value, width() - kHandleSize);
}

void ParamSlider::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    const qreal top = (height() - kGrooveHeight) / 2.0;
    const qreal radius = kGrooveHeight / 2.0;
    painter.setBrush(ui_theme::kBorder);
    painter.drawRoundedRect(QRectF(0, top, width(), kGrooveHeight), radius, radius);

    const qreal handle = HandleCenter(sliderPosition());
    const qreal neutral = HandleCenter(neutral_);
    painter.setBrush(isEnabled() ? ui_theme::kAccent : ui_theme::kSwitchOff);
    painter.drawRect(QRectF(std::min(handle, neutral), top, std::abs(handle - neutral), kGrooveHeight));
    painter.drawEllipse(QPointF(handle, height() / 2.0), kHandleSize / 2.0, kHandleSize / 2.0);
}

void ParamSlider::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        setValue(neutral_);
        event->accept();
    }
}
