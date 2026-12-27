#ifndef MVP_APP_SOURCE_DROP_ZONE_H_
#define MVP_APP_SOURCE_DROP_ZONE_H_

#include <QString>
#include <QWidget>

#include "media_preview_loader.h"

class QAbstractButton;
class QLabel;
class QPushButton;
class ThumbnailButton;

/// Where the user picks the video to work on: asks for a file to be dropped
/// or chosen, then shows its picture and properties.
///
/// A dropped file is only reported; the owner decides and calls SetFile().
class SourceDropZone : public QWidget {
    Q_OBJECT

  public:
    explicit SourceDropZone(QWidget* parent = nullptr);

    void SetFile(const QString& path);
    /// While locked the file cannot be replaced.
    void SetLocked(bool locked);
    const QString& path() const { return path_; }
    QAbstractButton* browse_button() const;

  signals:
    void BrowseRequested();
    void FileDropped(const QString& path);

  protected:
    void paintEvent(QPaintEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

  private:
    void ShowPreview(const QString& path, const MediaPreview& preview);

    ThumbnailButton* thumbnail_;
    QLabel* title_label_;
    QLabel* details_label_;
    QPushButton* browse_button_;
    MediaPreviewLoader loader_;
    QString path_;
    bool drag_over_{false};
};

#endif  // MVP_APP_SOURCE_DROP_ZONE_H_
