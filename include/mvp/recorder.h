#ifndef MVP_RECORDER_H_
#define MVP_RECORDER_H_

#include <cstdint>
#include <functional>
#include <memory>

#include "mvp/export.h"
#include "mvp/record_options.h"

namespace mvp {

class RecordingWorker;

enum class RecorderState {
    kIdle,
    kPreparing,  // Opening the devices and the output
    kReady,      // Everything is open; waiting for Start()
    kRecording,
    kPaused,
    kStopping,  // Finalizing the file, or closing the devices of a cancelled recording
};

enum class RecordResult {
    kSucceeded,  // The file is complete
    kDiskFull,   // Stopped early because the disk was almost full; the file is complete
    kFailed,     // A device or the output failed (see the log); a partial file may remain
    kNotStarted, // The screen or the output cannot be opened (see the log); there is no file
    kCancelled,  // Given up on request; there is no file
};

enum class AudioSourceKind { kSystemAudio, kMicrophone };

struct RecordingStats {
    double elapsed_seconds{0.0};  // Recorded time, pauses excluded
    int64_t bytes_written{0};
    int64_t frames_captured{0};
    int64_t frames_dropped{0};       // Frame slots missed because capture fell behind
    float system_audio_level{0.0f};  // Peak since the previous Stats() call, 0..1 (after volume)
    float microphone_level{0.0f};
};

/// What a recording actually captures. An optional source (audio device,
/// camera) that cannot be opened is left out rather than failing the whole
/// recording; compare with the options to tell the user.
struct RecordingSources {
    bool system_audio{false};
    bool microphone{false};
    bool camera{false};
    bool gpu_processing{false};  // Whether the pictures stay on the GPU (see RecordOptions)
};

/// Screen recorder built on the graph architecture:
///   Screen ─┬─(camera overlay)─► Encoder(V) ─┐
///   System audio ─┬─► Mixer ─► Encoder(A) ───┴─► Mux ─► file
///   Microphone ───┘
///
/// Opening devices takes as long as their drivers do, up to seconds for a
/// camera, so it happens in the background and apart from the start: Prepare()
/// during a countdown, and Start() begins to record at once.
///
/// Threading: call the methods from one owner thread; none waits for a
/// device, except the destructor. The callbacks run on an internal thread and
/// must not block waiting for the owner thread. The completion callback may
/// destroy the Recorder or prepare a new recording.
class MVP_CORE_EXPORT Recorder {
  public:
    Recorder();
    /// Ends a recording without invoking the completion callback.
    ~Recorder();

    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    /// Opens every source and the output. The state callback reports kReady;
    /// whatever happens, one completion callback marks the end, once every
    /// device is free again. False while another recording is going on.
    bool Prepare(const RecordOptions& options);
    /// Records from now on; when still preparing, as soon as that is done.
    void Start();
    void Pause();
    void Resume();
    /// Ends the recording: sources stop, encoders drain and the file is
    /// finalized. One that has not begun is cancelled.
    void Stop();
    /// Gives the recording up, in whatever state, and leaves no file.
    void Cancel();

    RecorderState State() const;
    RecordingStats Stats() const;
    /// Valid from kReady until the next Prepare().
    RecordingSources Sources() const;
    /// Changes a source's volume from Prepare() on.
    void SetVolume(AudioSourceKind source, float volume);

    /// Reports kReady and kRecording; the owner causes the other states.
    using StateCallback = std::function<void(RecorderState state)>;
    using CompletionCallback = std::function<void(RecordResult result)>;
    // Set them while idle.
    void SetStateCallback(StateCallback cb);
    void SetCompletionCallback(CompletionCallback cb);

  private:
    std::unique_ptr<RecordingWorker> worker_;
};

}  // namespace mvp

#endif  // MVP_RECORDER_H_
