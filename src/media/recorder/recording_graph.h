#ifndef MVP_RECORDER_RECORDING_GRAPH_H_
#define MVP_RECORDER_RECORDING_GRAPH_H_

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "capture/audio_source.h"
#include "capture/camera_source.h"
#include "graph/media_graph.h"
#include "graph/message_bus.h"
#include "mvp/record_options.h"
#include "mvp/recorder.h"

namespace mvp {

namespace graph {
class AudioCaptureNode;
class AudioMixerNode;
class CameraCaptureNode;
class MuxNode;
class ScreenCaptureNode;
}  // namespace graph

/// Creates the devices a recording captures besides the screen. Tests replace
/// them with slow or broken ones.
struct CaptureDeviceFactory {
    std::function<std::unique_ptr<capture::AudioSource>(AudioDeviceKind, const std::string&)> audio{
        capture::CreateAudioSource};
    std::function<std::unique_ptr<capture::CameraSource>(const std::string&)> camera{capture::CreateCameraSource};
};

/// The media graph of one recording (drawn at mvp::Recorder), opened with
/// what this machine can do: on the GPU or else in system memory, and without
/// the optional sources that cannot be opened.
///
/// Threading: Open() may run on any thread. The caller serializes the other
/// control methods; Stats(), Sources() and SetVolume() may run beside them.
class RecordingGraph {
  public:
    /// Opens the devices and creates the file; takes as long as the drivers
    /// do. Null when the screen or the output cannot be opened, or once
    /// `cancelled` is seen between two attempts.
    static std::unique_ptr<RecordingGraph> Open(const RecordOptions& options, const CaptureDeviceFactory& devices,
                                                const std::atomic<bool>& cancelled);
    ~RecordingGraph() { Stop(); }

    RecordingGraph(const RecordingGraph&) = delete;
    RecordingGraph& operator=(const RecordingGraph&) = delete;

    /// The first moment recorded is now, however long ago Open() was.
    bool Start() { return graph_->Start(); }
    void SetPaused(bool paused) { graph_->SetPaused(paused); }
    /// Sources end their streams and encoders drain; IsFileComplete() tells
    /// which message on Bus() is the end of it.
    void End();
    /// Joins every thread. A file that was not finished gets what is there.
    void Stop();
    /// After Stop(): nothing worth keeping was recorded.
    void RemoveFile() const;

    graph::MessageBus& Bus() { return graph_->Bus(); }
    bool IsFileComplete(const graph::GraphMessage& message) const;

    RecordingSources Sources() const;
    /// The levels are peaks since the previous call.
    RecordingStats Stats() const;
    void SetVolume(AudioSourceKind source, float volume);

  private:
    // Nodes the methods talk to; owned by graph_.
    struct Nodes {
        graph::ScreenCaptureNode* screen{nullptr};
        graph::CameraCaptureNode* camera{nullptr};
        graph::AudioCaptureNode* system_audio{nullptr};
        graph::AudioCaptureNode* microphone{nullptr};
        graph::AudioMixerNode* mixer{nullptr};
        graph::MuxNode* mux{nullptr};
        int system_input{-1};  // Mixer inputs
        int microphone_input{-1};
    };

    RecordingGraph(const RecordOptions& options, const CaptureDeviceFactory& devices)
        : options_(options), devices_(devices) {}

    template <typename T, typename... Args>
    T* Add(Args&&... args) {
        return static_cast<T*>(graph_->AddNode(std::make_unique<T>(std::forward<Args>(args)...)));
    }

    bool OpenWithFallbacks(const std::atomic<bool>& cancelled);
    bool DropFailedOptionalSource();
    void Build(std::shared_ptr<gpu::GpuDevice> device);
    graph::OutputPort* AddVideoSource();
    graph::OutputPort* AddAudioMix();
    graph::AudioCaptureNode* AddAudioSource(AudioDeviceKind kind, const AudioCaptureOptions& options,
                                            int mixer_input);
    void AddEncoder(graph::OutputPort* from, EncodeParams params, int depth, graph::InputPort* to);
    double RunningTime() const;
    void FreezeElapsed();

    RecordOptions options_;  // Failed optional sources get disabled
    const CaptureDeviceFactory devices_;
    std::unique_ptr<graph::MediaGraph> graph_;
    Nodes nodes_;
    std::atomic<double> final_elapsed_{-1.0};  // Running time at the end; < 0 until then
};

}  // namespace mvp

#endif  // MVP_RECORDER_RECORDING_GRAPH_H_