#include "hover_preview_loader.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

#include "mvp/keyframe_reader.h"

namespace {

using namespace std::chrono_literals;

constexpr int kPictureWidth = 320;
constexpr int kMaxCachedPictures = 200;  // 46 MB at 320x180
// Decoding 4K holds over 500 MB of GPU memory, too much to keep for a mouse
// that may not come back. Opening again delays one picture by 0.2 s.
constexpr auto kIdleTimeout = 10s;

QImage ToImage(const mvp::CapturedFrame& frame) {
    if (frame.width == 0) {
        return {};
    }
    return QImage(frame.rgba.data(), frame.width, frame.height, frame.width * 4, QImage::Format_RGBA8888).copy();
}

}  // namespace

/// The video file. Only the background thread calls it.
class HoverPreviewLoader::Source {
  public:
    Source(const QString& path, bool hardware_decode) : path_(path.toStdString()) {
        options_.max_width = kPictureWidth;
        options_.hardware_decode = hardware_decode;
    }

    void Open() {
        if (reader_ || unreadable_) {
            return;
        }
        reader_ = mvp::KeyframeReader::Open(path_, options_);
        unreadable_ = !reader_;
    }

    void Close() { reader_.reset(); }

    mvp::CapturedFrame Read(double seconds) {
        Open();
        return reader_ ? reader_->ReadAt(seconds) : mvp::CapturedFrame{};
    }

  private:
    const std::string path_;
    mvp::KeyframeReader::Options options_;
    std::unique_ptr<mvp::KeyframeReader> reader_;
    bool unreadable_{false};  // Not worth another try, e.g. audio only
};

HoverPreviewLoader::HoverPreviewLoader(QObject* parent) : QObject(parent) {
    pool_.setMaxThreadCount(1);
    pool_.setThreadPriority(QThread::LowPriority);  // Playback comes first.
    idle_timer_.setSingleShot(true);
    idle_timer_.setInterval(kIdleTimeout);
    connect(&idle_timer_, &QTimer::timeout, this, &HoverPreviewLoader::CloseSource);
}

HoverPreviewLoader::~HoverPreviewLoader() {
    pool_.clear();
    pool_.waitForDone();
}

void HoverPreviewLoader::SetVideo(const QString& path, bool hardware_decode) {
    Clear();
    source_ = std::make_shared<Source>(path, hardware_decode);
    pool_.start([source = source_] { source->Open(); });
}

void HoverPreviewLoader::Clear() {
    idle_timer_.stop();
    CloseSource();
    source_.reset();
    reading_ = false;  // OnRead() ignores a result of the old source.
    wanted_.reset();
    cache_.clear();
}

void HoverPreviewLoader::CloseSource() {
    if (source_) {
        pool_.start([source = source_] { source->Close(); });
    }
}

void HoverPreviewLoader::Request(double seconds) {
    if (!source_) {
        return;
    }
    if (const CachedPicture* cached = FindCached(seconds)) {
        wanted_.reset();
        emit Loaded(cached->image);
        return;
    }
    wanted_ = seconds;
    if (!reading_) {
        StartReading(seconds);
    }
}

void HoverPreviewLoader::StartReading(double seconds) {
    reading_ = true;
    idle_timer_.start();
    pool_.start([this, source = source_, seconds] {
        const mvp::CapturedFrame frame = source->Read(seconds);
        const auto deliver = [this, source, seconds, pts = frame.pts, image = ToImage(frame)] {
            if (source == source_) {
                OnRead(seconds, pts, image);
            }
        };
        QMetaObject::invokeMethod(this, deliver, Qt::QueuedConnection);
    });
}

void HoverPreviewLoader::OnRead(double seconds, double pts, const QImage& image) {
    reading_ = false;
    Remember(seconds, pts, image);
    if (!wanted_) {
        return;  // The cache has answered a newer request meanwhile.
    }
    const double wanted = *wanted_;
    if (wanted != seconds) {
        emit Loaded(image);
    }
    Request(wanted);
}

void HoverPreviewLoader::Remember(double seconds, double pts, const QImage& image) {
    const auto known = std::find_if(cache_.begin(), cache_.end(),
                                    [&](const CachedPicture& cached) { return !image.isNull() && !cached.image.isNull() && cached.pts == pts; });
    if (known != cache_.end()) {
        known->first_seconds = std::min(known->first_seconds, seconds);
        known->last_seconds = std::max(known->last_seconds, seconds);
        return;
    }
    if (cache_.size() == kMaxCachedPictures) {
        cache_.removeFirst();
    }
    cache_.append({seconds, seconds, pts, image});
}

const HoverPreviewLoader::CachedPicture* HoverPreviewLoader::FindCached(double seconds) const {
    const auto found = std::find_if(cache_.cbegin(), cache_.cend(), [seconds](const CachedPicture& cached) {
        return cached.first_seconds <= seconds && seconds <= cached.last_seconds;
    });
    return found == cache_.cend() ? nullptr : &*found;
}
