#ifndef MVP_AUDIO_LIVE_AUDIO_INPUT_H_
#define MVP_AUDIO_LIVE_AUDIO_INPUT_H_

#include <cstdint>

#include "audio/audio_mix_timeline.h"
#include "audio/audio_resampler.h"
#include "audio/drift_compensator.h"
#include "base/ffmpeg_utils.h"

namespace mvp {

/// One live input of an AudioMixTimeline: converts what a device delivers,
/// in whatever format, to the timeline's rate and layout and places it by
/// its timestamps, following the device's clock (DriftCompensator).
///
/// Not thread-safe: owned by the mixer's thread, like the timeline.
class LiveAudioInput {
  public:
    /// Writes to input `index` of `timeline`, which runs at `sample_rate` with
    /// `layout` and tolerates `tolerance` samples of jitter.
    LiveAudioInput(AudioMixTimeline* timeline, int index, int sample_rate, const AVChannelLayout& layout,
                   int64_t tolerance);

    /// `pts`: running time of the first sample, in seconds.
    void Write(const AVFrame* frame, double pts);
    /// Writes the samples the conversion still holds back: the input ended.
    void Finish();

    /// See DriftCompensator::Drift().
    double Drift() const { return drift_.Drift(); }

  private:
    void WriteConverted(int64_t start);

    AudioMixTimeline* const timeline_;
    const int index_;
    const int sample_rate_;
    const int64_t tolerance_;
    AudioResampler resampler_;
    DriftCompensator drift_;
    AVFramePtr converted_;
    int64_t end_{0};  // Where the previous write ended
    bool started_{false};
};

}  // namespace mvp

#endif  // MVP_AUDIO_LIVE_AUDIO_INPUT_H_