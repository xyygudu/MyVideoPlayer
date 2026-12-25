#include "region_control_bar.h"

#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QWindow>

#include "app_theme.h"
#include "desktop_mapping.h"
#include "region_geometry.h"
#include "shared_ui.h"

namespace {

const QColor kCapsuleBg{32, 34, 38, 238};
const QColor kGripDot{255, 255, 255, 120};
constexpr int kGripLeft = 12;

QString BarStyleSheet() {
    return QStringLiteral(R"(
QPushButton#BarGhostButton {
    background: rgba(255, 255, 255, 22);
    color: #F5F6F8;
    border: 1px solid rgba(255, 255, 255, 38);
    border-radius: 12px;
    padding: 3px 10px;
    font-size: 12px;
}
QPushButton#BarGhostButton:hover { background: rgba(255, 255, 255, 45); }
QPushButton#BarGhostButton:pressed { background: rgba(255, 255, 255, 65); }
QPushButton#BarStartButton {
    background: %1;
    color: white;
    border: none;
    border-radius: 12px;
    padding: 3px 12px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton#BarStartButton:hover { background: #3D68E8; }
QPushButton#BarStartButton:pressed { background: #2F56CC; }
)")
        .arg(ui_theme::kAccent.name());
}

QPushButton* MakeBarButton(const QString& text, const QString& object_name,
                           const QString& tip, QWidget* parent) {
    auto* btn = new QPushButton(text, parent);
    btn->setObjectName(object_name);
    btn->setToolTip(tip);
    btn->setCursor(Qt::PointingHandCursor);
    btn->setFocusPolicy(Qt::NoFocus);
    return btn;
}

}  // namespace

RegionControlBar::RegionControlBar()
    : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
                           Qt::WindowDoesNotAcceptFocus) {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_QuitOnClose, false);
    setCursor(Qt::SizeAllCursor);
    setStyleSheet(BarStyleSheet());
    BuildUi();
}

void RegionControlBar::BuildUi() {
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(kGripLeft + 14, 5, 8, 5);
    layout->setSpacing(6);

    size_label_ = new QLabel(QStringLiteral("0 \u00D7 0"), this);
    size_label_->setAttribute(Qt::WA_TransparentForMouseEvents);
    QFont font = size_label_->font();
    font.setPointSize(10);
    font.setBold(true);
    font.setStyleHint(QFont::Monospace);
    size_label_->setFont(font);
    size_label_->setStyleSheet(QStringLiteral("color: #FFFFFF; padding-right: 4px;"));
    layout->addWidget(size_label_);

    auto* divider = new QFrame(this);
    divider->setAttribute(Qt::WA_TransparentForMouseEvents);
    divider->setFixedSize(1, 16);
    divider->setStyleSheet(QStringLiteral("background: rgba(255, 255, 255, 45);"));
    layout->addWidget(divider);

    // 重选 / 主界面 / ● 开始录制
    reselect_button_ = MakeBarButton(QStringLiteral("\u91CD\u9009"),
                                     QStringLiteral("BarGhostButton"),
                                     QStringLiteral("\u91CD\u65B0\u6846\u9009\u533A\u57DF"), this);
    main_button_ = MakeBarButton(QStringLiteral("\u4E3B\u754C\u9762"),
                                 QStringLiteral("BarGhostButton"),
                                 QStringLiteral("\u6253\u5F00\u4E3B\u754C\u9762\u8C03\u6574\u8BBE\u7F6E"),
                                 this);
    start_button_ = MakeBarButton(QStringLiteral("\u25CF \u5F00\u59CB\u5F55\u5236"),
                                  QStringLiteral("BarStartButton"),
                                  QStringLiteral("\u5F00\u59CB\u5F55\u5236"), this);
    connect(reselect_button_, &QPushButton::clicked, this, &RegionControlBar::ReselectClicked);
    connect(main_button_, &QPushButton::clicked, this, &RegionControlBar::ShowMainClicked);
    connect(start_button_, &QPushButton::clicked, this, &RegionControlBar::StartClicked);
    layout->addWidget(reselect_button_);
    layout->addWidget(main_button_);
    layout->addWidget(start_button_);
}

void RegionControlBar::ShowAround(const mvp::DesktopRect& area) {
    const auto screen = desktop_mapping::ScreenAt(area);
    if (!screen) {
        hide();
        return;
    }
    size_label_->setText(QStringLiteral("%1 \u00D7 %2").arg(area.width).arg(area.height));
    adjustSize();
    const QRect inner =
        desktop_mapping::ToLocal(*screen, area).translated(screen->screen->geometry().topLeft());
    const QRect avail = screen->screen->availableGeometry();
    const region_geometry::IntPoint pos = region_geometry::ComputeControlBarPosition(
        {inner.x(), inner.y(), inner.width(), inner.height()},
        region_geometry::kInteractiveMargin, {width(), height()},
        {avail.x(), avail.y(), avail.width(), avail.height()});
    create();
    if (windowHandle() && windowHandle()->screen() != screen->screen) {
        windowHandle()->setScreen(screen->screen);
    }
    move(pos.x, pos.y);
    if (!isVisible()) {
        show();
        shared_ui::ExcludeFromCapture(this);
    }
    update();
}

void RegionControlBar::SetStartToolTip(const QString& tip) { start_button_->setToolTip(tip); }

void RegionControlBar::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(kCapsuleBg);
    painter.drawRoundedRect(rect(), height() / 2.0, height() / 2.0);

    // Subtle 2x3 drag-grip dots on the left.
    painter.setBrush(kGripDot);
    const int top = (height() - 10) / 2;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 2; ++col) {
            painter.drawEllipse(QRectF(kGripLeft + col * 4, top + row * 4, 2.0, 2.0));
        }
    }
}

void RegionControlBar::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        dragging_ = true;
        emit MoveStarted(event->globalPosition().toPoint());
        event->accept();
    }
}

void RegionControlBar::mouseMoveEvent(QMouseEvent* event) {
    if (dragging_ && (event->buttons() & Qt::LeftButton)) {
        emit MoveUpdated(event->globalPosition().toPoint());
    }
}

void RegionControlBar::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && dragging_) {
        dragging_ = false;
        emit MoveFinished();
    }
}
