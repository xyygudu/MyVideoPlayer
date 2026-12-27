#ifndef MVP_APP_MODE_TILE_H_
#define MVP_APP_MODE_TILE_H_

#include <QIcon>
#include <QRadioButton>

/// Radio button drawn as a large tile with an icon above its text, for the
/// main choice of a page.
class ModeTile : public QRadioButton {
    Q_OBJECT

  public:
    /// `icon_path`: SVG resource drawn with currentColor.
    ModeTile(const QString& icon_path, const QString& text, QWidget* parent = nullptr);

  protected:
    void paintEvent(QPaintEvent* event) override;
    bool hitButton(const QPoint& pos) const override;

  private:
    QIcon icon_;
    QIcon selected_icon_;
    QIcon disabled_icon_;
};

#endif  // MVP_APP_MODE_TILE_H_
