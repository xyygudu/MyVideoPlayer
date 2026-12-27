#ifndef MVP_APP_ICON_BUTTON_H_
#define MVP_APP_ICON_BUTTON_H_

#include <QAbstractButton>
#include <QIcon>

/// Button that shows one SVG icon, with a tint under the mouse. The icon is
/// drawn exactly `icon_size` pixels large, whatever the size of the button.
class IconButton : public QAbstractButton {
    Q_OBJECT

  public:
    enum class Style {
        kTool,         // Dark icon, rounded tint
        kOnDark,       // White icon, for dark surfaces
        kWindow,       // Window control: square tint, like the system's
        kWindowClose,  // The same, red with a white icon under the mouse
    };

    /// `icon_path`: SVG resource drawn with currentColor.
    IconButton(const QString& icon_path, int icon_size, QWidget* parent = nullptr, Style style = Style::kTool);

    void SetIcon(const QString& icon_path);

    QSize sizeHint() const override;

  protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

  private:
    bool Highlighted() const;
    QColor BackgroundColor() const;

    const int icon_size_;
    const Style style_;
    QIcon icon_;
    QIcon highlighted_icon_;  // Only for Style::kWindowClose
};

#endif  // MVP_APP_ICON_BUTTON_H_
