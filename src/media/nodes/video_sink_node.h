#ifndef MVP_NODES_VIDEO_SINK_NODE_H_
#define MVP_NODES_VIDEO_SINK_NODE_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "graph/media_buffer.h"
#include "graph/node.h"
#include "graph/port.h"

namespace mvp {
class VideoRenderer;
}  // namespace mvp

namespace mvp::graph {

class MediaGraph;

/// Sink node: renders video frames to a window via SDL3 as they arrive.
///
/// - NodeType: kSink (1 input, no output)
/// - ThreadingMode: kPassive. When to show a frame is decided upstream: the
///   thread of VideoSyncNode is the render thread.
///
/// The VideoRenderer is created externally and passed in (non-owning), so
/// the facade manages the lifecycle of the SDL window.
///
/// Thread safety: the renderer belongs to the render thread; the control
/// thread only leaves a new window size in pending_size_. The displayed
/// frame is published under displayed_mutex_ for other threads (capture).
///
/// Bus messages: kEos, and kDeviceLost when the renderer lost its GPU device.
class VideoSinkNode : public INode {
  public:
    VideoSinkNode();
    ~VideoSinkNode() override;

    // --- INode interface ---
    void DeclareCaps() override;
    bool Negotiate() override;
    bool Prepare() override;
    bool Start() override;
    void Stop() override;
    void Flush() override {}
    void OnCommand(const Command& cmd) override;
    void Process(MediaBuffer input, OutputCallback emit) override;

    std::vector<InputPort*> Inputs() override { return {input_port_.get()}; }
    std::vector<OutputPort*> Outputs() override { return {}; }

    NodeType Type() const override { return NodeType::kSink; }
    ThreadingMode Threading() const override { return ThreadingMode::kPassive; }
    NodeState State() const override { return state_; }
    std::string Name() const override { return "VideoSinkNode"; }

    /// Set the graph reference for epoch checks and bus messages.
    void Attach(MediaGraph* graph) override { graph_ = graph; }

    // --- VideoSinkNode-specific ---

    /// Set the external VideoRenderer (must be valid for node lifetime).
    void SetRenderer(mvp::VideoRenderer* renderer) { renderer_ = renderer; }

    /// Pts of the frame on screen; false before the first one. Any thread.
    bool DisplayedPosition(double* pts) const;
    /// A new reference to the frame on screen (invalid before the first
    /// one) and its pts. Any thread.
    MediaFrame DisplayedFrame(double* pts) const;
    /// Frames put on screen, including redraws of the same one. Any thread.
    int64_t FramesPresented() const { return frames_presented_.load(std::memory_order_relaxed); }

  private:
    void ApplyPendingResize();
    void Present(MediaFrame frame, double pts, int serial);
    void ReportDeviceLost(int serial);
    void ReportEos(int serial);

    NodeState state_{NodeState::kIdle};
    std::unique_ptr<InputPort> input_port_;

    // External references (non-owning)
    mvp::VideoRenderer* renderer_{nullptr};
    MediaGraph* graph_{nullptr};

    // Written by the render thread only, which reads it without the lock.
    mutable std::mutex displayed_mutex_;
    MediaFrame displayed_frame_;
    double displayed_pts_{0.0};
    std::atomic<int64_t> frames_presented_{0};
    bool device_lost_reported_{false};  // Render thread only

    // Target window size packed as (width << 32) | height; 0 means none.
    // Packed so the render thread never reads a mismatched width/height pair.
    std::atomic<uint64_t> pending_size_{0};
};

}  // namespace mvp::graph

#endif  // MVP_NODES_VIDEO_SINK_NODE_H_
