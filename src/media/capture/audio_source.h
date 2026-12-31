#ifndef MVP_CAPTURE_AUDIO_SOURCE_H_
#define MVP_CAPTURE_AUDIO_SOURCE_H_

#include <functional>
#include <memory>
#include <string>

#include "base/media_frame.h"
#include "mvp/capture_devices.h"

namespace mvp::capture {

/// Captures an audio endpoint: a microphone, or an output device through
/// loopback ("what you hear").
///
/// Threading: Open, Read and Close run on one thread (the capture thread).
class AudioSource {
  public:
    /// Transfers the frame to the consumer; it can outlive the device and callback.
    using FrameSink = std::function<void(MediaFrame frame, double age_seconds)>;

    enum class ReadStatus {
        kOk,
        kDefaultChanged,  // Windows has a new default device: Close() and Open() to follow it
        kLost,            // The device is gone (unplugged, disabled): try Open() again later
    };

    virtual ~AudioSource() = default;

    virtual bool Open() = 0;
    virtual void Close() = 0;
    virtual int SampleRate() const = 0;
    virtual int Channels() const = 0;
    virtual SampleFormat Format() const = 0;
    virtual std::string Description() const = 0;
    /// Hands every packet the device has buffered to `sink`, with how long
    /// ago its first sample was captured; negative when it is about to be
    /// heard (loopback gets the audio a little before the speakers).
    virtual ReadStatus Read(const FrameSink& sink) = 0;
};

/// An empty `device_id` captures the default device, whichever that is.
std::unique_ptr<AudioSource> CreateAudioSource(AudioDeviceKind kind, const std::string& device_id);

}  // namespace mvp::capture

#endif  // MVP_CAPTURE_AUDIO_SOURCE_H_
