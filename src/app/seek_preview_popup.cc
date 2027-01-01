#include "seek_preview_popup.h"

#include <QPainter>
#include <algorithm>

#include "shared_ui.h"

namespace {

constexpr QSize kMaxPictureSize{200, 150};
constexpr int kPadding = 4;
constexpr int kTimeHeight = 20;
constexpr int kTimeWidth = 72;
constexpr int kGap = 8;  // Between the popup and the progress bar
constexpr qreal kRadius = 6.0;
const QColor kBackground{31, 35, 41, 235};

}  // namespace

SeekPreviewPopup::SeekPreviewPopup(QWidget* parent) : QWidget(parent, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowTransparentForInput) {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
}

void SeekPreviewPopup::ShowAbove(const QPoint& anchor, const QRect& bounds, double seconds) {
    if (!isVisible()) {
        picture_ = {};  // From wherever the mouse was last time
    }
    anchor_ = anchor;
    bounds_ = bounds;
    time_ = shared_ui::FormatDuration(seconds);
    UpdateGeometry();
    show();
}

void SeekPreviewPopup::SetPicture(const QImage& picture) {
    picture_ = {};
    if (!picture.isNull()) {
        const qreal ratio = devicePixelRatioF();
        picture_ = QPixmap::fromImage(picture.scaled(kMaxPictureSize * ratio, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        picture_.setDevicePixelRatio(ratio);
    }
    UpdateGeometry();
}

void SeekPreviewPopup::UpdateGeometry() {
    const QSize picture = picture_.deviceIndependentSize().toSize();
    const QSize size(std::max(picture.width(), kTimeWidth) + 2 * kPadding, (picture.isEmpty() ? 0 : picture.height() + kPadding) + kTimeHeight);
    const int rightmost = std::max(bounds_.left(), bounds_.right() + 1 - size.width());
    const int x = std::clamp(anchor_.x() - size.width() / 2, bounds_.left(), rightmost);
    setGeometry(QRect(QPoint(x, anchor_.y() - kGap - size.height()), size));
    update();
}

void SeekPreviewPopup::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(kBackground);
    painter.drawRoundedRect(rect(), kRadius, kRadius);
    if (!picture_.isNull()) {
        const qreal left = (width() - picture_.deviceIndependentSize().width()) / 2;
        painter.drawPixmap(QPointF(left, kPadding), picture_);
    }
    QFont font = painter.font();
    font.setPixelSize(12);
    painter.setFont(font);
    painter.setPen(Qt::white);
    painter.drawText(QRect(0, height() - kTimeHeight, width(), kTimeHeight), Qt::AlignCenter, time_);
}
