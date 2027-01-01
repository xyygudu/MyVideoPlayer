#ifndef MVP_APP_HOVER_PREVIEW_LOADER_H_
#define MVP_APP_HOVER_PREVIEW_LOADER_H_

#include <QImage>
#include <QList>
#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QTimer>
#include <memory>
#include <optional>

/// Reads the pictures shown while the mouse moves along the progress bar.
///
/// One picture is read at a time. Requests arriving meanwhile replace each
/// other, so a fast mouse skips positions instead of building up a queue.
///
/// Threading: use from the GUI thread, where Loaded() is emitted. Files are
/// opened, read and closed on one background thread.
class HoverPreviewLoader : public QObject {
    Q_OBJECT

  public:
    explicit HoverPreviewLoader(QObject* parent = nullptr);
    /// Waits for the picture being read.
    ~HoverPreviewLoader() override;

    /// Switches to another video and opens it in the background.
    void SetVideo(const QString& path, bool hardware_decode);
    void Clear();

    /// Asks for the picture at `seconds`. Known ones are emitted before this
    /// returns.
    void Request(double seconds);

  signals:
    /// The picture at the requested position, or one from the way there while
    /// the mouse moves faster than pictures can be read. Null when the video
    /// has none.
    void Loaded(const QImage& picture);

  private:
    class Source;

    /// One keyframe and the positions known to show it.
    struct CachedPicture {
        double first_seconds;
        double last_seconds;
        double pts;
        QImage image;
    };

    void StartReading(double seconds);
    void OnRead(double seconds, double pts, const QImage& image);
    void Remember(double seconds, double pts, const QImage& image);
    const CachedPicture* FindCached(double seconds) const;
    /// Closes the file, which gives back the decoder's GPU memory. The next
    /// request opens it again.
    void CloseSource();

    std::shared_ptr<Source> source_;  // Null without a video
    bool reading_{false};
    std::optional<double> wanted_;  // Newest request that is not answered yet
    QList<CachedPicture> cache_;    // Oldest first
    QTimer idle_timer_;
    QThreadPool pool_;
};

#endif  // MVP_APP_HOVER_PREVIEW_LOADER_H_
