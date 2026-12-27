#include "media_preview_loader.h"

#include "mvp/source_probe.h"
#include "mvp/video_thumbnail.h"

namespace {

MediaPreview ReadPreview(const QString& path, int picture_width) {
    const std::string file = path.toStdString();
    const mvp::SourceInfo info = mvp::SourceProbe::Probe(file);
    MediaPreview preview;
    preview.duration_seconds = info.duration;
    if (!info.audio_streams.empty()) {
        preview.audio_codec = QString::fromStdString(info.audio_streams.front().codec_name);
    }
    if (info.video_streams.empty()) {
        return preview;
    }
    const mvp::VideoStream& video = info.video_streams.front();
    preview.size = QSize(video.width, video.height);
    preview.video_codec = QString::fromStdString(video.codec_name);
    if (video.frame_rate_num > 0 && video.frame_rate_den > 0) {
        preview.frame_rate = static_cast<double>(video.frame_rate_num) / video.frame_rate_den;
    }
    const mvp::CapturedFrame frame = mvp::VideoThumbnail::Extract(file, picture_width);
    if (frame.width > 0) {
        preview.picture =
            QImage(frame.rgba.data(), frame.width, frame.height, frame.width * 4, QImage::Format_RGBA8888).copy();
    }
    return preview;
}

}  // namespace

MediaPreviewLoader::MediaPreviewLoader(int picture_width, QObject* parent)
    : QObject(parent), picture_width_(picture_width) {
    pool_.setMaxThreadCount(1);
}

MediaPreviewLoader::~MediaPreviewLoader() {
    pool_.clear();
    pool_.waitForDone();
}

void MediaPreviewLoader::Load(const QString& path) {
    pool_.start([this, path, width = picture_width_] {
        const MediaPreview preview = ReadPreview(path, width);
        QMetaObject::invokeMethod(this, [this, path, preview] { emit Loaded(path, preview); }, Qt::QueuedConnection);
    });
}
