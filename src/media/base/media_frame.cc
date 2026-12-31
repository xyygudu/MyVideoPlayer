#include "base/media_frame.h"

#include <utility>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
}
#include <spdlog/spdlog.h>

namespace mvp {

MediaFrame::MediaFrame() = default;

MediaFrame::MediaFrame(const AVFrame* src) {
    if (!src) return;
    if (!frame_) {
        SPDLOG_ERROR("MediaFrame: cannot allocate frame descriptor");
        return;
    }
    const int result = av_frame_ref(frame_.get(), src);
    if (result < 0) {
        frame_.unref();
        SPDLOG_ERROR("MediaFrame: cannot reference frame: {}", AvErrorString(result));
    }
}

MediaFrame::~MediaFrame() = default;

MediaFrame::MediaFrame(MediaFrame&& other) noexcept = default;

MediaFrame& MediaFrame::operator=(MediaFrame&& other) noexcept = default;

bool MediaFrame::IsValid() const {
    return frame_.get() && frame_.get()->data[0];
}

int64_t MediaFrame::ByteSize() const {
    const AVFrame* frame = RawFrame();
    if (!frame) return 0;
    int64_t bytes = 0;
    for (const auto* buffer : frame->buf) {
        if (buffer) bytes += static_cast<int64_t>(buffer->size);
    }
    for (int i = 0; i < frame->nb_extended_buf; ++i) {
        bytes += static_cast<int64_t>(frame->extended_buf[i]->size);
    }
    return bytes;
}

bool MediaFrame::IsHardware() const {
    return frame_.get() && frame_->hw_frames_ctx != nullptr;
}

int MediaFrame::HwSwFormat() const {
    if (!frame_.get() || !frame_->hw_frames_ctx) return -1;
    const AVHWFramesContext* fctx =
        reinterpret_cast<const AVHWFramesContext*>(frame_->hw_frames_ctx->data);
    return fctx ? fctx->sw_format : -1;
}

MediaFrame TransferToSoftware(const MediaFrame& hw_frame) {
    const AVFrame* hw = hw_frame.RawFrame();
    if (!hw || !hw->hw_frames_ctx) return MediaFrame();
    MediaFrame sw;
    if (!sw.RawFrame() || av_hwframe_transfer_data(sw.RawFrame(), hw, 0) < 0) return MediaFrame();
    // The transfer copies pixels only; keep colorimetry etc. for presentation.
    if (av_frame_copy_props(sw.RawFrame(), hw) < 0) return MediaFrame();
    return sw;
}

AVFrame* MediaFrame::RawFrame() { return frame_.get(); }
const AVFrame* MediaFrame::RawFrame() const { return frame_.get(); }

int MediaFrame::width() const { return frame_.get() ? frame_->width : 0; }
int MediaFrame::height() const { return frame_.get() ? frame_->height : 0; }
int MediaFrame::format() const { return frame_.get() ? frame_->format : -1; }

const uint8_t* MediaFrame::PlaneData(int plane) const {
    return frame_.get() ? frame_->data[plane] : nullptr;
}
uint8_t* MediaFrame::PlaneData(int plane) {
    return frame_.get() ? frame_->data[plane] : nullptr;
}
int MediaFrame::PlaneLinesize(int plane) const {
    return frame_.get() ? frame_->linesize[plane] : 0;
}

MediaFrame MediaFrame::MakeWritable() && {
    if (IsValid() && av_frame_is_writable(frame_.get())) {
        return std::move(*this);
    }
    return std::as_const(*this).MakeWritable();
}

MediaFrame MediaFrame::MakeWritable() const& {
    if (!IsValid()) return MediaFrame();
    MediaFrame copy(RawFrame());
    if (!copy.IsValid()) return copy;
    const int result = av_frame_make_writable(copy.RawFrame());
    if (result < 0) {
        copy.frame_.unref();
        SPDLOG_ERROR("MediaFrame: cannot make frame writable: {}", AvErrorString(result));
    }
    return copy;
}

// --- MediaFramePool ---

namespace {
constexpr int kFramePoolAlign = 32;  // AVX2-friendly alignment for future SIMD reads
}  // namespace

MediaFramePool::~MediaFramePool() { av_buffer_pool_uninit(&pool_); }

MediaFramePool::MediaFramePool(MediaFramePool&& other) noexcept
    : pool_(other.pool_),
      width_(other.width_),
      height_(other.height_),
      format_(other.format_) {
    other.pool_ = nullptr;
    other.width_ = 0;
    other.height_ = 0;
    other.format_ = -1;
}

MediaFramePool& MediaFramePool::operator=(MediaFramePool&& other) noexcept {
    if (this != &other) {
        av_buffer_pool_uninit(&pool_);
        pool_ = other.pool_;
        width_ = other.width_;
        height_ = other.height_;
        format_ = other.format_;
        other.pool_ = nullptr;
        other.width_ = 0;
        other.height_ = 0;
        other.format_ = -1;
    }
    return *this;
}

MediaFrame MediaFramePool::Acquire(int width, int height, int format) {
    if (!pool_ || width != width_ || height != height_ || format != format_) {
        av_buffer_pool_uninit(&pool_);
        int size = av_image_get_buffer_size(static_cast<AVPixelFormat>(format), width, height,
                                            kFramePoolAlign);
        if (size < 0) return MediaFrame();
        pool_ = av_buffer_pool_init(static_cast<size_t>(size), nullptr);
        if (!pool_) return MediaFrame();
        width_ = width;
        height_ = height;
        format_ = format;
    }

    MediaFrame mf;
    AVFrame* frame = mf.frame_.get();
    if (!frame) return mf;
    AVBufferRef* buf = av_buffer_pool_get(pool_);
    if (!buf) return mf;
    frame->format = format;
    frame->width = width;
    frame->height = height;
    if (av_image_fill_arrays(frame->data, frame->linesize, buf->data,
                             static_cast<AVPixelFormat>(format), width, height,
                             kFramePoolAlign) < 0) {
        av_buffer_unref(&buf);
        return MediaFrame();
    }
    frame->buf[0] = buf;  // frame now owns this reference
    return mf;
}

}  // namespace mvp
