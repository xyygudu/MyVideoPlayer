#ifndef MVP_APP_NAV_ITEM_H_
#define MVP_APP_NAV_ITEM_H_

#include <QIcon>
#include <QString>
#include <QWidget>

/// A single navigation menu entry: an icon followed by a text label, with a
/// hover tint; when selected, an accent bar and tint, with icon and text in
/// the accent color. All items share the same left indent so their icon and
/// text columns line up.
class NavItem : public QWidget {
    Q_OBJECT

  public:
    /// `icon_path`: SVG resource drawn with currentColor.
    NavItem(const QString& icon_path, const QString& text, QWidget* parent = nullptr);

    void SetSelected(bool selected);
    bool IsSelected() const { return selected_; }


  signals:
    void Clicked();

  protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

  private:
    QString text_;
    QIcon icon_;
    QIcon selected_icon_;
    bool selected_{false};
};

#endif  // MVP_APP_NAV_ITEM_H_

