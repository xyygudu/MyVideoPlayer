// The player page with a real player and video. Runs on the native platform,
// since the player draws into a real window; nothing is shown on the screen.
#include "player_page.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QTest>

#include "hover_preview_loader.h"
#include "seek_preview_popup.h"
#include "seek_slider.h"

namespace {

const QString kClip = QStringLiteral(MVP_TEST_MEDIA_DIR "/long_30s.mp4");
constexpr double kClipSeconds = 30.0;

void SendMouse(SeekSlider* slider, QEvent::Type type, double ratio, Qt::MouseButtons buttons) {
    const QPointF pos(slider->width() * ratio, slider->height() / 2.0);
    const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent event(type, pos, slider->mapToGlobal(pos), button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(slider, &event);
}

}  // namespace

class PlayerPageTest : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        page_ = std::make_unique<PlayerPage>();
        page_->setAttribute(Qt::WA_DontShowOnScreen);
        page_->resize(1200, 700);
        page_->show();
        slider_ = page_->findChild<SeekSlider*>();
        popup_ = page_->findChild<SeekPreviewPopup*>();
        popup_->setAttribute(Qt::WA_DontShowOnScreen);
        page_->OpenFile(kClip);
        QTRY_VERIFY(page_->player()->GetPipelineInfo().frames_presented > 0);
    }

    void cleanup() { page_.reset(); }

    // The page also moves the handle to the playback position every 100 ms,
    // which used to end a drag after the first of those updates.
    void dragFollowsTheMouseUntilReleased() {
        mvp::MediaPlayer* player = page_->player();
        SendMouse(slider_, QEvent::MouseButtonPress, 0.2, Qt::LeftButton);
        QElapsedTimer timer;
        timer.start();
        for (double ratio = 0.2; ratio < 0.8; ratio = 0.2 + 0.6 * timer.elapsed() / 600.0) {
            SendMouse(slider_, QEvent::MouseMove, ratio, Qt::LeftButton);
            QTest::qWait(10);
            QVERIFY(qAbs(slider_->value() - ratio * 1000) < 5);
            QCOMPARE(player->State(), mvp::PlaybackState::kPaused);
        }
        SendMouse(slider_, QEvent::MouseButtonRelease, 0.8, Qt::NoButton);

        QCOMPARE(player->State(), mvp::PlaybackState::kPlaying);
        QTRY_VERIFY(player->CaptureFrame().pts >= 0.8 * kClipSeconds - 0.1);
        QVERIFY(player->CaptureFrame().pts < 0.8 * kClipSeconds + 2.0);
    }

    void clickWhilePausedShowsThatFrameAndStaysPaused() {
        mvp::MediaPlayer* player = page_->player();
        player->Pause();
        SendMouse(slider_, QEvent::MouseButtonPress, 0.53, Qt::LeftButton);
        SendMouse(slider_, QEvent::MouseButtonRelease, 0.53, Qt::NoButton);
        QTRY_VERIFY(qAbs(player->CaptureFrame().pts - 0.53 * kClipSeconds) < 0.1);
        QCOMPARE(player->State(), mvp::PlaybackState::kPaused);
    }

    void hoverShowsAPictureWithoutSeeking() {
        QSignalSpy loaded(page_->findChild<HoverPreviewLoader*>(), &HoverPreviewLoader::Loaded);
        SendMouse(slider_, QEvent::MouseMove, 0.9, Qt::NoButton);
        QVERIFY(popup_->isVisible());
        const int height_without_picture = popup_->height();
        QTRY_VERIFY(!loaded.isEmpty());
        QVERIFY(popup_->height() > height_without_picture);
        QVERIFY(page_->player()->CurrentPosition() < 0.5 * kClipSeconds);

        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(slider_, &leave);
        QVERIFY(!popup_->isVisible());
    }

    void loaderSkipsToTheNewestPosition() {
        HoverPreviewLoader loader;
        loader.SetVideo(kClip, /*hardware_decode=*/false);
        QSignalSpy loaded(&loader, &HoverPreviewLoader::Loaded);
        constexpr int kRequests = 200;
        for (int i = 1; i <= kRequests; ++i) {
            loader.Request(kClipSeconds * i / (kRequests + 1));
        }
        // The first one was being read when the others came; then the last.
        QTRY_COMPARE(loaded.size(), 2);
        const QImage last = loaded.back().front().value<QImage>();
        QVERIFY(!last.isNull());

        loader.Request(kClipSeconds * kRequests / (kRequests + 1));
        QCOMPARE(loaded.size(), 3);  // Cached: no waiting
        QCOMPARE(loaded.back().front().value<QImage>(), last);
    }

    void loaderAnswersForFilesWithoutVideo() {
        HoverPreviewLoader loader;
        loader.SetVideo(QStringLiteral(MVP_TEST_MEDIA_DIR "/audio_only.m4a"), /*hardware_decode=*/false);
        QSignalSpy loaded(&loader, &HoverPreviewLoader::Loaded);
        loader.Request(1.0);
        QTRY_COMPARE(loaded.size(), 1);
        QVERIFY(loaded.front().front().value<QImage>().isNull());
    }

  private:
    std::unique_ptr<PlayerPage> page_;
    SeekSlider* slider_{nullptr};
    SeekPreviewPopup* popup_{nullptr};
};

QTEST_MAIN(PlayerPageTest)
#include "player_page_test.moc"
