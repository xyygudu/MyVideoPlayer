#include "recorder/recording_worker.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

#include <spdlog/spdlog.h>

#include "graph/message_bus.h"

namespace mvp {
namespace {

constexpr auto kEventPoll = std::chrono::milliseconds(250);
// Draining encoders and finalizing the file takes well under a second.
constexpr auto kStopTimeout = std::chrono::seconds(15);
constexpr auto kDiskCheckInterval = std::chrono::seconds(1);

const char* ResultName(RecordResult result) {
    switch (result) {
        case RecordResult::kSucceeded:
            return "succeeded";
        case RecordResult::kDiskFull:
            return "stopped early: the disk is almost full";
        case RecordResult::kFailed:
            return "failed";
        case RecordResult::kNotStarted:
            return "could not start";
        case RecordResult::kCancelled:
            return "cancelled";
    }
    return "?";
}

// Unknown (e.g. a path without a folder on some network drives) counts as enough.
bool HasFreeSpace(const std::string& output_path, int64_t min_free_bytes) {
    std::error_code error;
    const auto folder = std::filesystem::absolute(std::filesystem::u8path(output_path), error).parent_path();
    const auto space = std::filesystem::space(folder, error);
    return error || static_cast<int64_t>(space.available) >= min_free_bytes;
}

}  // namespace

RecordingWorker::~RecordingWorker() {
    {
        std::lock_guard lock(mutex_);
        busy_ = false;  // Destruction reports nothing (unless already in flight).
        if (state_ == RecorderState::kPreparing || state_ == RecorderState::kReady) {
            CancelLocked();
        } else if (RecordingGraph* graph = open_graph_) {
            graph->Bus().Shutdown();  // The muxer still writes a trailer: the file stays playable.
        }
    }
    JoinThread();
}

bool RecordingWorker::Prepare(const RecordOptions& options) {
    {
        std::lock_guard lock(mutex_);
        if (busy_) {
            SPDLOG_ERROR("Recorder: Prepare() during a recording, ignored");
            return false;
        }
        busy_ = true;
        start_requested_ = false;
        cancelled_ = false;
        state_ = RecorderState::kPreparing;
    }
    JoinThread();  // The previous recording's, already done.
    open_graph_ = nullptr;
    SetVolume(AudioSourceKind::kSystemAudio, options.system_audio.volume);
    SetVolume(AudioSourceKind::kMicrophone, options.microphone.volume);
    thread_ = std::thread(&RecordingWorker::Run, this, options);
    return true;
}

void RecordingWorker::Start() {
    {
        std::lock_guard lock(mutex_);
        start_requested_ = true;
    }
    changed_.notify_all();
}

void RecordingWorker::SetPaused(bool paused) {
    std::lock_guard lock(mutex_);
    if (state_ != (paused ? RecorderState::kRecording : RecorderState::kPaused)) {
        return;
    }
    // Every clock stops, so the paused time is cut out of the recording.
    graph_->SetPaused(paused);
    state_ = paused ? RecorderState::kPaused : RecorderState::kRecording;
    SPDLOG_INFO("Recorder: {}", paused ? "paused" : "resumed");
}

void RecordingWorker::Stop() {
    std::lock_guard lock(mutex_);
    if (state_ == RecorderState::kPreparing || state_ == RecorderState::kReady) {
        CancelLocked();
    } else if (state_ == RecorderState::kRecording || state_ == RecorderState::kPaused) {
        stop_deadline_ = std::chrono::steady_clock::now() + kStopTimeout;
        state_ = RecorderState::kStopping;
        graph_->End();  // Watch() sees the muxer finish.
    }
}

void RecordingWorker::Cancel() {
    std::lock_guard lock(mutex_);
    if (busy_) {
        CancelLocked();
    }
}

void RecordingWorker::CancelLocked() {
    cancelled_ = true;
    state_ = RecorderState::kStopping;
    changed_.notify_all();  // Ends WaitAndStart()...
    if (RecordingGraph* graph = open_graph_) {
        graph->Bus().Shutdown();  // ...or Watch().
    }
}

RecordingStats RecordingWorker::Stats() const {
    const RecordingGraph* graph = open_graph_;
    return graph ? graph->Stats() : RecordingStats{};
}

RecordingSources RecordingWorker::Sources() const {
    const RecordingGraph* graph = open_graph_;
    return graph ? graph->Sources() : RecordingSources{};
}

void RecordingWorker::SetVolume(AudioSourceKind source, float volume) {
    volumes_[static_cast<size_t>(source)] = volume;
    // Not open yet: OpenGraph() applies it. When it opens right now, both do.
    if (RecordingGraph* graph = open_graph_) {
        graph->SetVolume(source, volume);
    }
}

void RecordingWorker::ApplyVolumes(RecordingGraph* graph) {
    for (const AudioSourceKind source : {AudioSourceKind::kSystemAudio, AudioSourceKind::kMicrophone}) {
        graph->SetVolume(source, volumes_[static_cast<size_t>(source)]);
    }
}

void RecordingWorker::JoinThread() {
    if (!thread_.joinable()) {
        return;
    }
    if (thread_.get_id() == std::this_thread::get_id()) {
        // From inside the completion callback: the thread returns right after
        // it without touching *this again, so it can simply be released.
        thread_.detach();
        return;
    }
    thread_.join();
}

// Returns right after Finish(): its callback can destroy *this.
void RecordingWorker::Run(const RecordOptions& options) {
    RecordResult result = RecordResult::kNotStarted;
    if (OpenGraph(options) && WaitAndStart()) {
        const RecordingSources sources = Sources();
        SPDLOG_INFO("Recorder: recording to '{}' (system audio {}, microphone {}, camera {})", options.output_path,
                    sources.system_audio, sources.microphone, sources.camera);
        if (state_cb_) {
            state_cb_(RecorderState::kRecording);
        }
        result = Watch(options);
    }
    Finish(result);
}

bool RecordingWorker::OpenGraph(const RecordOptions& options) {
    graph_.reset();  // The previous recording's
    if (!HasFreeSpace(options.output_path, options.min_free_bytes)) {
        SPDLOG_ERROR("Recorder: not enough disk space for '{}'", options.output_path);
        return false;
    }
    const auto begin = std::chrono::steady_clock::now();
    graph_ = RecordingGraph::Open(options, devices_, cancelled_);
    if (!graph_) {
        return false;
    }
    {
        std::lock_guard lock(mutex_);
        open_graph_ = graph_.get();
        if (cancelled_) {
            return false;
        }
        state_ = RecorderState::kReady;
    }
    ApplyVolumes(graph_.get());
    SPDLOG_INFO("Recorder: ready after {:.0f} ms",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
    if (state_cb_) {
        state_cb_(RecorderState::kReady);
    }
    return true;
}

bool RecordingWorker::WaitAndStart() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [this] { return start_requested_ || cancelled_; });
    if (cancelled_ || !graph_->Start()) {
        return false;
    }
    state_ = RecorderState::kRecording;
    return true;
}

RecordResult RecordingWorker::Watch(const RecordOptions& options) {
    graph::MessageBus& bus = graph_->Bus();
    bool disk_full = false;
    auto next_disk_check = std::chrono::steady_clock::now() + kDiskCheckInterval;
    for (;;) {
        const std::optional<graph::GraphMessage> message = bus.WaitFor(kEventPoll);
        if (message && message->type == graph::GraphMessageType::kError) {
            SPDLOG_ERROR("Recorder: {} reported: {}", message->source ? message->source->Name() : "graph",
                         message->detail);
            return RecordResult::kFailed;
        }
        if (message && graph_->IsFileComplete(*message)) {
            return disk_full ? RecordResult::kDiskFull : RecordResult::kSucceeded;
        }
        if (!message && bus.IsShutDown()) {
            return RecordResult::kFailed;  // Cancelled, or being destroyed: nobody is told
        }
        if (StopTimedOut()) {
            SPDLOG_ERROR("Recorder: the recording did not finish in time, aborting it");
            return RecordResult::kFailed;
        }
        const auto now = std::chrono::steady_clock::now();
        if (disk_full || now < next_disk_check) {
            continue;
        }
        next_disk_check = now + kDiskCheckInterval;
        if (!HasFreeSpace(options.output_path, options.min_free_bytes)) {
            SPDLOG_WARN("Recorder: less than {} MB of disk space left, stopping", options.min_free_bytes >> 20);
            disk_full = true;
            Stop();
        }
    }
}

bool RecordingWorker::StopTimedOut() {
    std::lock_guard lock(mutex_);
    return state_ == RecorderState::kStopping && std::chrono::steady_clock::now() > stop_deadline_;
}

void RecordingWorker::Finish(RecordResult result) {
    {
        std::lock_guard lock(mutex_);
        state_ = RecorderState::kStopping;  // The owner leaves the graph alone from here on.
    }
    if (graph_) {
        graph_->Stop();  // An unfinished file gets what there is, so it plays.
    }
    Recorder::CompletionCallback notify;  // A copy: the callback may destroy *this.
    {
        std::lock_guard lock(mutex_);
        if (cancelled_) {
            result = RecordResult::kCancelled;
        }
        if (graph_ && (result == RecordResult::kCancelled || result == RecordResult::kNotStarted)) {
            graph_->RemoveFile();
        }
        state_ = RecorderState::kIdle;
        if (std::exchange(busy_, false)) {
            notify = completion_cb_;
        }
    }
    SPDLOG_INFO("Recorder: recording {}", ResultName(result));
    if (notify) {
        notify(result);
    }
}

}  // namespace mvp