#include "form_layout.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>

#include "app_theme.h"
#include "card.h"
#include "shared_ui.h"

namespace form_layout {

namespace {

// Grid columns: head | gap | field | gutter | head | gap | field. The gaps are
// columns because QGridLayout drops the spacing next to an empty column, which
// would widen the fields of a grid without second fields.
constexpr int kHeadColumn = 0;
constexpr int kGapColumn = 1;
constexpr int kFieldColumn = 2;
constexpr int kGutterColumn = 3;
constexpr int kSecondHeadColumn = 4;
constexpr int kSecondGapColumn = 5;
constexpr int kSecondFieldColumn = 6;
constexpr int kColumnCount = 7;

}  // namespace

void SetUpPage(QWidget* page, QWidget* column) {
    QPalette palette = page->palette();
    palette.setColor(QPalette::Window, ui_theme::kBgContent);
    page->setAutoFillBackground(true);
    page->setPalette(palette);
    page->setStyleSheet(shared_ui::FormStyleSheet());

    auto* content = new QWidget(page);
    content->setPalette(palette);
    column->setMaximumWidth(ui_theme::kFormColumnMaxWidth);
    auto* centering = new QHBoxLayout(content);
    centering->setContentsMargins(ui_theme::kContentPadding, ui_theme::kContentPadding, ui_theme::kContentPadding,
                                  ui_theme::kContentPadding);
    centering->setSpacing(0);
    // The zero-stretch spacers only grow once the column has reached its maximum.
    centering->addStretch(0);
    centering->addWidget(column, 1);
    centering->addStretch(0);

    auto* scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(content);
    auto* outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(scroll);
    shared_ui::GuardWheel(column);
}

QWidget* MakeSection(const QString& title, QWidget* parent, QVBoxLayout** body) {
    auto* section = new QWidget(parent);
    *body = new QVBoxLayout(section);
    (*body)->setContentsMargins(0, 0, 0, 0);
    (*body)->setSpacing(ui_theme::kFormRowSpacing);
    (*body)->addWidget(shared_ui::MakeSectionHeader(title, section));
    return section;
}

FormGrid::FormGrid(QWidget* parent) : QGridLayout(parent) {
    setContentsMargins(0, 0, 0, 0);
    setHorizontalSpacing(0);
    setVerticalSpacing(ui_theme::kFormRowSpacing);
    setColumnMinimumWidth(kHeadColumn, ui_theme::kFormHeadWidth);
    setColumnMinimumWidth(kGapColumn, ui_theme::kFormColumnSpacing);
    setColumnMinimumWidth(kGutterColumn, 2 * ui_theme::kFormColumnSpacing);
    setColumnMinimumWidth(kSecondHeadColumn, ui_theme::kFormHeadWidth);
    setColumnMinimumWidth(kSecondGapColumn, ui_theme::kFormColumnSpacing);
    setColumnStretch(kFieldColumn, 1);
    setColumnStretch(kSecondFieldColumn, 1);
}

void FormGrid::AddRow(QWidget* head, QWidget* field) {
    if (head) {
        addWidget(head, next_row_, kHeadColumn);
    }
    AddField(field, kFieldColumn, kColumnCount - kFieldColumn);
    ++next_row_;
}

void FormGrid::AddHalves(QWidget* head, QWidget* field, QWidget* second_head, QWidget* second_field) {
    if (head) {
        addWidget(head, next_row_, kHeadColumn);
    }
    AddField(field, kFieldColumn, 1);
    if (second_head) {
        addWidget(second_head, next_row_, kSecondHeadColumn);
    }
    if (second_field) {
        AddField(second_field, kSecondFieldColumn, 1);
    }
    ++next_row_;
}

void FormGrid::AddFullWidth(QWidget* widget) {
    addWidget(widget, next_row_, kHeadColumn, 1, kColumnCount);
    ++next_row_;
}

void FormGrid::AddField(QWidget* field, int column, int column_span) {
    // By default the longest item sets a combo box's minimum width, which
    // would push the fields of this grid out of line.
    if (auto* combo = qobject_cast<QComboBox*>(field)) {
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    }
    // Without an alignment the layout would center a field of limited width.
    const bool limited = field->maximumWidth() < QWIDGETSIZE_MAX;
    addWidget(field, next_row_, column, 1, column_span, limited ? Qt::AlignLeft | Qt::AlignVCenter : Qt::Alignment());
}

FormGrid* AddForm(Card* card) {
    auto* form = new QWidget(card);
    auto* grid = new FormGrid(form);
    grid->setContentsMargins(ui_theme::kCardPadding, 14, ui_theme::kCardPadding, 14);
    card->AddRow(form);
    return grid;
}

}  // namespace form_layout
