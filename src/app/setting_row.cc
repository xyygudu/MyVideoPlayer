#include "setting_row.h"

#include <QCheckBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QVBoxLayout>

#include "app_theme.h"

SettingRow::SettingRow(const QString& title, const QString& note, QWidget* control, QWidget* parent)
    : QWidget(parent),
      title_label_(new QLabel(title, this)),
      note_label_(new QLabel(this)),
      control_(control),
      click_target_(qobject_cast<QCheckBox*>(control)) {
    title_label_->setObjectName(QStringLiteral("RowTitle"));
    note_label_->setObjectName(QStringLiteral("RowNote"));
    note_label_->setWordWrap(true);
    SetNote(note);
    control_->setAccessibleName(title);
    control_->installEventFilter(this);

    auto* texts = new QVBoxLayout();
    texts->setSpacing(3);
    texts->addStretch(1);
    texts->addWidget(title_label_);
    texts->addWidget(note_label_);
    texts->addStretch(1);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(ui_theme::kCardPadding, 12, ui_theme::kCardPadding, 12);
    layout->setSpacing(ui_theme::kCardPadding);
    layout->addLayout(texts, 1);
    layout->addWidget(control_, 0, Qt::AlignVCenter);
}

void SettingRow::SetNote(const QString& note) {
    note_label_->setText(note);
    note_label_->setVisible(!note.isEmpty());
}

bool SettingRow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == control_ && event->type() == QEvent::EnabledChange) {
        title_label_->setEnabled(control_->isEnabled());
    }
    return QWidget::eventFilter(watched, event);
}

void SettingRow::mousePressEvent(QMouseEvent* event) {
    // Accepting the press is what delivers the release to this row.
    event->setAccepted(event->button() == Qt::LeftButton && click_target_);
}

void SettingRow::mouseReleaseEvent(QMouseEvent* event) {
    if (click_target_ && event->button() == Qt::LeftButton && rect().contains(event->pos())) {
        click_target_->click();
    }
}
