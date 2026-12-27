#ifndef MVP_APP_THUMBNAIL_BUTTON_H_
#define MVP_APP_THUMBNAIL_BUTTON_H_

#include <QAbstractButton>
#include <QImage>
#include <QPixmap>

/// Picture of a video with rounded corners and its duration in the corner; a
/// film icon until there is a picture. Under the mouse it shows a play sign.
class ThumbnailButton : public QAbstractButton {
    Q_OBJECT

  public:
    explicit ThumbnailButton(const QSize& size, QWidget* parent = nullptr);

    /// A null picture shows the film icon.
    void SetPicture(const QImage& picture, double duration_seconds);

    QSize sizeHint() const override { return size(); }

  protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

  private:
    QRect Centered(int side) const;
    void PaintDuration(QPainter& painter) const;

    QPixmap picture_;  // Scaled to cover the button
    double duration_seconds_{0.0};
};

#endif  // MVP_APP_THUMBNAIL_BUTTON_H_
