#ifndef MVP_PROBE_KEYFRAME_DECODER_H_
#define MVP_PROBE_KEYFRAME_DECODER_H_

#include <cstdint>
#include <memory>
#include <string>

#include "base/ffmpeg_utils.h"
#include "mvp/captured_frame.h"
#include "video/frame_capture.h"

struct AVCodecContext;
struct AVFormatContext;
struct AVStream;

namespace mvp {

/// An open video file that hands out single pictures, decoding no more than
/// each one needs. Independent of any Graph or Node. Not thread-safe.
class KeyframeDecoder {
  public:
    enum class Device {
        kCpu,
        kGpu,  // Falls back to the CPU. Uses a GPU device of its own: playback
               // never waits for the lock of this one.
    };

    /// nullptr (logged) when the file has no video that can be decoded.
    static std::unique_ptr<KeyframeDecoder> Open(const std::string& filepath, Device device);

    /// 0 when unknown.
    double DurationSeconds() const;

    /// Moves to the last keyframe up to `seconds` on the player's timeline,
    /// which starts at 0 whatever the file's first timestamp is. False when
    /// the file cannot seek there; reading then goes on where it was.
    bool SeekTo(double seconds);

    /// The next picture, at most `max_width` pixels wide. width == 0 when none
    /// is left or it cannot be converted.
    CapturedFrame ReadPicture(int max_width);

  private:
    struct InputCloser {
        void operator()(AVFormatContext* ctx) const;
    };
    struct DecoderCloser {
        void operator()(AVCodecContext* ctx) const;
    };
    using InputPtr = std::unique_ptr<AVFormatContext, InputCloser>;
    using DecoderPtr = std::unique_ptr<AVCodecContext, DecoderCloser>;

    KeyframeDecoder(InputPtr input, DecoderPtr decoder, const AVStream* stream);

    static InputPtr OpenInput(const std::string& filepath);
    static DecoderPtr OpenDecoder(const AVStream* stream, Device device);

    bool DecodeNext(AVFrame* picture);
    /// Sends one packet, null for the end of the stream. True when a picture
    /// came out.
    bool Decode(const AVPacket* packet, AVFrame* picture);
    /// Makes the decoder release a picture it holds back for reordering.
    bool Drain(AVFrame* picture);

    InputPtr input_;
    DecoderPtr decoder_;
    const AVStream* stream_;  // Owned by input_.
    int64_t start_us_;        // The file's first timestamp
    RgbaConverter converter_;
};

}  // namespace mvp

#endif  // MVP_PROBE_KEYFRAME_DECODER_H_
