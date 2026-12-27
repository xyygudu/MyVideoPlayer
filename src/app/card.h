#ifndef MVP_APP_CARD_H_
#define MVP_APP_CARD_H_

#include <QWidget>

class QVBoxLayout;

/// White rounded panel that stacks rows, divided by hairlines. Rows can be hidden.
class Card : public QWidget {
    Q_OBJECT

  public:
    explicit Card(QWidget* parent = nullptr);

    /// Appends a row; it brings its own padding.
    void AddRow(QWidget* row);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    QVBoxLayout* rows_;
};

#endif  // MVP_APP_CARD_H_
