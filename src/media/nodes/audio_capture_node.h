#ifndef MVP_NODES_AUDIO_CAPTURE_NODE_H_
#define MVP_NODES_AUDIO_CAPTURE_NODE_H_

#include <functional>
#include <memory>
#include <string>

#include "capture/audio_source.h"
#include "mvp/capture_devices.h"
#include "nodes/live_source_node.h"

namespace mvp::graph {

/// Captures an audio endpoint: an output device through loopback (what the
/// speakers/headphones play) or an input device (microphone). Frames keep
/// the device's own format; the mixer converts.
///
/// Each packet is stamped with the running time at which its first sample
/// was captured (the device's QPC timestamp), not when it was read.
///
/// The default device id ("") follows Windows to a new default at once, e.g.
/// when headphones are plugged in; frames may change format then. An
/// unplugged device is reopened every second. Meanwhile the stream just has
/// a gap, which the mixer fills with silence.
class AudioCaptureNode : public LiveSourceNode {
  public:
    using SourceFactory = std::function<std::unique_ptr<capture::AudioSource>()>;

    AudioCaptureNode(AudioDeviceKind kind, std::string device_id);
    /// Captures what `factory` creates instead of a device of this machine.
    AudioCaptureNode(AudioDeviceKind kind, SourceFactory factory);
    ~AudioCaptureNode() override;

    std::string Name() const override { return name_; }

  private:
    bool OpenDevice(MediaFormat* format) override;
    void CaptureStep() override;
    void CloseDevice() override;
    /// Hands everything the device buffered downstream.
    capture::AudioSource::ReadStatus ReadPackets();

    const SourceFactory factory_;
    const std::string name_;

    // Device thread only.
    std::unique_ptr<capture::AudioSource> source_;
    bool needs_open_{false};  // The device was closed: lost, or no longer the default
};

}  // namespace mvp::graph

#endif  // MVP_NODES_AUDIO_CAPTURE_NODE_H_
