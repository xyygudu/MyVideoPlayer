#ifndef MVP_APP_SEEK_SLIDER_H_
#define MVP_APP_SEEK_SLIDER_H_

#include <QSlider>

/// Progress bar of the player. A press anywhere on it moves the handle there
/// and starts a drag, so QSlider's own signals cover clicks too:
/// sliderPressed(), sliderMoved() for each new value, sliderReleased().
class SeekSlider : public QSlider {
    Q_OBJECT

  public:
    explicit SeekSlider(QWidget* parent = nullptr);

  signals:
    /// The mouse points at `value` without dragging; `x` is its position in
    /// this widget.
    void Hovered(int value, int x);
    /// The mouse left, or a drag began.
    void HoverEnded();

  protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

  private:
    int ValueAt(int x) const;
};

#endif  // MVP_APP_SEEK_SLIDER_H_
