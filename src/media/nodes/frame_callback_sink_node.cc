#include "nodes/frame_callback_sink_node.h"

#include <algorithm>
#include <optional>

#include <spdlog/spdlog.h>

namespace mvp::graph {

FrameCallbackSinkNode::FrameCallbackSinkNode(int max_width, Callback callback)
    : max_width_(std::max(16, max_width)),
      callback_(std::move(callback)),
      input_port_(std::make_unique<InputPort>(this)),
      converter_(RgbaScalePolicy::kPreview, [this](const MediaFrame& source, CapturedFrame* out) {
          return ScaleToRgba(source, *out);
      }) {}

FrameCallbackSinkNode::~FrameCallbackSinkNode() { Stop(); }

void FrameCallbackSinkNode::DeclareCaps() {
    input_port_->SetCaps(FormatCaps::VideoFrames());
}

bool FrameCallbackSinkNode::Negotiate() {
    if (!input_port_->IsConnected()) {
        SPDLOG_ERROR("FrameCallbackSinkNode: input not connected");
        return false;
    }
    if (!input_port_->Format().IsVideo()) {
        SPDLOG_ERROR("FrameCallbackSinkNode: input format is not decoded video");
        return false;
    }
    state_ = NodeState::kConfigured;
    return true;
}

bool FrameCallbackSinkNode::Prepare() {
    state_ = NodeState::kPrepared;
    return true;
}

bool FrameCallbackSinkNode::Start() {
    if (state_ != NodeState::kPrepared) {
        SPDLOG_ERROR("FrameCallbackSinkNode: Start called in invalid state {}", static_cast<int>(state_));
        return false;
    }
    running_ = true;
    thread_ = std::thread(&FrameCallbackSinkNode::DeliverLoop, this);
    state_ = NodeState::kRunning;
    return true;
}

void FrameCallbackSinkNode::Stop() {
    running_ = false;
    if (thread_.joinable()) {
        thread_.join();
    }
    converter_.Reset();
    state_ = NodeState::kIdle;
}

void FrameCallbackSinkNode::DeliverLoop() {
    CapturedFrame frame;
    while (running_.load(std::memory_order_relaxed)) {
        std::optional<MediaBuffer> buf = input_port_->Pull();
        if (!buf || HasFlag(buf->flags(), BufferFlags::kEos)) {
            return;
        }
        if (Convert(*buf, &frame) && callback_) {
            callback_(frame);
        }
    }
}

bool FrameCallbackSinkNode::Convert(const MediaBuffer& buf, CapturedFrame* out) {
    if (!buf.IsFrame() || !converter_.Convert(buf.AsFrame(), max_width_, out)) {
        return false;
    }
    out->pts = buf.timestamp().pts;
    return true;
}

int FrameCallbackSinkNode::ScaleToRgba(const MediaFrame& src, CapturedFrame& out) {
    return converter_.WriteRows(src, &out);
}

}  // namespace mvp::graph
