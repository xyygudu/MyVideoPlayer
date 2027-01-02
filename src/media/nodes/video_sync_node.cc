#include "nodes/video_sync_node.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include <spdlog/spdlog.h>

#include "graph/graph_command.h"
#include "graph/media_graph.h"
#include "sync/sync_constants.h"

namespace mvp::graph {
namespace {

// Video only serves as the reference when nothing better is offered: its
// pacing is driven by this node's own sleeps, not by an external device.
constexpr int kClockPriority = 10;

// Skipping stops for a frame after this long: when decoding is slow as well,
// every frame is late, and a late picture is better than a frozen one.
constexpr double kMaxStandstillSeconds = 0.5;

}  // namespace

VideoSyncNode::VideoSyncNode()
    : input_port_(std::make_unique<InputPort>(this)), output_port_(std::make_unique<OutputPort>(this)) {}

VideoSyncNode::~VideoSyncNode() { Stop(); }

ClockOffer VideoSyncNode::ProvideClock() { return {clock_, kClockPriority}; }

void VideoSyncNode::DeclareCaps() { RelayVideoFrameCaps(*input_port_, *output_port_); }

bool VideoSyncNode::Negotiate() {
    if (!input_port_->IsConnected()) {
        SPDLOG_ERROR("VideoSyncNode: input port not connected");
        return false;
    }
    const MediaFormat& fmt = input_port_->Format();
    if (!fmt.IsVideo()) {
        SPDLOG_ERROR("VideoSyncNode: input format is not video frames");
        return false;
    }
    const Rational& rate = fmt.AsVideo().frame_rate;
    if (rate.num > 0 && rate.den > 0) {
        video_fps_ = static_cast<double>(rate.num) / rate.den;
    }
    master_clock_ = graph_ ? graph_->MasterClock() : nullptr;
    output_port_->SetFormat(fmt);
    state_ = NodeState::kConfigured;
    return true;
}

bool VideoSyncNode::Prepare() {
    if (!input_port_->BindReadySignal(wake_)) {
        SPDLOG_ERROR("VideoSyncNode: no link to wait on");
        state_ = NodeState::kError;
        return false;
    }
    state_ = NodeState::kPrepared;
    return true;
}

bool VideoSyncNode::Start() {
    if (state_ != NodeState::kPrepared) {
        SPDLOG_ERROR("VideoSyncNode: Start called in invalid state {}", static_cast<int>(state_));
        return false;
    }
    running_ = true;
    paused_ = false;
    sync_thread_ = std::thread(&VideoSyncNode::SyncLoop, this);
    state_ = NodeState::kRunning;
    return true;
}

void VideoSyncNode::Stop() {
    running_ = false;
    wake_->Notify();
    if (sync_thread_.joinable()) {
        sync_thread_.join();
    }
    state_ = NodeState::kIdle;
}

void VideoSyncNode::Flush() {
    // Nothing to do here: the sync thread restarts its timeline itself when
    // the first frame of the new epoch arrives (see HandleBuffer).
}

void VideoSyncNode::OnCommand(const Command& cmd) {
    switch (cmd.type) {
        case CommandType::kSeek:
            // The graph bumped the epoch before dispatching the command.
            preview_epoch_.store(graph_ ? graph_->SeekEpoch() : 0);
            break;
        case CommandType::kRedraw:
        case CommandType::kResize:  // The sink, told first, resizes as the frame arrives.
            redraw_requested_.store(true);
            break;
        case CommandType::kEndOfStream:
            return;
    }
    wake_->Notify();
}

void VideoSyncNode::SetPaused(bool paused) {
    paused_.store(paused);
    if (!paused) {
        preview_epoch_.store(kNoPreview);
    }
    wake_->Notify();
}

void VideoSyncNode::SyncLoop() {
    Timeline timeline;
    while (running_.load(std::memory_order_relaxed)) {
        // Taken first: whatever happens after the checks below ends the wait.
        const LinkReadySignal::State wake = wake_->Snapshot();
        if (wake.aborted) {
            return;  // The graph is stopping
        }
        RedrawIfRequested();
        if (std::optional<MediaBuffer> buf = NextBuffer(timeline)) {
            HandleBuffer(std::move(*buf), timeline);
        } else {
            wake_->Wait(wake.generation);
        }
    }
}

std::optional<MediaBuffer> VideoSyncNode::NextBuffer(Timeline& timeline) {
    const bool paused = paused_.load();
    if (paused && preview_epoch_.load() == kNoPreview) {
        return std::nullopt;
    }
    if (timeline.pending) {
        std::optional<MediaBuffer> held = std::exchange(timeline.pending, std::nullopt);
        // Paused here means a seek preview is due, which makes it stale too.
        if (IsCurrentEpoch(held->serial()) && !paused) {
            return held;
        }
    }
    return input_port_->TryPull();  // Drops stale and malformed buffers.
}

void VideoSyncNode::HandleBuffer(MediaBuffer buf, Timeline& timeline) {
    if (HasFlag(buf.flags(), BufferFlags::kEos)) {
        if (timeline.skipped) {
            ShowNow(std::move(*timeline.skipped), timeline);  // The last picture stays on screen.
        }
        output_port_->Push(std::move(buf));
        return;
    }
    if (!buf.IsFrame()) {
        SPDLOG_WARN("VideoSyncNode: unexpected non-frame payload");
        return;
    }
    if (buf.serial() != timeline.serial) {
        timeline = Timeline{buf.serial()};  // New epoch: restart pacing.
    }
    if (paused_.load()) {
        SPDLOG_DEBUG("VideoSyncNode: step to pts={:.3f}", buf.timestamp().pts);
        ShowNow(std::move(buf), timeline);
    } else {
        ShowWhenDue(std::move(buf), timeline);
    }
}

void VideoSyncNode::ShowWhenDue(MediaBuffer buf, Timeline& timeline) {
    if (timeline.fresh) {
        // First frame of an epoch (start or seek): show it at once and anchor
        // the frame timer to it. Intervals measured against the previous
        // epoch are meaningless (ffplay resets frame_timer on serial change).
        // It is due now, though the effects may delay it: the next ones are
        // not to inherit that.
        frame_timer_ = Clock::Now();
        ShowNow(std::move(buf), timeline);
        return;
    }
    const double pts = buf.timestamp().pts;
    if (ShouldSkip(pts, timeline)) {
        SPDLOG_DEBUG("VideoSyncNode: skip pts={:.3f}, effects take {:.3f}s", pts, latency_);
        timeline.skipped = std::move(buf);
        return;
    }
    switch (WaitForSlot(ComputeDisplayDelay(pts, timeline) - latency_, buf.serial())) {
        case SlotWait::kReached:
            ShowNow(std::move(buf), timeline);
            break;
        case SlotWait::kPaused:
            timeline.pending = std::move(buf);  // Shown once playback resumes.
            break;
        case SlotWait::kAbandoned:
            break;  // Seek or stop: the frame is stale.
    }
}

bool VideoSyncNode::ShouldSkip(double pts, const Timeline& timeline) const {
    const double previous_pts = timeline.skipped ? timeline.skipped->timestamp().pts : timeline.last_pts;
    if (!FollowsMaster() || latency_ <= FrameInterval(pts, previous_pts)) {
        return false;  // If frames are late, then not because of the effects: skipping wins nothing.
    }
    const double lateness = master_clock_->Get() + latency_ - pts;
    return lateness > kSyncThresholdMin && lateness < kMaxFrameDuration &&
           Clock::Now() - timeline.last_display_time < kMaxStandstillSeconds;
}

VideoSyncNode::SlotWait VideoSyncNode::WaitForSlot(double delay, int serial) {
    const double deadline = Clock::Now() + delay;
    for (;;) {
        if (!running_.load(std::memory_order_relaxed) || !IsCurrentEpoch(serial)) {
            return SlotWait::kAbandoned;
        }
        if (paused_.load()) {
            return SlotWait::kPaused;
        }
        const double remaining = deadline - Clock::Now();
        if (remaining <= 0.0) {
            return SlotWait::kReached;
        }
        std::this_thread::sleep_for(std::chrono::duration<double>(std::min(remaining, kMaxSleepSeconds)));
        RedrawIfRequested();
    }
}

void VideoSyncNode::ShowNow(MediaBuffer buf, Timeline& timeline) {
    const int serial = buf.serial();
    if (!IsCurrentEpoch(serial)) {
        return;  // A seek landed while this frame waited for its slot.
    }
    const bool first_of_epoch = std::exchange(timeline.fresh, false);
    timeline.skipped.reset();
    shown_ = std::move(buf);
    PassOnShown();
    // Only now it is on screen, which is what the clock has to tell.
    timeline.last_pts = shown_.timestamp().pts;
    timeline.last_display_time = Clock::Now();
    clock_->Set(timeline.last_pts, serial);
    // Consume the paused-seek preview only if it belongs to this epoch: a
    // newer seek's preview stays pending, and a preview consumed while
    // playing cannot make a later pause advance one extra frame.
    int expected = serial;
    preview_epoch_.compare_exchange_strong(expected, kNoPreview);
    if (first_of_epoch && graph_) {
        // The epoch reached the screen (GStreamer ASYNC_DONE, mpv playback-restart).
        graph_->Bus().Post({GraphMessageType::kFirstFrame, this, serial, {}, timeline.last_pts});
    }
}

void VideoSyncNode::RedrawIfRequested() {
    if (redraw_requested_.exchange(false) && shown_.IsFrame()) {
        PassOnShown();
    }
}

void VideoSyncNode::PassOnShown() {
    // A reference of its own: effects that write in place copy the pixels first.
    MediaBuffer buf(MediaFrame(shown_.AsFrame().RawFrame()), shown_.timestamp(), shown_.flags());
    buf.set_serial(shown_.serial());
    const double start = Clock::Now();
    output_port_->Push(std::move(buf));
    latency_ = Clock::Now() - start;
}

bool VideoSyncNode::IsCurrentEpoch(int serial) const { return !graph_ || serial == graph_->SeekEpoch(); }

double VideoSyncNode::ComputeDisplayDelay(double pts, const Timeline& timeline) {
    return FollowsMaster() ? ComputeSlavedDelay(pts, timeline.last_pts) : ComputeFreeRunDelay(pts, timeline);
}

double VideoSyncNode::FrameInterval(double pts, double last_pts) const {
    const double interval = pts - last_pts;
    if (interval > kFrameDelayMin && interval <= kFrameDelayMax) {
        return interval;
    }
    return 1.0 / video_fps_;
}

double VideoSyncNode::ComputeSlavedDelay(double pts, double last_pts) {
    // 1. Duration of the frame on screen
    double delay = FrameInterval(pts, last_pts);

    // 2. Video clock (the frame on screen, extrapolated) vs master, exactly
    // like ffplay's compute_target_delay; 3. adaptive sync threshold
    const double diff = clock_->Get() - master_clock_->Get();
    const double sync_threshold = std::clamp(delay, kSyncThresholdMin, kSyncThresholdMax);

    // 4. Correct the delay unless the gap is a timestamp jump
    if (std::abs(diff) < kMaxFrameDuration) {
        if (diff <= -sync_threshold) {
            delay = std::max(0.0, delay + diff);  // Video behind: catch up
        } else if (diff >= sync_threshold && delay > kSyncThresholdMax) {
            delay = delay + diff;  // Long frames: wait out the lead at once
        } else if (diff >= sync_threshold) {
            delay = 2 * delay;  // Video ahead: repeat the current frame
        }
    }

    // 5. Accumulate to absolute timeline; 6. compute wall-clock wait
    frame_timer_ += delay;
    const double now = Clock::Now();
    const double actual_wait = frame_timer_ - now;

    // 7. Reset on large discontinuity
    if (actual_wait < -kMaxSleepSeconds) {
        frame_timer_ = now;
        return 0.0;
    }
    return std::max(actual_wait, 0.0);
}

double VideoSyncNode::ComputeFreeRunDelay(double pts, const Timeline& timeline) const {
    const double wait = timeline.last_display_time + FrameInterval(pts, timeline.last_pts) - Clock::Now();
    return wait > kFrameDelayMin ? wait : 0.0;
}

}  // namespace mvp::graph
