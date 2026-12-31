#ifndef MVP_AUDIO_AUDIO_RESAMPLER_H_
#define MVP_AUDIO_AUDIO_RESAMPLER_H_

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
}

struct AVFrame;
struct SwrContext;

namespace mvp {

/// Converts decoded audio of any sample format / rate / channel layout into
/// one fixed output format, rebuilding the SwrContext whenever the input
/// parameters change mid-stream (ffplay's audio_decode_frame does the same).
/// Output frames are sized with swr_get_out_samples, so rate conversion never
/// truncates samples.
///
/// Not thread-safe: owned and used by a single worker thread.
class AudioResampler {
  public:
    /// An `adjustable` one resamples even at equal rates, so that Adjust()
    /// works at any time.
    AudioResampler(AVSampleFormat out_format, int out_rate, const AVChannelLayout& out_layout,
                   bool adjustable = false);
    ~AudioResampler();

    AudioResampler(const AudioResampler&) = delete;
    AudioResampler& operator=(const AudioResampler&) = delete;

    /// Converts `in` into `out` (unreferenced first). `out->nb_samples` may
    /// be 0 while the resampler buffers input. Passing a null `in` drains the
    /// samples still held for rate conversion (end of stream). Returns false
    /// on failure; each new input configuration is reported only once.
    /// For timestamped input, optionally report the configured filter's delay
    /// just before accepting `in`, in output samples per channel. This is a
    /// time offset, not the number of samples a drain will produce.
    bool Convert(const AVFrame* in, AVFrame* out, int64_t* delay_in_output_samples = nullptr);

    /// Callers preserving segment tails drain the old filter before a format
    /// change or timestamp discontinuity, then reset it for the new span.
    bool SameInput(const AVFrame* in) const;
    void Reset();

    /// Stretches (> 0) or compresses (< 0) the output by the fraction `ratio`
    /// for the next `out_samples` samples, like ffplay's synchronize_audio.
    void Adjust(double ratio, int out_samples);

  private:
    /// Makes swr_ match `in`; false if that configuration cannot be built.
    bool EnsureConfigured(const AVFrame* in);

    SwrContext* swr_{nullptr};
    AVSampleFormat out_format_;
    int out_rate_;
    AVChannelLayout out_layout_{};
    const bool adjustable_;

    // Input configuration swr_ was (or failed to be) built for.
    bool has_input_{false};
    int in_format_{-1};
    int in_rate_{0};
    AVChannelLayout in_layout_{};
};

}  // namespace mvp

#endif  // MVP_AUDIO_AUDIO_RESAMPLER_H_
