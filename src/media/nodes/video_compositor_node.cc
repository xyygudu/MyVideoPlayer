#include "nodes/video_compositor_node.h"

#include <algorithm>
#include <cmath>
#include <optional>

extern "C" {
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}
#include <spdlog/spdlog.h>

#include "gpu/gpu_device.h"
#include "graph/media_graph.h"
#include "video/pixel_ops.h"

namespace mvp::graph {
namespace {

constexpr double kOverlayTimeout = 1.0;  // Seconds without a new overlay frame before hiding it
constexpr int kMinOverlayWidth = 32;
constexpr int kOutlineThickness = 2;
constexpr uint32_t kOutlineColor = 0xFFFFFF;

int EvenFloor(double value) { return static_cast<int>(value) & ~1; }

pixel_ops::BgraImage ImageOf(MediaFrame& frame) {
    return {frame.PlaneData(0), frame.width(), frame.height(), frame.PlaneLinesize(0)};
}

bool IsBgra(const VideoFormat& format) {
    return format.pixel_format == PixelFormat::kRGB32 || format.hw_sw_format == PixelFormat::kRGB32;
}

}  // namespace

VideoCompositorNode::VideoCompositorNode(CameraOverlayOptions options)
    : options_(std::move(options)),
      main_input_(std::make_unique<InputPort>(this)),
      overlay_input_(std::make_unique<InputPort>(this)),
      output_port_(std::make_unique<OutputPort>(this)) {}

VideoCompositorNode::~VideoCompositorNode() { Stop(); }

void VideoCompositorNode::DeclareCaps() {
    overlay_input_->SetCaps(FormatCaps::VideoFrames({PixelFormat::kRGB32}));
    std::vector<PixelFormat> main_formats{PixelFormat::kRGB32};
    if (const gpu::GpuDevice* device = graph_ ? graph_->GpuDevice() : nullptr) {
        main_formats.push_back(device->Domain());
    }
    const FormatCaps caps = FormatCaps::VideoFrames(std::move(main_formats));
    main_input_->SetCaps(caps);
    output_port_->SetCaps(caps);
}

bool VideoCompositorNode::Negotiate() {
    if (!main_input_->IsConnected() || !overlay_input_->IsConnected()) {
        SPDLOG_ERROR("VideoCompositorNode: both inputs must be connected");
        return false;
    }
    const MediaFormat& main = main_input_->Format();
    if (!main.IsVideo() || !IsBgra(main.AsVideo())) {
        SPDLOG_ERROR("VideoCompositorNode: the main input is not BGRA video");
        return false;
    }
    const MediaFormat& overlay = overlay_input_->Format();
    if (!overlay.IsVideo() || overlay.AsVideo().pixel_format != PixelFormat::kRGB32) {
        SPDLOG_ERROR("VideoCompositorNode: the overlay input is not software BGRA video");
        return false;
    }
    canvas_width_ = main.AsVideo().width;
    canvas_height_ = main.AsVideo().height;
    output_port_->SetFormat(main);
    state_ = NodeState::kConfigured;
    return true;
}

bool VideoCompositorNode::Prepare() {
    overlay_ = MediaFrame();
    overlay_ended_ = false;
    state_ = NodeState::kPrepared;
    return true;
}

bool VideoCompositorNode::Start() {
    if (state_ != NodeState::kPrepared) {
        SPDLOG_ERROR("VideoCompositorNode: Start called in invalid state {}", static_cast<int>(state_));
        return false;
    }
    running_ = true;
    thread_ = std::thread(&VideoCompositorNode::ComposeLoop, this);
    state_ = NodeState::kRunning;
    return true;
}

void VideoCompositorNode::Stop() {
    running_ = false;
    if (thread_.joinable()) {
        thread_.join();
    }
    sws_freeContext(sws_);
    sws_ = nullptr;
    state_ = NodeState::kIdle;
}

void VideoCompositorNode::ComposeLoop() {
    while (running_.load(std::memory_order_relaxed)) {
        std::optional<MediaBuffer> buf = main_input_->Pull();
        if (!buf) {
            return;  // Link aborted: the graph is stopping
        }
        if (HasFlag(buf->flags(), BufferFlags::kEos)) {
            output_port_->Push(std::move(*buf));
            return;
        }
        if (!buf->IsFrame()) {
            continue;
        }
        DrainOverlay();
        // A failed copy leaves the original in the buffer: skip just this overlay.
        MediaFrame canvas = std::move(buf->AsFrame()).MakeWritable();
        if (canvas.IsValid()) {
            DrawOverlay(canvas, buf->timestamp().pts);
            buf->AsFrame() = std::move(canvas);
        }
        if (!output_port_->Push(std::move(*buf))) {
            return;
        }
    }
}

void VideoCompositorNode::DrainOverlay() {
    std::optional<MediaBuffer> newest;
    while (!overlay_ended_) {
        std::optional<MediaBuffer> buf = overlay_input_->TryPull();
        if (!buf) {
            break;
        }
        if (HasFlag(buf->flags(), BufferFlags::kEos)) {
            overlay_ended_ = true;
        } else if (buf->IsFrame()) {
            newest = std::move(buf);
        }
    }
    if (newest) {
        PrepareOverlay(newest->AsFrame());
        overlay_pts_ = newest->timestamp().pts;
    }
}

VideoCompositorNode::Placement VideoCompositorNode::PlaceOverlay(int source_width, int source_height) const {
    Placement place;
    const int max_width = canvas_width_ & ~1;
    place.width = std::clamp(EvenFloor(canvas_width_ * options_.width_ratio), std::min(kMinOverlayWidth, max_width),
                             max_width);
    place.height = std::min(EvenFloor(static_cast<double>(place.width) * source_height / source_width),
                            canvas_height_ & ~1);
    const int margin = std::max(8, canvas_width_ / 50);
    const bool left = options_.corner == OverlayCorner::kTopLeft || options_.corner == OverlayCorner::kBottomLeft;
    const bool top = options_.corner == OverlayCorner::kTopLeft || options_.corner == OverlayCorner::kTopRight;
    place.x = left ? margin : canvas_width_ - place.width - margin;
    place.y = top ? margin : canvas_height_ - place.height - margin;
    return place;
}

void VideoCompositorNode::PrepareOverlay(const MediaFrame& source) {
    const Placement place = PlaceOverlay(source.width(), source.height());
    if (place.width <= 0 || place.height <= 0) {
        return;
    }
    sws_ = sws_getCachedContext(sws_, source.width(), source.height(), AV_PIX_FMT_BGRA, place.width, place.height,
                                AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
    MediaFrame scaled = sws_ ? scaled_pool_.Acquire(place.width, place.height, AV_PIX_FMT_BGRA) : MediaFrame();
    MediaFrame framed = overlay_pool_.Acquire(place.width + 2 * kOutlineThickness,
                                              place.height + 2 * kOutlineThickness, AV_PIX_FMT_BGRA);
    if (!scaled.IsValid() || !framed.IsValid()) {
        SPDLOG_WARN("VideoCompositorNode: cannot scale the overlay");
        return;
    }
    const AVFrame* src = source.RawFrame();
    AVFrame* dst = scaled.RawFrame();
    sws_scale(sws_, src->data, src->linesize, 0, source.height(), dst->data, dst->linesize);
    const pixel_ops::BgraImage image = ImageOf(framed);
    pixel_ops::BlitBgra(scaled.PlaneData(0), scaled.PlaneLinesize(0), place.width, place.height, image,
                        kOutlineThickness, kOutlineThickness, options_.mirror);
    pixel_ops::OutlineRectBgra(image, 0, 0, image.width, image.height, kOutlineThickness, kOutlineColor);
    overlay_ = std::move(framed);
    overlay_x_ = place.x - kOutlineThickness;
    overlay_y_ = place.y - kOutlineThickness;
}

void VideoCompositorNode::DrawOverlay(MediaFrame& canvas, double pts) {
    if (!overlay_.IsValid() || pts - overlay_pts_ > kOverlayTimeout) {
        return;
    }
    if (canvas.IsHardware()) {
        graph_->GpuDevice()->WritePixels(overlay_, overlay_x_, overlay_y_, &canvas);
        return;
    }
    pixel_ops::BlitBgra(overlay_.PlaneData(0), overlay_.PlaneLinesize(0), overlay_.width(), overlay_.height(),
                        ImageOf(canvas), overlay_x_, overlay_y_, /*mirror=*/false);
}

}  // namespace mvp::graph
