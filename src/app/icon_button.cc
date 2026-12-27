#include "icon_button.h"

#include <QPainter>

#include "app_theme.h"
#include "shared_ui.h"

namespace {
constexpr qreal kToolRadius = 6.0;
const QColor kOnDarkTint{255, 255, 255, 40};
const QColor kOnDarkPressedTint{255, 255, 255, 70};
}  // namespace

IconButton::IconButton(const QString& icon_path, int icon_size, QWidget* parent, Style style)
    : QAbstractButton(parent), icon_size_(icon_size), style_(style) {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    SetIcon(icon_path);
}

void IconButton::SetIcon(const QString& icon_path) {
    icon_ = shared_ui::LoadSvgIcon(icon_path, style_ == Style::kOnDark ? QColor(Qt::white) : ui_theme::kTextPrimary);
    if (style_ == Style::kWindowClose) {
        highlighted_icon_ = shared_ui::LoadSvgIcon(icon_path, Qt::white);
    }
    update();
}

QSize IconButton::sizeHint() const { return QSize(32, 32); }

void IconButton::enterEvent(QEnterEvent* event) {
    QAbstractButton::enterEvent(event);
    update();
}

void IconButton::leaveEvent(QEvent* event) {
    QAbstractButton::leaveEvent(event);
    update();
}

bool IconButton::Highlighted() const { return isEnabled() && (isDown() || underMouse()); }

QColor IconButton::BackgroundColor() const {
    switch (style_) {
        case Style::kOnDark:
            return isDown() ? kOnDarkPressedTint : kOnDarkTint;
        case Style::kWindowClose:
            return isDown() ? ui_theme::kCloseHover.darker(115) : ui_theme::kCloseHover;
        case Style::kTool:
        case Style::kWindow:
            break;
    }
    return isDown() ? ui_theme::kHoverTint.darker(108) : ui_theme::kHoverTint;
}

void IconButton::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool highlighted = Highlighted();
    if (highlighted) {
        const bool square = style_ == Style::kWindow || style_ == Style::kWindowClose;
        painter.setPen(Qt::NoPen);
        painter.setBrush(BackgroundColor());
        painter.drawRoundedRect(rect(), square ? 0.0 : kToolRadius, square ? 0.0 : kToolRadius);
    }
    const QIcon& icon = highlighted && !highlighted_icon_.isNull() ? highlighted_icon_ : icon_;
    const QRect box((width() - icon_size_) / 2, (height() - icon_size_) / 2, icon_size_, icon_size_);
    icon.paint(&painter, box, Qt::AlignCenter, isEnabled() ? QIcon::Normal : QIcon::Disabled);
}
