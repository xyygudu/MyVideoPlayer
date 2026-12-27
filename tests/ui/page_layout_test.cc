#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTest>
#include <QVBoxLayout>

#include "app_theme.h"
#include "flow_layout.h"
#include "form_layout.h"

namespace {

// Shows `page` at the given size and returns where `widget` ended up in it.
QRect Place(QWidget& page, const QWidget* widget, const QSize& size) {
    page.resize(size);
    page.show();
    QCoreApplication::processEvents();
    return {widget->mapTo(&page, QPoint(0, 0)), widget->size()};
}

QWidget* MakeCard(QWidget* parent) {
    auto* card = new QWidget(parent);
    card->setFixedSize(100, 60);
    return card;
}

}  // namespace

class PageLayoutTest : public QObject {
    Q_OBJECT

  private slots:
    void columnIsCappedAndCentered() {
        QWidget page;
        auto* column = new QWidget;
        form_layout::SetUpPage(&page, column);

        const QRect wide = Place(page, column, {1700, 600});
        QCOMPARE(wide.width(), ui_theme::kFormColumnMaxWidth);
        QCOMPARE(wide.left(), (1700 - ui_theme::kFormColumnMaxWidth) / 2);

        const QRect narrow = Place(page, column, {600, 600});
        QCOMPARE(narrow.left(), ui_theme::kContentPadding);
        QCOMPARE(narrow.width(), 600 - 2 * ui_theme::kContentPadding);
    }

    void tallColumnScrollsInsteadOfShrinking() {
        QWidget page;
        auto* column = new QWidget;
        auto* layout = new QVBoxLayout(column);
        for (int i = 0; i < 20; ++i) {
            layout->addWidget(new QPushButton(QStringLiteral("button"), column));
        }
        form_layout::SetUpPage(&page, column);
        const QRect placed = Place(page, column, {800, 200});
        QVERIFY(placed.height() >= column->sizeHint().height());
        QVERIFY(page.findChild<QScrollArea*>()->verticalScrollBar()->maximum() > 0);
    }

    // Sections use separate grids; their fields must still share the same edges,
    // whatever the labels, the item texts and the number of fields.
    void fieldsLineUpAcrossGrids() {
        QWidget page;
        auto* rows = new QVBoxLayout(&page);
        auto* long_items = new QComboBox;
        long_items->addItem(QString(200, QLatin1Char('x')));
        auto* right = new QComboBox;
        auto* pair = new form_layout::FormGrid;
        pair->AddHalves(new QLabel(QStringLiteral("a:")), long_items, new QLabel(QStringLiteral("b:")), right);
        rows->addLayout(pair);
        auto* single = new QComboBox;
        auto* full = new QComboBox;
        auto* other = new form_layout::FormGrid;
        other->AddHalves(new QLabel(QStringLiteral("longer:")), single);
        other->AddRow(nullptr, full);
        rows->addLayout(other);

        const QRect left_field = Place(page, long_items, {700, 300});
        const QRect right_field = Place(page, right, {700, 300});
        const QRect single_field = Place(page, single, {700, 300});
        const QRect full_field = Place(page, full, {700, 300});
        QVERIFY(qAbs(left_field.width() - right_field.width()) <= 1);
        QCOMPARE(single_field.left(), left_field.left());
        QCOMPARE(single_field.right(), left_field.right());
        QCOMPARE(full_field.left(), left_field.left());
        QCOMPARE(full_field.right(), right_field.right());
    }

    void flowCentersItsRowsAsOneBlock() {
        QWidget page;
        auto* flow = new FlowLayout(&page, 20, 10, 10);
        flow->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
        QWidget* cards[3];
        for (QWidget*& card : cards) {
            card = MakeCard(&page);
            flow->addWidget(card);
        }
        // One row, 320 wide.
        QCOMPARE(Place(page, cards[0], {600, 400}).topLeft(), QPoint(140, 20));
        QCOMPARE(Place(page, cards[2], {600, 400}).topLeft(), QPoint(360, 20));
        // Exactly wide enough for that row and the margins.
        QCOMPARE(Place(page, cards[2], {360, 400}).topLeft(), QPoint(240, 20));
        // Two rows, 210 wide: the last card starts at the left edge of the block.
        QCOMPARE(Place(page, cards[0], {350, 400}).topLeft(), QPoint(70, 20));
        QCOMPARE(Place(page, cards[2], {350, 400}).topLeft(), QPoint(70, 90));
    }
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    PageLayoutTest tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "page_layout_test.moc"
