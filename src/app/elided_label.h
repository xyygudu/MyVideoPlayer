#ifndef MVP_APP_ELIDED_LABEL_H_
#define MVP_APP_ELIDED_LABEL_H_

#include <QLabel>

/// One-line label for file names and paths: a text too long for the label is
/// cut in the middle, with the whole text as tool tip, instead of widening
/// the layout.
class ElidedLabel : public QLabel {
    Q_OBJECT

  public:
    using QLabel::QLabel;

    QSize minimumSizeHint() const override;

  protected:
    void paintEvent(QPaintEvent* event) override;
    bool event(QEvent* event) override;
};

#endif  // MVP_APP_ELIDED_LABEL_H_
