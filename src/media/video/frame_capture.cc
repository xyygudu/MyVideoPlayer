#include "video/frame_capture.h"

#include <algorithm>
#include <utility>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}
#include <spdlog/spdlog.h>

#include "base/ffmpeg_utils.h"

namespace mvp {

namespace {

// libswscale assumes BT.601 limited range for YUV input unless told otherwise.
void ApplySourceColorimetry(SwsContext* sws, const AVFrame* f) {
    const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(f->format));
    if (!desc || (desc->flags & AV_PIX_FMT_FLAG_RGB)) {
        return;
    }
    const int* src_matrix = sws_getCoefficients(ResolvedColorspace(f));
    const int* dst_matrix = sws_getCoefficients(SWS_CS_DEFAULT);
    sws_setColorspaceDetails(sws, src_matrix, IsFullRangeFrame(f) ? 1 : 0, dst_matrix, 1, 0, 1 << 16, 1 << 16);
}

struct OutputSize {
    int width = 0;
    int height = 0;
};

OutputSize ScaledSize(RgbaScalePolicy policy, int src_width, int src_height, int max_width) {
    const double scale = std::min(1.0, static_cast<double>(max_width) / src_width);
    if (policy == RgbaScalePolicy::kPreview) {
        return {std::max(2, static_cast<int>(src_width * scale) & ~1),
                std::max(2, static_cast<int>(src_height * scale) & ~1)};
    }
    return {std::max(1, static_cast<int>(src_width * scale + 0.5)),
            std::max(1, static_cast<int>(src_height * scale + 0.5))};
}

int ScaleFlags(RgbaScalePolicy policy) {
    if (policy == RgbaScalePolicy::kPreview) {
        return SWS_BILINEAR;
    }
    return SWS_BICUBIC | SWS_FULL_CHR_H_INT | SWS_ACCURATE_RND;
}

}  // namespace

RgbaConverter::RgbaConverter(RgbaScalePolicy policy, ScaleHook scale_hook)
    : policy_(policy), scale_hook_(std::move(scale_hook)) {}

RgbaConverter::~RgbaConverter() { Reset(); }

RgbaConverter::RgbaConverter(RgbaConverter&& other) noexcept
    : policy_(other.policy_), scale_hook_(std::move(other.scale_hook_)), sws_(other.sws_) {
    other.sws_ = nullptr;
}

RgbaConverter& RgbaConverter::operator=(RgbaConverter&& other) noexcept {
    if (this != &other) {
        Reset();
        policy_ = other.policy_;
        scale_hook_ = std::move(other.scale_hook_);
        sws_ = other.sws_;
        other.sws_ = nullptr;
    }
    return *this;
}

void RgbaConverter::Reset() {
    sws_freeContext(sws_);
    sws_ = nullptr;
}

bool RgbaConverter::PrepareContext(const MediaFrame& source, int width, int height) {
    const AVFrame* src = source.RawFrame();
    sws_ = sws_getCachedContext(sws_, src->width, src->height, WithoutJpegRange(src->format), width, height,
                                AV_PIX_FMT_RGBA, ScaleFlags(policy_), nullptr, nullptr, nullptr);
    if (!sws_) {
        return false;
    }
    if (policy_ == RgbaScalePolicy::kSnapshot) {
        ApplySourceColorimetry(sws_, src);
    }
    return true;
}

int RgbaConverter::WriteRows(const MediaFrame& source, CapturedFrame* destination) {
    if (!sws_ || !destination || destination->rgba.empty() || !source.IsValid()) {
        return -1;
    }
    const AVFrame* src = source.RawFrame();
    uint8_t* dst[4] = {destination->rgba.data(), nullptr, nullptr, nullptr};
    const int dst_stride[4] = {destination->width * 4, 0, 0, 0};
    return sws_scale(sws_, src->data, src->linesize, 0, src->height, dst, dst_stride);
}

bool RgbaConverter::Convert(const MediaFrame& frame, int max_width, CapturedFrame* out) {
    if (!out || !frame.IsValid() || frame.IsHardware()) {
        return false;
    }
    const AVFrame* source = frame.RawFrame();
    if (!source || source->width <= 0 || source->height <= 0) {
        SPDLOG_WARN("RgbaConverter: no frame data to convert");
        return false;
    }
    const OutputSize size = ScaledSize(policy_, source->width, source->height, max_width);
    if (!PrepareContext(frame, size.width, size.height)) {
        SPDLOG_WARN("RgbaConverter: no conversion from pixel format {}", source->format);
        Reset();
        return false;
    }
    out->width = size.width;
    out->height = size.height;
    out->rgba.resize(static_cast<size_t>(size.width) * size.height * 4);
    const int rows = scale_hook_ ? scale_hook_(frame, out) : WriteRows(frame, out);
    if (rows == size.height) {
        return true;
    }
    SPDLOG_WARN("RgbaConverter: RGBA conversion returned {} (expected {} rows)", rows, size.height);
    // A short conversion can leave the scaler partway through an image.
    Reset();
    return false;
}

bool ConvertToRgba(const MediaFrame& frame, std::vector<uint8_t>* rgba) {
    CapturedFrame out;
    if (!ConvertToRgba(frame, frame.width(), &out)) {
        return false;
    }
    *rgba = std::move(out.rgba);
    return true;
}

bool ConvertToRgba(const MediaFrame& frame, int max_width, CapturedFrame* out) {
    MediaFrame downloaded;
    const MediaFrame* src = &frame;
    if (frame.IsHardware()) {
        downloaded = TransferToSoftware(frame);
        src = &downloaded;
    }
    if (!src->IsValid() || src->width() <= 0 || src->height() <= 0) {
        SPDLOG_WARN("ConvertToRgba: no frame data to convert");
        return false;
    }
    RgbaConverter converter(RgbaScalePolicy::kSnapshot);
    return converter.Convert(*src, max_width, out);
}

}  // namespace mvp
