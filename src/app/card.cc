#include "card.h"

#include <QPainter>
#include <QVBoxLayout>

#include "app_theme.h"

Card::Card(QWidget* parent) : QWidget(parent), rows_(new QVBoxLayout(this)) {
    rows_->setContentsMargins(1, 1, 1, 1);  // The border
    rows_->setSpacing(1);                   // The dividers
}

void Card::AddRow(QWidget* row) { rows_->addWidget(row); }

void Card::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(ui_theme::kBorder, 1));
    painter.setBrush(ui_theme::kBgContent);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), ui_theme::kCardCornerRadius,
                            ui_theme::kCardCornerRadius);
    bool first = true;
    for (int i = 0; i < rows_->count(); ++i) {
        if (rows_->itemAt(i)->isEmpty()) {
            continue;  // Hidden
        }
        if (!first) {
            painter.fillRect(1, rows_->itemAt(i)->geometry().top() - 1, width() - 2, 1, ui_theme::kBorder);
        }
        first = false;
    }
}
