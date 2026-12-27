#include "recording_row.h"

#include <QDateTime>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QVBoxLayout>

#include "app_theme.h"
#include "elided_label.h"
#include "icon_button.h"
#include "media_preview_loader.h"
#include "shared_ui.h"
#include "thumbnail_button.h"

namespace {

constexpr QSize kThumbnailSize{96, 54};

QString FriendlyTime(const QDateTime& time) {
    const QDate today = QDate::currentDate();
    const QString clock = time.toString(QStringLiteral("HH:mm"));
    if (time.date() == today) {
        return QStringLiteral("今天 ") + clock;
    }
    if (time.date() == today.addDays(-1)) {
        return QStringLiteral("昨天 ") + clock;
    }
    const bool this_year = time.date().year() == today.year();
    return time.toString(this_year ? QStringLiteral("M月d日 ") : QStringLiteral("yyyy年M月d日 ")) + clock;
}

IconButton* MakeAction(const QString& icon, const QString& name, QWidget* parent) {
    auto* button = new IconButton(icon, ui_theme::kIconSize, parent);
    button->setFixedSize(32, 32);
    button->setToolTip(name);
    button->setAccessibleName(name);
    return button;
}

}  // namespace

RecordingRow::RecordingRow(const QFileInfo& file, QWidget* parent)
    : QWidget(parent),
      thumbnail_(new ThumbnailButton(kThumbnailSize, this)),
      details_label_(new ElidedLabel(this)),
      details_(FriendlyTime(file.lastModified()) + QStringLiteral("  ·  ") + shared_ui::FormatBytes(file.size())) {
    thumbnail_->setAccessibleName(QStringLiteral("播放 ") + file.fileName());
    auto* name = new ElidedLabel(file.fileName(), this);
    name->setObjectName(QStringLiteral("RowTitle"));
    details_label_->setObjectName(QStringLiteral("RowNote"));
    details_label_->setText(details_);
    auto* play = MakeAction(QStringLiteral(":/icons/play.svg"), QStringLiteral("播放"), this);
    auto* reveal = MakeAction(QStringLiteral(":/icons/folder.svg"), QStringLiteral("在文件夹中显示"), this);
    connect(thumbnail_, &QAbstractButton::clicked, this, &RecordingRow::PlayRequested);
    connect(play, &QAbstractButton::clicked, this, &RecordingRow::PlayRequested);
    connect(reveal, &QAbstractButton::clicked, this, &RecordingRow::RevealRequested);

    auto* texts = new QVBoxLayout();
    texts->setSpacing(4);
    texts->addStretch(1);
    texts->addWidget(name);
    texts->addWidget(details_label_);
    texts->addStretch(1);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 11, 12, 11);
    layout->setSpacing(4);
    layout->addWidget(thumbnail_);
    layout->addSpacing(10);
    layout->addLayout(texts, 1);
    layout->addWidget(play);
    layout->addWidget(reveal);
}

void RecordingRow::SetPreview(const MediaPreview& preview) {
    thumbnail_->SetPicture(preview.picture, preview.duration_seconds);
    if (preview.size.isEmpty()) {
        details_label_->setText(details_ + QStringLiteral("  ·  无法读取画面"));
    } else {
        details_label_->setText(details_ + QStringLiteral("  ·  %1 × %2").arg(preview.size.width())
                                               .arg(preview.size.height()));
    }
}

void RecordingRow::paintEvent(QPaintEvent* /*event*/) {
    if (!underMouse()) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(ui_theme::kBgNav);
    painter.drawRoundedRect(QRectF(rect()).adjusted(4, 4, -4, -4), 6, 6);
}

void RecordingRow::enterEvent(QEnterEvent* event) {
    QWidget::enterEvent(event);
    update();
}

void RecordingRow::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    update();
}

void RecordingRow::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        emit PlayRequested();
    }
}
