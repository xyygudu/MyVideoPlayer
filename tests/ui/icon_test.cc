#include <QApplication>
#include <QDir>
#include <QImage>
#include <QTest>

#include "icon_button.h"
#include "shared_ui.h"

namespace {

// Bounds of everything clearly darker than the light background.
QRect Ink(const QImage& image) {
    QRect ink;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qGray(image.pixel(x, y)) < 128) ink |= QRect(x, y, 1, 1);
        }
    }
    return ink;
}

QImage Render(IconButton& button) {
    QImage image(button.size(), QImage::Format_ARGB32);
    image.fill(Qt::white);
    button.render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
    return image;
}

}  // namespace

class IconTest : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { Q_INIT_RESOURCE(icons); }

    // stop.svg is a 16x16 square in the middle of the 24x24 grid.
    void buttonKeepsTheIconSize() {
        for (const int button_size : {24, 32, 48}) {
            IconButton button(QStringLiteral(":/icons/stop.svg"), 24);
            button.resize(button_size, button_size);
            const QRect ink = Ink(Render(button));
            QCOMPARE(ink.size(), QSize(16, 16));
            QCOMPARE(ink.left(), (button_size - 16) / 2);
        }
    }

    void disabledButtonIsPale() {
        IconButton button(QStringLiteral(":/icons/stop.svg"), 24);
        button.resize(32, 32);
        button.setEnabled(false);
        QVERIFY(Ink(Render(button)).isEmpty());
    }

    void pixmapsAreTransparentAroundTheDrawing() {
        const QImage image =
            shared_ui::LoadSvgIcon(QStringLiteral(":/icons/record_dot.svg")).pixmap(QSize(24, 24), 1.0).toImage();
        QCOMPARE(qAlpha(image.pixel(0, 0)), 0);
        QCOMPARE(qAlpha(image.pixel(23, 23)), 0);
        QCOMPARE(qAlpha(image.pixel(12, 12)), 255);
    }

    // What makes the icons look like one family next to text.
    void iconsShareOneGrid() {
        const QStringList files = QDir(QStringLiteral(":/icons")).entryList({QStringLiteral("*.svg")});
        QVERIFY(!files.isEmpty());
        for (const QString& file : files) {
            if (file.startsWith(QStringLiteral("spin_")) || file == QStringLiteral("app_logo.svg")) continue;
            const QImage image = shared_ui::LoadSvgIcon(QStringLiteral(":/icons/") + file)
                                     .pixmap(QSize(240, 240), 1.0)
                                     .toImage()
                                     .convertToFormat(QImage::Format_ARGB32);
            QVERIFY2(!image.isNull(), qPrintable(file));
            for (int i = 0; i < 240; ++i) {
                for (const QPoint edge : {QPoint(i, 12), QPoint(i, 227), QPoint(12, i), QPoint(227, i)}) {
                    QVERIFY2(qAlpha(image.pixel(edge)) == 0, qPrintable(file + " leaves the live area"));
                }
            }
        }
    }
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    IconTest tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "icon_test.moc"
