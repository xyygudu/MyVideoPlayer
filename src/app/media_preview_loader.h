#ifndef MVP_APP_MEDIA_PREVIEW_LOADER_H_
#define MVP_APP_MEDIA_PREVIEW_LOADER_H_

#include <QImage>
#include <QObject>
#include <QSize>
#include <QString>
#include <QThreadPool>

/// What file lists show about a video. Without readable video the picture is
/// null and the size empty.
struct MediaPreview {
    QImage picture;
    double duration_seconds{0.0};
    QSize size;
    double frame_rate{0.0};
    QString video_codec;
    QString audio_codec;
};

/// Reads previews on a background thread, one file after another.
///
/// Threading: use from the GUI thread, where Loaded() is emitted. The worker
/// only touches its own copies and posts the result back.
class MediaPreviewLoader : public QObject {
    Q_OBJECT

  public:
    /// Pictures are at most `picture_width` pixels wide.
    explicit MediaPreviewLoader(int picture_width, QObject* parent = nullptr);
    /// Drops what is queued and waits for the file being read.
    ~MediaPreviewLoader() override;

    void Load(const QString& path);

  signals:
    void Loaded(const QString& path, const MediaPreview& preview);

  private:
    const int picture_width_;
    QThreadPool pool_;
};

#endif  // MVP_APP_MEDIA_PREVIEW_LOADER_H_
