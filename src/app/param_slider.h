#ifndef MVP_APP_PARAM_SLIDER_H_
#define MVP_APP_PARAM_SLIDER_H_

#include <QSlider>

/// Horizontal slider of a parameter with a neutral position. The groove is
/// filled from there to the handle, so only changed parameters stand out. A
/// double click returns to neutral.
class ParamSlider : public QSlider {
    Q_OBJECT

  public:
    ParamSlider(int maximum, int neutral, QWidget* parent = nullptr);

  protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

  private:
    qreal HandleCenter(int value) const;

    int neutral_;
};

#endif  // MVP_APP_PARAM_SLIDER_H_
