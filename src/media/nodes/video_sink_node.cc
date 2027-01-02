#include "nodes/video_sink_node.h"

#include <utility>

#include <spdlog/spdlog.h>

#include "graph/graph_command.h"
#include "graph/media_graph.h"
#include "video/video_renderer.h"

namespace mvp::graph {

VideoSinkNode::VideoSinkNode() : input_port_(std::make_unique<InputPort>(this)) {}

VideoSinkNode::~VideoSinkNode() = default;

void VideoSinkNode::DeclareCaps() {
    std::vector<PixelFormat> formats = {PixelFormat::kYUV420P, PixelFormat::kYUV422P,
                                        PixelFormat::kYUV444P, PixelFormat::kNV12,
                                        PixelFormat::kRGB32};
    // The renderer's backend decides whether hardware frames can be
    // presented zero-copy; without binding support the chain stays software.
    if (renderer_ && renderer_->BindableHardwareDomain() != PixelFormat::kUnknown) {
        formats.push_back(renderer_->BindableHardwareDomain());
    }
    input_port_->SetCaps(FormatCaps::VideoFrames(std::move(formats)));
}

bool VideoSinkNode::Negotiate() {
    if (!input_port_->IsConnected()) {
        SPDLOG_ERROR("VideoSinkNode: input port not connected");
        return false;
    }
    if (!input_port_->Format().IsVideo()) {
        SPDLOG_ERROR("VideoSinkNode: input format is not video");
        return false;
    }
    state_ = NodeState::kConfigured;
    return true;
}

bool VideoSinkNode::Prepare() {
    if (!renderer_) {
        SPDLOG_ERROR("VideoSinkNode: no renderer set");
        state_ = NodeState::kError;
        return false;
    }
    state_ = NodeState::kPrepared;
    return true;
}

bool VideoSinkNode::Start() {
    if (state_ != NodeState::kPrepared) {
        SPDLOG_ERROR("VideoSinkNode: Start called in invalid state {}", static_cast<int>(state_));
        return false;
    }
    state_ = NodeState::kRunning;
    return true;
}

void VideoSinkNode::Stop() { state_ = NodeState::kIdle; }

void VideoSinkNode::OnCommand(const Command& cmd) {
    if (cmd.type == CommandType::kResize) {
        // Called on the control thread: only stash the size for the render
        // thread, which VideoSyncNode makes redraw the frame on screen.
        const uint64_t packed = (static_cast<uint64_t>(cmd.width) << 32) | static_cast<uint32_t>(cmd.height);
        pending_size_.store(packed);
    }
}

void VideoSinkNode::Process(MediaBuffer input, OutputCallback /*emit*/) {
    if (HasFlag(input.flags(), BufferFlags::kEos)) {
        ReportEos(input.serial());
        return;
    }
    if (!input.IsFrame() || !input.IsValid()) {
        SPDLOG_WARN("VideoSinkNode: no frame to show");
        return;
    }
    ApplyPendingResize();
    Present(std::move(input.AsFrame()), input.timestamp().pts, input.serial());
}

void VideoSinkNode::ApplyPendingResize() {
    const uint64_t packed = pending_size_.exchange(0);
    if (packed == 0) {
        return;
    }
    const int width = static_cast<int>(packed >> 32);
    const int height = static_cast<int>(packed & 0xffffffffu);
    SPDLOG_DEBUG("VideoSinkNode: applying resize {}x{}", width, height);
    renderer_->Resize(width, height);
}

void VideoSinkNode::Present(MediaFrame frame, double pts, int serial) {
    {
        std::lock_guard lock(displayed_mutex_);
        displayed_frame_ = std::move(frame);
        displayed_pts_ = pts;
    }
    frames_presented_.fetch_add(1, std::memory_order_relaxed);
    renderer_->Render(displayed_frame_);
    if (!device_lost_reported_ && renderer_->DeviceLost()) {
        ReportDeviceLost(serial);
    }
}

void VideoSinkNode::ReportDeviceLost(int serial) {
    device_lost_reported_ = true;
    SPDLOG_ERROR("VideoSinkNode: GPU device lost, presentation stops until the pipeline is rebuilt");
    if (graph_) {
        graph_->Bus().Post({GraphMessageType::kDeviceLost, this, serial, "GPU device lost"});
    }
}

void VideoSinkNode::ReportEos(int serial) {
    // The last frame was presented before EOS arrived (frames stay ordered).
    if (graph_ && serial == graph_->SeekEpoch()) {
        graph_->Bus().Post({GraphMessageType::kEos, this, serial, {}});
    }
}

bool VideoSinkNode::DisplayedPosition(double* pts) const {
    std::lock_guard lock(displayed_mutex_);
    *pts = displayed_pts_;
    return displayed_frame_.IsValid();
}

MediaFrame VideoSinkNode::DisplayedFrame(double* pts) const {
    std::lock_guard lock(displayed_mutex_);
    *pts = displayed_pts_;
    return displayed_frame_.IsValid() ? MediaFrame(displayed_frame_.RawFrame()) : MediaFrame();
}

}  // namespace mvp::graph
