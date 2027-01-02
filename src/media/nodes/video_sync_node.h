#ifndef MVP_NODES_VIDEO_SYNC_NODE_H_
#define MVP_NODES_VIDEO_SYNC_NODE_H_

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "graph/link.h"
#include "graph/media_buffer.h"
#include "graph/node.h"
#include "graph/port.h"
#include "sync/clock.h"

namespace mvp::graph {

class MediaGraph;

/// Transform node: holds decoded video frames back until they are due against
/// the master clock, then passes them on for display.
///
/// - NodeType: kTransform (1 input, 1 output)
/// - ThreadingMode: kActive. Everything behind it (effects, VideoSinkNode) is
///   passive, so a frame is on screen once it has been passed on.
///
/// The frame passed on last is kept as it came in. kRedraw and kResize pass
/// it on once more, so a changed effect or window shows at once without
/// decoding anything (VLC's vout filters its `displayed.decoded` picture
/// again in the same way).
///
/// What the effects cost never shows as an offset to the audio: a frame is
/// passed on ahead of time by as long as the last one took to the screen
/// (VLC's render_delay). When that is longer than a frame lasts, the frames
/// that would come late are skipped before the effects waste time on them
/// (ffplay's frame_last_filter_delay). A sync behind the effects would know
/// too late.
///
/// Owns a video time base and offers it for master-clock arbitration; reads
/// the elected master back from the graph during Negotiate.
///
/// Thread safety: the timing state and the kept frame belong to the sync
/// thread. The control thread only touches atomics and the wake signal; a
/// seek is observed through the epoch of the frames pulled.
///
/// Bus messages: kFirstFrame once per epoch (the seek landed on screen).
class VideoSyncNode : public INode {
  public:
    VideoSyncNode();
    ~VideoSyncNode() override;

    // --- INode interface ---
    void DeclareCaps() override;
    bool Negotiate() override;
    bool Prepare() override;
    bool Start() override;
    void Stop() override;
    void Flush() override;
    void OnCommand(const Command& cmd) override;
    void SetPaused(bool paused) override;
    ClockOffer ProvideClock() override;

    std::vector<InputPort*> Inputs() override { return {input_port_.get()}; }
    std::vector<OutputPort*> Outputs() override { return {output_port_.get()}; }

    NodeType Type() const override { return NodeType::kTransform; }
    ThreadingMode Threading() const override { return ThreadingMode::kActive; }
    NodeState State() const override { return state_; }
    std::string Name() const override { return "VideoSyncNode"; }

    void Attach(MediaGraph* graph) override { graph_ = graph; }

  private:
    /// Timing state of the sync thread, restarted when a new seek epoch begins.
    struct Timeline {
        int serial{-1};    // Epoch the timing below belongs to
        bool fresh{true};  // Nothing shown in this epoch yet
        double last_pts{0.0};
        double last_display_time{0.0};
        std::optional<MediaBuffer> pending;  // Due frame held across a pause
        std::optional<MediaBuffer> skipped;  // The newest one, in case it is the last
    };

    enum class SlotWait { kReached, kPaused, kAbandoned };

    void SyncLoop();
    /// The next buffer to handle; nullopt when there is none or while paused.
    std::optional<MediaBuffer> NextBuffer(Timeline& timeline);
    void HandleBuffer(MediaBuffer buf, Timeline& timeline);
    void ShowWhenDue(MediaBuffer buf, Timeline& timeline);
    /// True when the effects cannot keep up and would finish this frame late.
    bool ShouldSkip(double pts, const Timeline& timeline) const;
    /// Sleeps until the frame is due, in slices so a seek, pause, stop or
    /// redraw is noticed within kMaxSleepSeconds.
    SlotWait WaitForSlot(double delay, int serial);
    /// Passes `buf` on unless a seek made it stale meanwhile.
    void ShowNow(MediaBuffer buf, Timeline& timeline);
    void RedrawIfRequested();
    void PassOnShown();
    bool IsCurrentEpoch(int serial) const;
    /// False when the video itself is the reference.
    bool FollowsMaster() const { return master_clock_ && master_clock_ != clock_.get(); }
    /// Seconds until the frame should be on screen.
    double ComputeDisplayDelay(double pts, const Timeline& timeline);
    double ComputeSlavedDelay(double pts, double last_pts);
    double ComputeFreeRunDelay(double pts, const Timeline& timeline) const;
    double FrameInterval(double pts, double last_pts) const;

    NodeState state_{NodeState::kIdle};
    MediaGraph* graph_{nullptr};

    std::unique_ptr<InputPort> input_port_;
    std::unique_ptr<OutputPort> output_port_;

    // Video time base, written by the sync thread on every frame shown.
    std::shared_ptr<mvp::Clock> clock_{std::make_shared<mvp::Clock>()};
    // Elected master; equal to clock_.get() when this node is the reference.
    IClock* master_clock_{nullptr};

    // Sync thread only
    double video_fps_{30.0};  // The default is for streams that do not tell
    double frame_timer_{0.0};
    double latency_{0.0};  // Seconds the last frame took from here to the screen
    MediaBuffer shown_;    // The frame passed on last, before any effect

    std::thread sync_thread_;
    // Ends the sync thread's wait for frames; commands use it too.
    std::shared_ptr<LinkReadySignal> wake_{std::make_shared<LinkReadySignal>()};
    std::atomic<bool> running_{false};
    std::atomic<bool> paused_{false};
    std::atomic<bool> redraw_requested_{false};
    // Seek epoch whose first frame is shown even while paused (ffplay steps
    // one frame after a paused seek). Tagged with the epoch so showing a
    // frame only consumes the preview it belongs to; kNoPreview when none.
    static constexpr int kNoPreview = -1;
    std::atomic<int> preview_epoch_{kNoPreview};
};

}  // namespace mvp::graph

#endif  // MVP_NODES_VIDEO_SYNC_NODE_H_
