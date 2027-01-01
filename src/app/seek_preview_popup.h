#ifndef MVP_APP_SEEK_PREVIEW_POPUP_H_
#define MVP_APP_SEEK_PREVIEW_POPUP_H_

#include <QImage>
#include <QPixmap>
#include <QPoint>
#include <QRect>
#include <QWidget>

/// Floats above the progress bar: the video at the position under the mouse,
/// and its time. Only the time while there is no picture.
///
/// A window of its own, because the video is drawn by a native window that
/// would cover a child widget.
class SeekPreviewPopup : public QWidget {
    Q_OBJECT

  public:
    explicit SeekPreviewPopup(QWidget* parent);

    /// Shows `seconds` centered above `anchor`, moved sideways where needed to
    /// stay within `bounds` (both in global coordinates). Keeps the picture
    /// until the next one comes, unless it was hidden before.
    void ShowAbove(const QPoint& anchor, const QRect& bounds, double seconds);
    /// A null picture leaves only the time.
    void SetPicture(const QImage& picture);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    /// Fits the size to the content, keeping the bottom edge in place.
    void UpdateGeometry();

    QPixmap picture_;  // Scaled to its size on screen
    QString time_;
    QPoint anchor_;
    QRect bounds_;
};

#endif  // MVP_APP_SEEK_PREVIEW_POPUP_H_
