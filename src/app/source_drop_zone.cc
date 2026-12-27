#include "source_drop_zone.h"

#include <QDragEnterEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include "app_theme.h"
#include "elided_label.h"
#include "shared_ui.h"
#include "thumbnail_button.h"

namespace {

constexpr QSize kThumbnailSize{128, 72};
constexpr int kPictureWidth = 320;

// The one local file being dragged; empty for anything else.
QString DraggedFile(const QMimeData* data) {
    const QList<QUrl> urls = data->urls();
    if (urls.size() != 1 || !urls.front().isLocalFile()) {
        return {};
    }
    const QString path = urls.front().toLocalFile();
    return QFileInfo(path).isFile() ? path : QString();
}

QString Describe(const QString& path, const MediaPreview& preview) {
    QStringList parts{shared_ui::FormatBytes(QFileInfo(path).size())};
    if (preview.size.isEmpty()) {
        parts << QStringLiteral("没有可以读取的画面");
    } else {
        parts << QStringLiteral("%1 × %2").arg(preview.size.width()).arg(preview.size.height());
        if (preview.frame_rate > 0) {
            parts << QStringLiteral("%1 fps").arg(QString::number(preview.frame_rate, 'g', 4));
        }
        parts << preview.video_codec;
    }
    if (!preview.audio_codec.isEmpty()) {
        parts << preview.audio_codec;
    }
    return parts.join(QStringLiteral("  ·  "));
}

}  // namespace

SourceDropZone::SourceDropZone(QWidget* parent)
    : QWidget(parent),
      thumbnail_(new ThumbnailButton(kThumbnailSize, this)),
      title_label_(new ElidedLabel(QStringLiteral("把视频拖到这里"), this)),
      details_label_(new ElidedLabel(QStringLiteral("或点击选择，支持 MP4、MKV、AVI、MOV、FLV、WMV 等格式"), this)),
      browse_button_(new QPushButton(QStringLiteral("选择文件…"), this)),
      loader_(kPictureWidth) {
    setAcceptDrops(true);
    setCursor(Qt::PointingHandCursor);
    thumbnail_->setAttribute(Qt::WA_TransparentForMouseEvents);
    thumbnail_->setFocusPolicy(Qt::NoFocus);
    title_label_->setObjectName(QStringLiteral("SectionHeader"));
    details_label_->setObjectName(QStringLiteral("RowNote"));
    browse_button_->setObjectName(QStringLiteral("SecondaryButton"));
    connect(browse_button_, &QPushButton::clicked, this, &SourceDropZone::BrowseRequested);
    connect(&loader_, &MediaPreviewLoader::Loaded, this, &SourceDropZone::ShowPreview);

    auto* texts = new QVBoxLayout();
    texts->setSpacing(6);
    texts->addStretch(1);
    texts->addWidget(title_label_);
    texts->addWidget(details_label_);
    texts->addStretch(1);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(ui_theme::kCardPadding, ui_theme::kCardPadding, ui_theme::kCardPadding,
                               ui_theme::kCardPadding);
    layout->setSpacing(ui_theme::kCardPadding);
    layout->addWidget(thumbnail_);
    layout->addLayout(texts, 1);
    layout->addWidget(browse_button_, 0, Qt::AlignVCenter);
}

QAbstractButton* SourceDropZone::browse_button() const { return browse_button_; }

void SourceDropZone::SetFile(const QString& path) {
    path_ = path;
    const QFileInfo file(path);
    title_label_->setText(file.fileName());
    details_label_->setText(shared_ui::FormatBytes(file.size()));
    browse_button_->setText(QStringLiteral("更换…"));
    thumbnail_->SetPicture({}, 0.0);
    unsetCursor();
    update();
    loader_.Load(path);
}

void SourceDropZone::SetLocked(bool locked) {
    setAcceptDrops(!locked);
    browse_button_->setEnabled(!locked);
}

void SourceDropZone::ShowPreview(const QString& path, const MediaPreview& preview) {
    if (path != path_) {
        return;  // Another file has been chosen since
    }
    thumbnail_->SetPicture(preview.picture, preview.duration_seconds);
    details_label_->setText(Describe(path, preview));
}

void SourceDropZone::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(drag_over_ ? ui_theme::kAccent : path_.isEmpty() ? ui_theme::kSwitchOff : ui_theme::kBorder, 1);
    if (path_.isEmpty() || drag_over_) {
        pen.setDashPattern({5, 4});
    }
    painter.setPen(pen);
    painter.setBrush(drag_over_ ? ui_theme::kAccentSoft : ui_theme::kBgContent);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), ui_theme::kCardCornerRadius,
                            ui_theme::kCardCornerRadius);
}

void SourceDropZone::dragEnterEvent(QDragEnterEvent* event) {
    if (!DraggedFile(event->mimeData()).isEmpty()) {
        drag_over_ = true;
        update();
        event->acceptProposedAction();
    }
}

void SourceDropZone::dragLeaveEvent(QDragLeaveEvent* /*event*/) {
    drag_over_ = false;
    update();
}

void SourceDropZone::dropEvent(QDropEvent* event) {
    drag_over_ = false;
    update();
    const QString path = DraggedFile(event->mimeData());
    if (!path.isEmpty()) {
        event->acceptProposedAction();
        emit FileDropped(path);
    }
}

void SourceDropZone::mousePressEvent(QMouseEvent* event) {
    // Accepting the press is what delivers the release here.
    event->setAccepted(path_.isEmpty() && event->button() == Qt::LeftButton);
}

void SourceDropZone::mouseReleaseEvent(QMouseEvent* event) {
    if (path_.isEmpty() && event->button() == Qt::LeftButton && rect().contains(event->pos())) {
        emit BrowseRequested();
    }
}
