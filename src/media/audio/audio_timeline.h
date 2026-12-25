#ifndef MVP_AUDIO_AUDIO_TIMELINE_H_
#define MVP_AUDIO_AUDIO_TIMELINE_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

extern "C" {
#include <libavutil/audio_fifo.h>
}

#include "audio/audio_resampler.h"
#include "base/ffmpeg_utils.h"

namespace mvp {

struct AudioFifoIo {
    decltype(&av_audio_fifo_write) write{av_audio_fifo_write};
    decltype(&av_audio_fifo_read) read{av_audio_fifo_read};
};

/// Single-threaded adapter from decoded audio to encoder-sized frames.
/// Offline PTS describe the input, independently of filter delay and FIFO
/// occupancy. Live input is already aligned by the recorder's mixer.
class AudioTimeline {
  public:
    using SendFrame = std::function<bool(AVFrame*)>;

    /// The open encoder and run flag must outlive this adapter. Returning
    /// false from send stops processing (encoder error or link abort).
    AudioTimeline(const AVCodecContext& encoder, bool offline, const std::atomic<bool>& running,
                  SendFrame send, AudioFifoIo io = {});
    ~AudioTimeline();

    AudioTimeline(const AudioTimeline&) = delete;
    AudioTimeline& operator=(const AudioTimeline&) = delete;

    /// Live PTS are in encoder samples; offline uses frame.pts/time_base.
    bool Push(const AVFrame& frame, int64_t live_pts);
    bool Finish();
    /// Nonempty only for a fatal error in this adapter, not for cancellation
    /// or errors already handled by the encoder.
    const std::string& Error() const { return error_; }

  private:
    bool Place(const AVFrame& frame);
    bool Convert(const AVFrame* frame);
    bool Drain();
    bool WriteSilence(int64_t samples, const char* stage);
    bool Write(AVFrame& frame, int samples, const char* stage);
    bool SendBuffered();
    bool Allocate(AVFramePtr& frame, int samples, const char* stage);
    bool Fail(const std::string& detail);

    const AVCodecContext& encoder_;
    const bool offline_;
    const std::atomic<bool>& running_;
    SendFrame send_;
    AudioFifoIo io_;
    AudioResampler resampler_;
    AVFramePtr converted_;
    AVAudioFifo* fifo_{nullptr};
    std::string error_;

    // Input cursor in output samples plus a fractional remainder / input_rate_.
    // It can run behind the output while we consume an overlapping span.
    int input_rate_{0};
    int64_t expected_{0};
    int64_t remainder_{0};
    int64_t trim_{0};
    int64_t next_pts_{AV_NOPTS_VALUE};  // First sample waiting in the FIFO
};

}  // namespace mvp

#endif  // MVP_AUDIO_AUDIO_TIMELINE_H_
