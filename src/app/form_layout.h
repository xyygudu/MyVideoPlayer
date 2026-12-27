#ifndef MVP_APP_FORM_LAYOUT_H_
#define MVP_APP_FORM_LAYOUT_H_

#include <QGridLayout>
#include <QString>

class Card;
class QVBoxLayout;
class QWidget;

/// Layout building blocks shared by the form pages, so every page has the
/// same column width and every section the same field edges.
namespace form_layout {

/// Turns `page` into a form page: the common look, with `column` as its
/// scrollable content. Like on a web page, the column fills the width up to
/// ui_theme::kFormColumnMaxWidth and stays centered beyond that. The wheel
/// scrolls the page, not the fields under the cursor.
void SetUpPage(QWidget* page, QWidget* column);

/// Section with a bold title; `body` receives the layout for its content.
QWidget* MakeSection(const QString& title, QWidget* parent, QVBoxLayout** body);

/// Form rows of "head + field". The head is a label, or the check box or
/// radio button that enables the field, and may be null. Head columns have a
/// fixed width, so the fields of separate grids line up.
class FormGrid : public QGridLayout {
  public:
    explicit FormGrid(QWidget* parent = nullptr);

    /// One field across the whole width.
    void AddRow(QWidget* head, QWidget* field);

    /// Two fields of equal width side by side; without a second one, that
    /// half stays empty.
    void AddHalves(QWidget* head, QWidget* field, QWidget* second_head = nullptr, QWidget* second_field = nullptr);

    /// A single widget across the heads and the fields.
    void AddFullWidth(QWidget* widget);

  private:
    void AddField(QWidget* field, int column, int column_span);

    int next_row_{0};
};

/// Adds a padded row to `card` that holds a form grid.
FormGrid* AddForm(Card* card);

}  // namespace form_layout

#endif  // MVP_APP_FORM_LAYOUT_H_
