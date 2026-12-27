#ifndef MVP_APP_STATUS_CARD_H_
#define MVP_APP_STATUS_CARD_H_

#include <QColor>
#include <QString>

#include "card.h"

class QHBoxLayout;
class QLabel;

/// Card that says what a page is doing: a colored dot with a headline and an
/// optional detail line on the left, the page's main buttons on the right.
/// Further rows can be added below.
class StatusCard : public Card {
    Q_OBJECT

  public:
    explicit StatusCard(QWidget* parent = nullptr);

    void AddButton(QWidget* button);
    void SetStatus(const QColor& color, const QString& headline, const QString& detail = QString());
    QLabel* headline_label() const { return headline_label_; }

  private:
    QHBoxLayout* layout_;
    QLabel* dot_;
    QLabel* headline_label_;
    QLabel* detail_label_;
};

#endif  // MVP_APP_STATUS_CARD_H_
