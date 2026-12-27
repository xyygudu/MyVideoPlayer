// The way from "start" to a recording: countdown, devices opening meanwhile,
// cancelling. Records the real screen; the overlays stay off screen.
#include "recording_controller.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using Phase = RecordingController::Phase;

class RecordingControllerTest : public QObject {
    Q_OBJECT

    mvp::RecordOptions Region(const QString& name) const {
        mvp::RecordOptions options;
        options.video.mode = mvp::CaptureMode::kRegion;
        options.video.region = {0, 0, 320, 240};
        options.video_encoder.codec_name = "libx264";
        options.output_path = Path(name).toStdString();
        return options;
    }
    QString Path(const QString& name) const { return dir_.filePath(name); }

    static RecordingController::Presentation Countdown(int seconds) {
        RecordingController::Presentation presentation;
        presentation.countdown_seconds = seconds;
        return presentation;
    }

    static void FinishRecording(RecordingController& controller) {
        QSignalSpy finished(&controller, &RecordingController::Finished);
        controller.Stop();
        QCOMPARE(controller.phase(), Phase::kStopping);
        QVERIFY(finished.wait());
        QCOMPARE(finished[0][1].value<mvp::RecordResult>(), mvp::RecordResult::kSucceeded);
        QVERIFY(QFile(finished[0][0].toString()).size() > 0);
        QVERIFY(controller.DevicesFree());
    }

    QTemporaryDir dir_;

  private slots:
    void RecordsAsSoonAsTheCountdownEnds() {
        RecordingController controller;
        QSignalSpy ready(&controller, &RecordingController::DevicesReady);
        controller.Start(Region("countdown.mp4"), Countdown(2));
        QCOMPARE(controller.phase(), Phase::kCountdown);
        QVERIFY(ready.wait());
        QCOMPARE(controller.phase(), Phase::kCountdown);

        QTRY_VERIFY(controller.phase() != Phase::kCountdown);
        QElapsedTimer since_countdown;
        since_countdown.start();
        QTRY_COMPARE_WITH_TIMEOUT(controller.phase(), Phase::kRecording, 1000);
        QVERIFY2(since_countdown.elapsed() < 100, qPrintable(QString::number(since_countdown.elapsed())));
        QTest::qWait(300);
        FinishRecording(controller);
    }

    void RecordsWithoutACountdown() {
        RecordingController controller;
        controller.Start(Region("at_once.mp4"), Countdown(0));
        QCOMPARE(controller.phase(), Phase::kStarting);
        QTRY_COMPARE(controller.phase(), Phase::kRecording);
        QTest::qWait(300);
        FinishRecording(controller);
    }

    void CancellingLeavesNothingBehind() {
        RecordingController controller;
        QSignalSpy ready(&controller, &RecordingController::DevicesReady);
        QSignalSpy freed(&controller, &RecordingController::DevicesFreed);
        QSignalSpy finished(&controller, &RecordingController::Finished);
        controller.Start(Region("cancelled.mp4"), Countdown(3));
        QVERIFY(ready.wait());
        QVERIFY(QFile::exists(Path("cancelled.mp4")));
        controller.Stop();
        QCOMPARE(controller.phase(), Phase::kIdle);
        QVERIFY(!controller.DevicesFree());
        QVERIFY(freed.wait());
        QVERIFY(controller.DevicesFree());
        QVERIFY(!QFile::exists(Path("cancelled.mp4")));
        QTest::qWait(300);
        QCOMPARE(controller.phase(), Phase::kIdle);
        QCOMPARE(finished.count(), 0);
    }

    // The second recording waits for the first to give the devices back.
    void StartsAgainRightAfterCancelling() {
        RecordingController controller;
        QSignalSpy ready(&controller, &RecordingController::DevicesReady);
        controller.Start(Region("first.mp4"), Countdown(3));
        controller.Stop();
        controller.Start(Region("second.mp4"), Countdown(0));
        QCOMPARE(controller.phase(), Phase::kStarting);
        QTRY_COMPARE(controller.phase(), Phase::kRecording);
        QCOMPARE(ready.count(), 1);
        QTest::qWait(300);
        FinishRecording(controller);
        QVERIFY(!QFile::exists(Path("first.mp4")));
    }

    // Nothing is opened before the preview has given the camera back.
    void WaitsForTheCamera() {
        RecordingController controller;
        QSignalSpy needed(&controller, &RecordingController::CameraNeeded);
        QSignalSpy ready(&controller, &RecordingController::DevicesReady);
        mvp::RecordOptions options = Region("camera.mp4");
        options.camera.enabled = true;
        options.camera.device_id = "\\\\?\\no-such-camera";
        controller.Start(options, Countdown(1));
        QCOMPARE(needed.count(), 1);
        QTRY_COMPARE(controller.phase(), Phase::kStarting);
        QTest::qWait(300);
        QCOMPARE(controller.phase(), Phase::kStarting);
        QVERIFY(!QFile::exists(Path("camera.mp4")));

        controller.OnCameraReleased();
        QVERIFY(ready.wait());
        QVERIFY(!controller.Sources().camera);
        QTRY_COMPARE(controller.phase(), Phase::kRecording);
        QTest::qWait(300);
        FinishRecording(controller);
    }

    void EndsTheCountdownWhenTheRecordingCannotStart() {
        RecordingController controller;
        QSignalSpy failed(&controller, &RecordingController::StartFailed);
        mvp::RecordOptions options = Region("failed.mp4");
        options.video.region = {100, 100, 0, 0};
        controller.Start(options, Countdown(3));
        QVERIFY(failed.wait(1500));
        QCOMPARE(controller.phase(), Phase::kIdle);
        QVERIFY(controller.DevicesFree());
    }
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    qRegisterMetaType<mvp::RecordResult>();
    RecordingControllerTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "recording_controller_test.moc"