#include "transcoder_page.h"

#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <filesystem>
#include <vector>

#include "icon_button.h"
#include "mvp/container_probe.h"

namespace {

QByteArray ReadFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void WriteSentinel(const QString& path) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::NewOnly));
    QCOMPARE(file.write("original"), 8);
}

// Drive the real modal widget inside getOpenFileName/getSaveFileName's event loop.
void Pick(IconButton* button, const QString& path, const QString& filter = {},
          const QString& expected_filter = {}) {
    QTimer timer;
    timer.setSingleShot(true);
    bool opened = false;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        opened = true;
        const auto initial = dialog->selectedNameFilter();
        if (dialog->acceptMode() == QFileDialog::AcceptSave &&
            !dialog->testOption(QFileDialog::DontConfirmOverwrite)) {
            dialog->reject();
            QFAIL("Overwrite confirmation belongs to Start, not Save As");
        }
        if (path.isEmpty()) {
            dialog->reject();
        } else {
            if (!filter.isEmpty()) dialog->selectNameFilter(filter);
            // selectFile leaves a focused filename editor untouched.
            if (dialog->focusWidget()) dialog->focusWidget()->clearFocus();
            dialog->selectFile(path);
            static_cast<QDialog*>(dialog)->accept();
            if (dialog->isVisible()) {
                dialog->reject();
                QFAIL("File picker did not accept the chosen path");
            }
        }
        if (!expected_filter.isEmpty()) QCOMPARE(initial, expected_filter);
    });
    timer.start(0);
    button->click();
    QVERIFY(opened);
}

template <typename Action>
void Answer(QMessageBox::StandardButton answer, const QString& expected_text, Action action) {
    QTimer timer;
    int prompts = 0;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) return;
        ++prompts;
        auto* button = box->button(answer);
        if (!button) {
            box->reject();
            QFAIL("Unexpected prompt");
        }
        const auto text = box->text();
        const auto buttons = box->standardButtons();
        button->click();
        QVERIFY2(text.contains(expected_text), qPrintable(text));
        if (answer == QMessageBox::Ok) {
            QCOMPARE(buttons, QMessageBox::Ok);
        } else {
            QCOMPARE(buttons, QMessageBox::Yes | QMessageBox::No);
        }
    });
    timer.start(5);
    action();
    QCOMPARE(prompts, 1);
}

void CheckCodecs(QComboBox* combo, const std::vector<std::string>& expected) {
    QCOMPARE(combo->count(), static_cast<int>(expected.size()));
    for (int i = 0; i < combo->count(); ++i) {
        QCOMPARE(combo->itemText(i).toStdString(), expected[i]);
    }
}

}  // namespace

class TranscoderPageTest : public QObject {
    Q_OBJECT

    static void OpenClip(TranscoderPage& page, const QTemporaryDir& dir,
                         const QString& fixture = "h264_aac_25fps.mp4") {
        QVERIFY(dir.isValid());
        const auto source = dir.filePath("clip.v2.mp4");
        QVERIFY(QFile::copy(QStringLiteral(MVP_TEST_MEDIA_DIR "/") + fixture, source));
        page.show();
        QVERIFY(!page.start_cancel_btn_->isEnabled());
        Pick(page.browse_source_btn_, source);
        QCOMPARE(page.source_path_edit_->text(), source);
        QCOMPARE(page.output_path_edit_->text(), dir.filePath("clip.v2_transcoded.mp4"));
        QVERIFY(page.start_cancel_btn_->isEnabled());
    }

    static void CheckControls(const TranscoderPage& page, bool running) {
        QCOMPARE(page.running_, running);
        QCOMPARE(page.start_cancel_btn_->text(),
                 running ? QStringLiteral("取消") : QStringLiteral("开始转码"));
        QVERIFY(page.start_cancel_btn_->isEnabled());
        QCOMPARE(page.browse_source_btn_->isEnabled(), !running);
        QCOMPARE(page.browse_output_btn_->isEnabled(), !running);
        for (auto* combo : page.findChildren<QComboBox*>()) QCOMPARE(combo->isEnabled(), !running);
        for (auto* spin : page.findChildren<QSpinBox*>()) QCOMPARE(spin->isEnabled(), !running);
    }

  private slots:
    void saveAsAndContainerChanges() {
        QTemporaryDir dir;
        TranscoderPage page;
        OpenClip(page, dir);
        page.container_combo_->setCurrentText("mkv");
        QCOMPARE(page.output_path_edit_->text(), dir.filePath("clip.v2_transcoded.mkv"));
        Pick(page.browse_output_btn_, dir.filePath("custom.v3.mp4"), {}, "MKV (*.mkv)");
        QCOMPARE(page.container_combo_->currentText(), "mp4");
        page.container_combo_->setCurrentText("mkv");
        QCOMPARE(page.output_path_edit_->text(), dir.filePath("custom.v3.mkv"));

        page.container_combo_->setCurrentText("mp4");
        const auto mkv = mvp::ContainerProbe::Query("mkv");
        // The installed FFmpeg build can expose identical lists for both containers.
        page.video_encoder_combo_->addItem("unsupported");
        page.video_encoder_combo_->setCurrentText("unsupported");
        const auto audio = page.audio_encoder_combo_->currentText();
        Pick(page.browse_output_btn_, dir.filePath("movie.MKV"), {}, "MP4 (*.mp4)");
        QCOMPARE(page.output_path_edit_->text(), dir.filePath("movie.MKV"));
        QCOMPARE(page.container_combo_->currentText(), "mkv");
        CheckCodecs(page.video_encoder_combo_, mkv.video_codecs);
        CheckCodecs(page.audio_encoder_combo_, mkv.audio_codecs);
        QCOMPARE(page.BuildOptionsFromUi().video.codec_name, mkv.default_video_codec);
        QCOMPARE(page.BuildOptionsFromUi().audio.codec_name, audio.toStdString());

        page.container_combo_->setCurrentText("mp4");
        Pick(page.browse_output_btn_, dir.filePath("movie"), "MKV (*.mkv)", "MP4 (*.mp4)");
        QCOMPARE(page.output_path_edit_->text(), dir.filePath("movie.mkv"));
        const auto options = page.BuildOptionsFromUi();
        Answer(QMessageBox::Ok, "MP4 或 MKV", [&] {
            Pick(page.browse_output_btn_, dir.filePath("movie.avi"), {}, "MKV (*.mkv)");
        });
        Pick(page.browse_output_btn_, {}, {}, "MKV (*.mkv)");
        Pick(page.browse_source_btn_, {});
        QCOMPARE(page.source_path_edit_->text(), dir.filePath("clip.v2.mp4"));
        QCOMPARE(page.output_path_edit_->text(), dir.filePath("movie.mkv"));
        QCOMPARE(page.container_combo_->currentText(), "mkv");
        QCOMPARE(page.BuildOptionsFromUi().video.codec_name, options.video.codec_name);
        QCOMPARE(page.BuildOptionsFromUi().audio.codec_name, options.audio.codec_name);
    }

    void rejectsSourceAndHardLinkWithoutOfferingOverwrite() {
        QTemporaryDir dir;
        TranscoderPage page;
        OpenClip(page, dir);
        const auto source = page.source_path_edit_->text();
        const auto original = ReadFile(source);
        QVERIFY(!original.isEmpty());
        const auto alias = dir.filePath("alias.mp4");
        std::error_code error;
        std::filesystem::create_hard_link(QFileInfo(source).filesystemFilePath(),
                                          QFileInfo(alias).filesystemFilePath(), error);
        QVERIFY2(!error, error.message().c_str());
        for (const auto& target : {source, alias}) {
            Pick(page.browse_output_btn_, target);
            Answer(QMessageBox::Ok, "同一文件", [&] { page.start_cancel_btn_->click(); });
            QCOMPARE(page.run_id_, 0u);
            CheckControls(page, false);
            QCOMPARE(ReadFile(target), original);
        }
    }

    void overwriteCancelAndRapidRetryIgnoreStaleCallbacks() {
        QTemporaryDir dir;
        TranscoderPage page;
        OpenClip(page, dir, "long_30s.mp4");
        page.advanced_chevron_->click();
        const auto output = page.output_path_edit_->text();
        WriteSentinel(output);
        Answer(QMessageBox::No, output, [&] { page.start_cancel_btn_->click(); });
        QCOMPARE(page.run_id_, 0u);
        CheckControls(page, false);
        QCOMPARE(page.output_path_edit_->text(), output);
        QCOMPARE(ReadFile(output), "original");

        for (int attempt = 0; attempt < 2; ++attempt) {
            const auto previous = page.run_id_;
            Answer(QMessageBox::Yes, output, [&] { page.start_cancel_btn_->click(); });
            CheckControls(page, true);
            QCOMPARE(page.progress_bar_->value(), 0);
            QCOMPARE(ReadFile(output), "original");
            if (attempt == 0) {
                QTRY_VERIFY_WITH_TIMEOUT(page.progress_bar_->value() > 0, 10000);
                QVERIFY(page.running_);
                QCOMPARE(ReadFile(output), "original");
            } else {
                // Deliver both queued handlers from the cancelled run during its successor.
                bool delivered = false;
                QMetaObject::invokeMethod(
                    &page,
                    [&] {
                        delivered = true;
                        const auto current = page.progress_bar_->value();
                        page.HandleProgress(previous, 100);
                        page.HandleCompletion(previous, mvp::TranscodeResult::kSucceeded);
                        QCOMPARE(page.progress_bar_->value(), current);
                    },
                    Qt::QueuedConnection);
                QCoreApplication::sendPostedEvents(&page, QEvent::MetaCall);
                QVERIFY(delivered);
                CheckControls(page, true);
                QCOMPARE(page.status_label_->text(), QStringLiteral("转码中..."));
            }
            page.start_cancel_btn_->click();
            QVERIFY(!page.start_cancel_btn_->isEnabled());
            QTRY_VERIFY_WITH_TIMEOUT(!page.running_, 5000);
            CheckControls(page, false);
            QCOMPARE(page.status_label_->text(), QStringLiteral("已取消"));
            QVERIFY(page.progress_bar_->value() < 100);
            QCOMPARE(ReadFile(output), "original");
        }
    }

    void successThenSynchronousStartFailure() {
        QTemporaryDir dir;
        TranscoderPage page;
        OpenClip(page, dir);
        const auto output = dir.filePath("movie.MKV");
        Pick(page.browse_output_btn_, output);
        int final_updates = 0;
        bool intermediate = false;
        connect(
            page.progress_bar_, &QProgressBar::valueChanged, &page,
            [&](int value) {
                QCOMPARE(QThread::currentThread(), qApp->thread());
                if (value > 0 && value < 100) intermediate = true;
                if (value == 100) {
                    ++final_updates;
                    QVERIFY(page.running_);  // Final progress was delivered before completion.
                    QVERIFY(ReadFile(output).startsWith(QByteArray::fromHex("1a45dfa3")));
                    QCOMPARE(page.status_label_->text(), QStringLiteral("转码中..."));
                }
            },
            Qt::DirectConnection);
        page.start_cancel_btn_->click();
        QTRY_VERIFY_WITH_TIMEOUT(!page.running_, 30000);
        CheckControls(page, false);
        QVERIFY(intermediate);
        QCOMPARE(final_updates, 1);
        QCOMPARE(page.progress_bar_->value(), 100);
        QCOMPARE(page.status_label_->text(), QStringLiteral("转码成功"));

        const auto bad = dir.filePath("broken.mp4");
        WriteSentinel(bad);
        Pick(page.browse_source_btn_, bad);
        page.start_cancel_btn_->click();
        QCOMPARE(page.progress_bar_->value(), 0);
        QVERIFY(!page.status_label_->text().contains("成功"));
        QTRY_VERIFY_WITH_TIMEOUT(!page.running_, 5000);
        CheckControls(page, false);
        QVERIFY(page.status_label_->text().contains("失败"));
        QCOMPARE(page.progress_bar_->value(), 0);
        QCOMPARE(final_updates, 1);
        QVERIFY(!QFileInfo::exists(page.output_path_edit_->text()));
    }
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    TranscoderPageTest tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "transcoder_page_test.moc"
