#include "seek_slider.h"

#include <QMouseEvent>
#include <QStyle>

SeekSlider::SeekSlider(QWidget* parent) : QSlider(Qt::Horizontal, parent) { setMouseTracking(true); }

int SeekSlider::ValueAt(int x) const { return QStyle::sliderValueFromPosition(minimum(), maximum(), x, width()); }

void SeekSlider::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        event->ignore();
        return;
    }
    emit HoverEnded();
    setSliderDown(true);
    setSliderPosition(ValueAt(event->pos().x()));
}

void SeekSlider::mouseMoveEvent(QMouseEvent* event) {
    const int value = ValueAt(event->pos().x());
    if (isSliderDown()) {
        setSliderPosition(value);
    } else {
        emit Hovered(value, event->pos().x());
    }
}

void SeekSlider::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !isSliderDown()) {
        event->ignore();
        return;
    }
    setSliderPosition(ValueAt(event->pos().x()));
    setSliderDown(false);
}

void SeekSlider::leaveEvent(QEvent* event) {
    QSlider::leaveEvent(event);
    emit HoverEnded();
}
