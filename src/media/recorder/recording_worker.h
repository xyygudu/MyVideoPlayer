#ifndef MVP_RECORDER_RECORDING_WORKER_H_
#define MVP_RECORDER_RECORDING_WORKER_H_

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "mvp/recorder.h"
#include "recorder/recording_graph.h"

namespace mvp {

/// The implementation of Recorder: a thread per recording that opens the
/// graph, waits for Start(), watches the graph's bus and finally stops the
/// graph and reports, exactly once.
///
/// OBS starts its outputs the same way: obs_output_start() returns at once
/// and a signal tells when data flows.
class RecordingWorker {
  public:
    explicit RecordingWorker(CaptureDeviceFactory devices = {}) : devices_(std::move(devices)) {}
    ~RecordingWorker();

    RecordingWorker(const RecordingWorker&) = delete;
    RecordingWorker& operator=(const RecordingWorker&) = delete;

    // See Recorder.
    bool Prepare(const RecordOptions& options);
    void Start();
    void SetPaused(bool paused);
    void Stop();
    void Cancel();
    RecorderState State() const { return state_; }
    RecordingStats Stats() const;
    RecordingSources Sources() const;
    void SetVolume(AudioSourceKind source, float volume);
    void SetStateCallback(Recorder::StateCallback cb) { state_cb_ = std::move(cb); }
    void SetCompletionCallback(Recorder::CompletionCallback cb) { completion_cb_ = std::move(cb); }

  private:
    // --- Recording thread ---
    void Run(const RecordOptions& options);
    bool OpenGraph(const RecordOptions& options);
    /// False when cancelled first, or when the graph does not start.
    bool WaitAndStart();
    /// Until the file is complete or cannot be completed.
    RecordResult Watch(const RecordOptions& options);
    bool StopTimedOut();
    void Finish(RecordResult result);

    void CancelLocked();  // Caller holds mutex_
    void ApplyVolumes(RecordingGraph* graph);
    void JoinThread();

    const CaptureDeviceFactory devices_;
    Recorder::StateCallback state_cb_;
    Recorder::CompletionCallback completion_cb_;
    std::thread thread_;

    // Created and stopped by the recording thread, which publishes it as
    // open_graph_ once it is open. It stays, for its statistics, until the
    // owner takes it back with the next Prepare().
    std::unique_ptr<RecordingGraph> graph_;
    std::atomic<RecordingGraph*> open_graph_{nullptr};
    std::array<std::atomic<float>, 2> volumes_{};  // By AudioSourceKind; the owner writes

    // Guards the fields below and serializes control of the open graph
    // between the two threads. Not held while devices open or close.
    std::mutex mutex_;
    std::condition_variable changed_;
    bool busy_{false};  // The recording has yet to be reported
    bool start_requested_{false};
    std::chrono::steady_clock::time_point stop_deadline_;
    std::atomic<bool> cancelled_{false};  // Written under mutex_
    std::atomic<RecorderState> state_{RecorderState::kIdle};  // Written under mutex_
};

}  // namespace mvp

#endif  // MVP_RECORDER_RECORDING_WORKER_H_