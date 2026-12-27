#include "mode_tile.h"

#include <QPainter>

#include "app_theme.h"
#include "shared_ui.h"

namespace {
constexpr int kHeight = 84;
constexpr int kIconSize = 28;
constexpr int kIconTop = 16;
constexpr int kTextTop = 50;
}  // namespace

ModeTile::ModeTile(const QString& icon_path, const QString& text, QWidget* parent)
    : QRadioButton(text, parent),
      icon_(shared_ui::LoadSvgIcon(icon_path)),
      selected_icon_(shared_ui::LoadSvgIcon(icon_path, ui_theme::kAccent)),
      disabled_icon_(shared_ui::LoadSvgIcon(icon_path, ui_theme::kSwitchOff)) {
    setFixedHeight(kHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
}

bool ModeTile::hitButton(const QPoint& pos) const { return rect().contains(pos); }

void ModeTile::paintEvent(QPaintEvent* /*event*/) {
    const bool selected = isChecked();
    const QColor accent = isEnabled() ? ui_theme::kAccent : ui_theme::kAccentDisabled;
    QColor fill = ui_theme::kBgContent;
    if (selected) {
        fill = ui_theme::kAccentSoft;
    } else if (isEnabled() && underMouse()) {
        fill = ui_theme::kBgNav;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(selected ? accent : ui_theme::kBorder, selected || hasFocus() ? 1.5 : 1.0));
    painter.setBrush(fill);
    painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), ui_theme::kCardCornerRadius,
                            ui_theme::kCardCornerRadius);

    const QIcon& icon = !isEnabled() ? disabled_icon_ : selected ? selected_icon_ : icon_;
    icon.paint(&painter, (width() - kIconSize) / 2, kIconTop, kIconSize, kIconSize);

    QFont font = painter.font();
    font.setPixelSize(13);
    font.setWeight(selected ? QFont::DemiBold : QFont::Normal);
    painter.setFont(font);
    painter.setPen(!isEnabled() ? ui_theme::kTextSecondary : selected ? ui_theme::kAccent : ui_theme::kTextPrimary);
    painter.drawText(QRect(0, kTextTop, width(), 20), Qt::AlignCenter, text());
}
