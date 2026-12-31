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

void LiveAudioInput::Write(const MediaFrame& frame, double pts_seconds) {
    if (!frame.IsValid()) {
        return;
    }
    const AVFrame* raw = frame.RawFrame();
    if (next_sample_ && !resampler_.SameInput(raw)) {
        Finish();  // The old filter's tail belongs before any gap to this packet.
    }
    int64_t delay_samples = 0;
    if (!resampler_.Convert(raw, converted_.get(), &delay_samples)) {
        return;  // The resampler logs its failures
    }
    const int64_t start = std::llround(pts_seconds * sample_rate_) - delay_samples;
    if (converted_->nb_samples == 0) {
        if (!next_sample_) next_sample_ = start;
        return;
    }
    const int64_t error = start - next_sample_.value_or(start);
    if (!next_sample_ || std::llabs(error) > tolerance_) {
        drift_.Restart();  // The timeline goes by the timestamp here
    } else if (const auto correction = drift_.Observe(error, converted_->nb_samples)) {
        resampler_.Adjust(*correction, kCorrectionSeconds * sample_rate_);
    }
    WriteConverted(start);
}

void LiveAudioInput::Finish() {
    if (!next_sample_) return;
    while (resampler_.Convert(nullptr, converted_.get()) && converted_->nb_samples > 0) {
        WriteConverted(*next_sample_);
    }
    resampler_.Reset();
    next_sample_.reset();
    drift_.Restart();  // Keep the estimated drift, discard observations from this segment.
}

void LiveAudioInput::WriteConverted(int64_t start) {
    const auto* planes = reinterpret_cast<const float* const*>(converted_->extended_data);
    next_sample_ = timeline_->Write(index_, planes, converted_->nb_samples, start);
}

}  // namespace mvp