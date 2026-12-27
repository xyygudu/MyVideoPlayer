#include "countdown_overlay.h"

#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QScreen>
#include <QTimer>

#include "shared_ui.h"

namespace {

// Logical px: a disc with the number, a line of text below it.
constexpr int kDisc = 160;
constexpr int kWidth = 560;
constexpr int kNoticeGap = 12;
constexpr int kNoticeHeight = 36;
constexpr int kNoticePadding = 16;
constexpr int kNoticeFont = 15;
const QColor kBackground{0, 0, 0, 160};

}  // namespace

CountdownOverlay::CountdownOverlay()
    : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
                           Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus) {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_QuitOnClose, false);
    setFixedSize(kWidth, kDisc + kNoticeGap + kNoticeHeight);
    timer_ = new QTimer(this);
    timer_->setInterval(1000);
    connect(timer_, &QTimer::timeout, this, &CountdownOverlay::Tick);
}

void CountdownOverlay::Start(QScreen* screen, int seconds) {
    remaining_ = seconds;
    Appear(screen);
    timer_->start();
}

void CountdownOverlay::ShowWaiting(QScreen* screen) {
    timer_->stop();
    remaining_ = 0;
    Appear(screen);
}

void CountdownOverlay::Appear(QScreen* screen) {
    if (screen) {
        move(screen->geometry().center() - QPoint(kWidth / 2, kDisc / 2));
    }
    show();
    shared_ui::ExcludeFromCapture(this);
    update();
}

void CountdownOverlay::SetNotice(const QString& text) {
    notice_ = text;
    update();
}

void CountdownOverlay::Cancel() {
    timer_->stop();
    notice_.clear();
    hide();
}

void CountdownOverlay::Tick() {
    if (--remaining_ > 0) {
        update();
        return;
    }
    timer_->stop();
    hide();
    emit Finished();
}

void CountdownOverlay::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(kBackground);
    const QRect disc((kWidth - kDisc) / 2, 0, kDisc, kDisc);
    painter.drawEllipse(disc);
    if (!notice_.isEmpty()) {
        PaintNotice(&painter);
    }
    QFont font = painter.font();
    font.setPixelSize(kDisc / 2);
    font.setBold(true);
    painter.setFont(font);
    painter.setPen(Qt::white);
    painter.drawText(disc, Qt::AlignCenter, remaining_ > 0 ? QString::number(remaining_) : QStringLiteral("\u2026"));
}

void CountdownOverlay::PaintNotice(QPainter* painter) const {
    painter->save();
    QFont font = painter->font();
    font.setPixelSize(kNoticeFont);
    painter->setFont(font);
    const QFontMetrics metrics(font);
    const QString text = metrics.elidedText(notice_, Qt::ElideRight, kWidth - 2 * kNoticePadding);
    const int width = metrics.horizontalAdvance(text) + 2 * kNoticePadding;
    const QRect line((kWidth - width) / 2, kDisc + kNoticeGap, width, kNoticeHeight);
    painter->drawRoundedRect(line, kNoticeHeight / 2.0, kNoticeHeight / 2.0);
    painter->setPen(Qt::white);
    painter->drawText(line, Qt::AlignCenter, text);
    painter->restore();
}
