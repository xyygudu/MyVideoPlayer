#include "thumbnail_button.h"

#include <QPainter>
#include <QPainterPath>

#include "app_theme.h"
#include "shared_ui.h"

namespace {

constexpr qreal kRadius = 6.0;
constexpr int kIconSize = 28;
constexpr int kPlaySize = 24;

// "0:07", "12:30" or "1:02:03".
QString ShortDuration(double seconds) {
    const int total = qMax(0, qRound(seconds));
    const QString tail = QStringLiteral("%1").arg(total % 60, 2, 10, QLatin1Char('0'));
    if (total < 3600) {
        return QStringLiteral("%1:%2").arg(total / 60).arg(tail);
    }
    return QStringLiteral("%1:%2:%3").arg(total / 3600).arg(total / 60 % 60, 2, 10, QLatin1Char('0')).arg(tail);
}

}  // namespace

ThumbnailButton::ThumbnailButton(const QSize& size, QWidget* parent) : QAbstractButton(parent) {
    setFixedSize(size);
    setCursor(Qt::PointingHandCursor);
}

void ThumbnailButton::SetPicture(const QImage& picture, double duration_seconds) {
    picture_ = {};
    if (!picture.isNull()) {
        const qreal ratio = devicePixelRatioF();
        picture_ = QPixmap::fromImage(
            picture.scaled(size() * ratio, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
        picture_.setDevicePixelRatio(ratio);
    }
    duration_seconds_ = duration_seconds;
    update();
}

void ThumbnailButton::enterEvent(QEnterEvent* event) {
    QAbstractButton::enterEvent(event);
    update();
}

void ThumbnailButton::leaveEvent(QEvent* event) {
    QAbstractButton::leaveEvent(event);
    update();
}

QRect ThumbnailButton::Centered(int side) const {
    return {(width() - side) / 2, (height() - side) / 2, side, side};
}

void ThumbnailButton::paintEvent(QPaintEvent* /*event*/) {
    static const QIcon film = shared_ui::LoadSvgIcon(QStringLiteral(":/icons/video_file.svg"), ui_theme::kSwitchOff);
    static const QIcon play = shared_ui::LoadSvgIcon(QStringLiteral(":/icons/play.svg"), Qt::white);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath shape;
    shape.addRoundedRect(rect(), kRadius, kRadius);
    painter.setClipPath(shape);
    painter.fillRect(rect(), ui_theme::kHoverTint);
    if (picture_.isNull()) {
        film.paint(&painter, Centered(kIconSize));
        return;
    }
    const QSizeF shown = picture_.deviceIndependentSize();
    painter.drawPixmap(QPointF((width() - shown.width()) / 2, (height() - shown.height()) / 2), picture_);
    if (underMouse()) {
        painter.fillRect(rect(), QColor(0, 0, 0, 90));
        play.paint(&painter, Centered(kPlaySize));
    }
    PaintDuration(painter);
}

void ThumbnailButton::PaintDuration(QPainter& painter) const {
    QFont font = painter.font();
    font.setPixelSize(11);
    painter.setFont(font);
    const QString text = ShortDuration(duration_seconds_);
    const int badge_width = QFontMetrics(font).horizontalAdvance(text) + 8;
    const QRect badge(width() - badge_width - 4, height() - 20, badge_width, 16);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 170));
    painter.drawRoundedRect(badge, 3, 3);
    painter.setPen(Qt::white);
    painter.drawText(badge, Qt::AlignCenter, text);
}
