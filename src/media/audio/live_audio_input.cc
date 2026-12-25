#include "audio/live_audio_input.h"

#include <cmath>
#include <cstdlib>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
}

namespace mvp {
namespace {

// A correction outlasts the time until the next one, and gives its small
// ratios enough samples to be expressed in whole ones.
constexpr int kCorrectionSeconds = 10;

}  // namespace

LiveAudioInput::LiveAudioInput(AudioMixTimeline* timeline, int index, int sample_rate, const AVChannelLayout& layout,
                               int64_t tolerance)
    : timeline_(timeline),
      index_(index),
      sample_rate_(sample_rate),
      tolerance_(tolerance),
      resampler_(AV_SAMPLE_FMT_FLTP, sample_rate, layout, /*adjustable=*/true),
      drift_(sample_rate) {}

void LiveAudioInput::Write(const AVFrame* frame, double pts) {
    const int64_t held_back = resampler_.Delay();  // Comes out first, from before `pts`
    if (!resampler_.Convert(frame, converted_.get()) || converted_->nb_samples == 0) {
        return;  // The resampler logs its failures
    }
    const int64_t start = std::llround(pts * sample_rate_) - held_back;
    const int64_t error = start - end_;
    if (!started_ || std::llabs(error) > tolerance_) {
        drift_.Restart();  // The timeline goes by the timestamp here
    } else if (const auto correction = drift_.Observe(error, converted_->nb_samples)) {
        resampler_.Adjust(*correction, kCorrectionSeconds * sample_rate_);
    }
    WriteConverted(start);
}

void LiveAudioInput::Finish() {
    if (resampler_.Convert(nullptr, converted_.get()) && converted_->nb_samples > 0) {
        WriteConverted(started_ ? end_ : timeline_->ReadPosition());
    }
}

void LiveAudioInput::WriteConverted(int64_t start) {
    timeline_->Write(index_, reinterpret_cast<const float* const*>(converted_->extended_data), converted_->nb_samples,
                     start);
    end_ = timeline_->BufferedEnd(index_);
    started_ = true;
}

}  // namespace mvp