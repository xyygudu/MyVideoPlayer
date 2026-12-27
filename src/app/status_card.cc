#include "status_card.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>

#include "app_theme.h"
#include "elided_label.h"

namespace {
constexpr int kDotSize = 10;
}  // namespace

StatusCard::StatusCard(QWidget* parent)
    : Card(parent), dot_(new QLabel(this)), headline_label_(new QLabel(this)), detail_label_(new ElidedLabel(this)) {
    dot_->setFixedSize(kDotSize, kDotSize);
    headline_label_->setObjectName(QStringLiteral("StatusHeadline"));
    detail_label_->setObjectName(QStringLiteral("RowNote"));

    auto* texts = new QGridLayout();
    texts->setHorizontalSpacing(10);
    texts->setVerticalSpacing(4);
    texts->setColumnStretch(1, 1);
    texts->setRowStretch(0, 1);
    texts->addWidget(dot_, 1, 0, Qt::AlignVCenter);
    texts->addWidget(headline_label_, 1, 1);
    texts->addWidget(detail_label_, 2, 1);
    texts->setRowStretch(3, 1);

    auto* row = new QWidget(this);
    row->setMinimumHeight(76);
    layout_ = new QHBoxLayout(row);
    layout_->setContentsMargins(ui_theme::kCardPadding, 14, ui_theme::kCardPadding, 14);
    layout_->setSpacing(10);
    layout_->addLayout(texts, 1);
    AddRow(row);
}

void StatusCard::AddButton(QWidget* button) { layout_->addWidget(button); }

void StatusCard::SetStatus(const QColor& color, const QString& headline, const QString& detail) {
    dot_->setStyleSheet(QStringLiteral("background: %1; border-radius: %2px;").arg(color.name()).arg(kDotSize / 2));
    headline_label_->setText(headline);
    detail_label_->setText(detail);
    detail_label_->setVisible(!detail.isEmpty());
}
