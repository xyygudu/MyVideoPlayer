#include "shared_ui.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QAbstractSpinBox>
#include <QComboBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QIconEngine>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QSlider>
#include <QSvgRenderer>
#include <QWidget>

#include <spdlog/spdlog.h>

#ifdef Q_OS_WIN
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace shared_ui {

namespace {

// Draws the SVG itself instead of scaling a pixmap made for one size.
class SvgIconEngine : public QIconEngine {
  public:
    explicit SvgIconEngine(std::shared_ptr<QSvgRenderer> renderer) : renderer_(std::move(renderer)) {}

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State /*state*/) override {
        painter->save();
        if (mode == QIcon::Disabled) {
            painter->setOpacity(painter->opacity() * 0.35);
        }
        renderer_->render(painter, rect);
        painter->restore();
    }

    // The base class paints onto an uninitialized pixmap.
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap pixmap(size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        paint(&painter, QRect(QPoint(0, 0), size), mode, state);
        return pixmap;
    }

    QIconEngine* clone() const override { return new SvgIconEngine(*this); }

  private:
    std::shared_ptr<QSvgRenderer> renderer_;
};

}  // namespace

QIcon LoadSvgIcon(const QString& resource_path, const QColor& color) {
    QFile file(resource_path);
    if (!file.open(QIODevice::ReadOnly)) {
        SPDLOG_ERROR("LoadSvgIcon: cannot open {}", resource_path.toStdString());
        return {};
    }
    QString svg = QString::fromUtf8(file.readAll());
    svg.replace(QStringLiteral("currentColor"), color.name());
    auto renderer = std::make_shared<QSvgRenderer>(svg.toUtf8());
    if (!renderer->isValid()) {
        SPDLOG_ERROR("LoadSvgIcon: invalid SVG in {}", resource_path.toStdString());
        return {};
    }
    return QIcon(new SvgIconEngine(std::move(renderer)));
}
QLabel* MakeSectionHeader(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("SectionHeader"));
    return label;
}

QString FormStyleSheet() {
    return QStringLiteral(R"(
QLineEdit, QComboBox, QSpinBox {
    border: 1px solid %1;
    border-radius: 6px;
    padding: 5px 10px;
    background: #FFFFFF;
    min-height: 26px;
    font-size: 13px;
}
QLineEdit:focus, QComboBox:focus, QSpinBox:focus { border: 1px solid %2; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled { color: %5; background: %4; }
QSpinBox::up-button, QSpinBox::down-button {
    border: none;
    background: %4;
    border-radius: 4px;
    width: 22px;
}
QSpinBox::up-button:hover, QSpinBox::down-button:hover { background: %1; }
QSpinBox::up-arrow { image: url(:/icons/spin_up.svg); width: 12px; height: 12px; }
QSpinBox::down-arrow { image: url(:/icons/spin_down.svg); width: 12px; height: 12px; }
QComboBox::drop-down { border: none; width: 24px; }
QComboBox::down-arrow { image: url(:/icons/spin_down.svg); width: 12px; height: 12px; }
QComboBox::down-arrow:disabled { image: url(:/icons/spin_down_disabled.svg); }
QComboBox QAbstractItemView {
    border: 1px solid %1;
    border-radius: 4px;
    background: #FFFFFF;
    selection-background-color: %3;
    outline: none;
    font-size: 13px;
    padding: 4px;
}
QComboBox QAbstractItemView::item {
    min-height: 24px;
    padding: 4px 8px;
}
QPushButton#PrimaryButton {
    background: %2;
    color: white;
    border: none;
    border-radius: 6px;
    padding: 10px 0px;
    font-weight: 600;
    font-size: 14px;
}
QPushButton#PrimaryButton:hover { background: #3D68E8; }
QPushButton#PrimaryButton[danger="true"] { background: %9; }
QPushButton#PrimaryButton[danger="true"]:hover { background: #CF3A3F; }
QPushButton#PrimaryButton:disabled { background: %8; color: #F5F6F8; }
QPushButton#SecondaryButton {
    background: #FFFFFF;
    border: 1px solid %1;
    border-radius: 6px;
    padding: 5px 14px;
    font-size: 13px;
}
QPushButton#SecondaryButton:hover { background: %6; }
QPushButton#SecondaryButton:disabled { color: %5; }
QPushButton#LinkButton {
    background: transparent;
    border: none;
    border-radius: 4px;
    padding: 3px 6px;
    color: %2;
    font-size: 12px;
}
QPushButton#LinkButton:hover { background: %3; }
QPushButton#LinkButton:disabled { color: %5; }
QProgressBar { border: none; border-radius: 3px; background: %1; max-height: 6px; }
QProgressBar::chunk { background: %2; border-radius: 3px; }
QSlider::groove:horizontal { height: 4px; background: %1; border-radius: 2px; }
QSlider::sub-page:horizontal { background: %2; border-radius: 2px; }
QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: %2; }
QSlider::sub-page:horizontal:disabled, QSlider::handle:horizontal:disabled { background: %1; }
QLabel { font-size: 12px; }
QLabel#SectionHeader { font-size: 14px; font-weight: 600; color: %7; }
QLabel#StatusHeadline { font-size: 16px; font-weight: 600; color: %7; }
QLabel#KeyCap {
    background: %4;
    border: 1px solid %1;
    border-radius: 4px;
    padding: 2px 6px;
    color: %7;
}
QLabel#RowTitle { font-size: 13px; color: %7; }
QLabel#RowTitle:disabled { color: %5; }
QLabel#RowNote { color: %5; }
)")
        .arg(ui_theme::kBorder.name(), ui_theme::kAccent.name(), ui_theme::kAccentSoft.name(),
             ui_theme::kBgNav.name(), ui_theme::kTextSecondary.name(), ui_theme::kHoverTint.name(),
             ui_theme::kTextPrimary.name(), ui_theme::kAccentDisabled.name(), ui_theme::kDanger.name());
}

namespace {

// Swallows wheel events of unfocused value widgets without accepting them,
// so QApplication passes them on to the parents (the scroll area).
class WheelGuard : public QObject {
  public:
    using QObject::QObject;

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Wheel && !static_cast<QWidget*>(watched)->hasFocus()) {
            event->ignore();
            return true;
        }
        return QObject::eventFilter(watched, event);
    }
};

}  // namespace

void GuardWheel(QWidget* root) {
    auto* guard = new WheelGuard(root);
    const QList<QWidget*> widgets = root->findChildren<QWidget*>();
    for (QWidget* widget : widgets) {
        if (qobject_cast<QComboBox*>(widget) || qobject_cast<QSlider*>(widget) ||
            qobject_cast<QAbstractSpinBox*>(widget)) {
            widget->setFocusPolicy(Qt::StrongFocus);
            widget->installEventFilter(guard);
        }
    }
}

QString FormatDuration(double seconds) {
    const int total = std::max(0, static_cast<int>(seconds));
    return QStringLiteral("%1:%2:%3")
        .arg(total / 3600, 2, 10, QChar('0'))
        .arg(total / 60 % 60, 2, 10, QChar('0'))
        .arg(total % 60, 2, 10, QChar('0'));
}

QString FormatBytes(qint64 bytes) {
    constexpr double kMiB = 1024.0 * 1024.0;
    if (bytes >= 1024 * kMiB) {
        return QStringLiteral("%1 GB").arg(bytes / (1024 * kMiB), 0, 'f', 2);
    }
    return QStringLiteral("%1 MB").arg(bytes / kMiB, 0, 'f', 1);
}

void RevealInFolder(const QString& path) {
    QProcess::startDetached(QStringLiteral("explorer.exe"),
                            {QStringLiteral("/select,"), QDir::toNativeSeparators(path)});
}

void ExcludeFromCapture(QWidget* window) {
#ifdef Q_OS_WIN
    // WDA_EXCLUDEFROMCAPTURE; older Windows rejects it and the window stays capturable.
    constexpr DWORD kExcludeFromCapture = 0x00000011;
    auto* hwnd = reinterpret_cast<HWND>(window->winId());
    if (!SetWindowDisplayAffinity(hwnd, kExcludeFromCapture)) {
        SPDLOG_WARN("ExcludeFromCapture: not supported here ({}), the overlay may be recorded", GetLastError());
    }
#else
    (void)window;
#endif
}

void SetClickThrough(QWidget* window, bool transparent) {
#ifdef Q_OS_WIN
    auto* hwnd = reinterpret_cast<HWND>(window->winId());
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR target = transparent ? (style | WS_EX_TRANSPARENT)
                                        : (style & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT));
    if (target != style) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, target);
    }
#else
    const bool was_visible = window->isVisible();
    window->setWindowFlag(Qt::WindowTransparentForInput, transparent);
    if (was_visible) {
        window->show();
    }
#endif
}

}  // namespace shared_ui
