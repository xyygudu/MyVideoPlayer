#include <QApplication>
#include <QFile>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "recent_recordings.h"
#include "recording_row.h"
#include "thumbnail_button.h"

class RecentRecordingsTest : public QObject {
    Q_OBJECT

    QString MakeRecording(const QString& name) const {
        const QString path = dir_.filePath(name);
        QFile::copy(QStringLiteral(MVP_TEST_MEDIA_DIR "/color_bt709_tv.mp4"), path);
        return path;
    }

    static QList<RecordingRow*> Rows(const RecentRecordings& list) {
        // New rows are shown, and replaced ones deleted, by the event loop.
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        return list.findChildren<RecordingRow*>();
    }

    static bool HasText(const QWidget* widget, const QString& text) {
        for (const auto* label : widget->findChildren<QLabel*>()) {
            if (label->isVisible() && label->text().contains(text)) return true;
        }
        return false;
    }

  private slots:
    void init() { QSettings().clear(); }

    void showsAHintWhileEmpty() {
        RecentRecordings list;
        list.show();
        QVERIFY(Rows(list).isEmpty());
        QVERIFY(HasText(&list, QStringLiteral("还没有录制")));
    }

    void newestFirstWithoutMissingFiles() {
        const QString first = MakeRecording("first.mp4");
        const QString second = MakeRecording("second.mp4");
        RecentRecordings list;
        list.show();
        list.Add(first);
        list.Add(second);
        list.Add(first);  // Again: moves up instead of appearing twice
        QCOMPARE(Rows(list).size(), 2);
        QVERIFY(HasText(Rows(list).front(), QStringLiteral("first.mp4")));
        QVERIFY(QFile::remove(first));
        list.Refresh();
        QCOMPARE(Rows(list).size(), 1);
        QVERIFY(HasText(Rows(list).front(), QStringLiteral("second.mp4")));
    }

    void readsThePictureInTheBackground() {
        RecentRecordings list;
        list.show();
        list.Add(MakeRecording("picture.mp4"));
        QTRY_VERIFY(HasText(&list, QStringLiteral("320 × 240")));
        list.Refresh();  // From the cache, at once
        QCOMPARE(Rows(list).size(), 1);
        QVERIFY(HasText(&list, QStringLiteral("320 × 240")));
    }

    void showsAFewUntilAskedForAll() {
        RecentRecordings list;
        list.show();
        for (int i = 0; i < 12; ++i) list.Add(MakeRecording(QStringLiteral("many_%1.mp4").arg(i)));
        QCOMPARE(Rows(list).size(), 4);
        QVERIFY(HasText(Rows(list).front(), QStringLiteral("many_11.mp4")));
        for (auto* button : list.findChildren<QPushButton*>()) {
            if (button->isVisible()) button->click();
        }
        QCOMPARE(Rows(list).size(), 10);  // The oldest two were dropped
    }

    void pictureAndDoubleClickPlay() {
        const QString path = MakeRecording("play.mp4");
        RecentRecordings list;
        list.show();
        list.Add(path);
        QSignalSpy played(&list, &RecentRecordings::PlayRequested);
        RecordingRow* row = Rows(list).front();
        row->findChild<ThumbnailButton*>()->click();
        QTest::mouseDClick(row, Qt::LeftButton, {}, QPoint(row->width() / 2, 4));
        QCOMPARE(played.size(), 2);
        QCOMPARE(played.back().front().toString(), path);
    }

  private:
    QTemporaryDir dir_;
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    // Never the real application's settings.
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QCoreApplication::setOrganizationName(QStringLiteral("MyVideoPlayerTests"));
    QCoreApplication::setApplicationName(QStringLiteral("RecentRecordingsTest"));
    RecentRecordingsTest tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "recent_recordings_test.moc"
