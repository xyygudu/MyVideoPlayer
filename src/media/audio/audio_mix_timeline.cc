#include "audio/audio_mix_timeline.h"

#include <algorithm>
#include <cmath>

namespace mvp {

AudioMixTimeline::AudioMixTimeline(int inputs, int channels, int64_t tolerance)
    : channels_(channels), tolerance_(tolerance), tracks_(static_cast<size_t>(inputs)) {
    for (Track& track : tracks_) {
        track.channels.resize(static_cast<size_t>(channels));
    }
}

int64_t AudioMixTimeline::Write(int input, const float* const* planes, int count, int64_t start) {
    Track& track = tracks_[static_cast<size_t>(input)];
    if (track.last_input_end != kNoEnd && std::llabs(start - track.last_input_end) <= tolerance_) {
        start = track.last_input_end;  // Jitter: continue seamlessly.
    }
    // A late block and its tail share an input clock. Neither can move the
    // end of already mixed or buffered audio backwards.
    track.last_input_end = start + count;
    const int64_t first = std::max(start, BufferedEnd(input));
    if (first >= track.last_input_end) return track.last_input_end;

    const int64_t skip = first - start;
    const auto offset = static_cast<size_t>(first - read_position_);
    const auto kept = static_cast<size_t>(count - skip);
    for (int c = 0; c < channels_; ++c) {
        std::vector<float>& samples = track.channels[static_cast<size_t>(c)];
        if (samples.size() < offset + kept) {
            samples.resize(offset + kept, 0.0f);  // A gap before `first` reads as silence
        }
        std::copy_n(planes[c] + skip, kept, samples.begin() + static_cast<ptrdiff_t>(offset));
    }
    return track.last_input_end;
}

int64_t AudioMixTimeline::BufferedEnd(int input) const {
    // All channels cover the same interval, including silence in gaps.
    const auto& channels = tracks_[static_cast<size_t>(input)].channels;
    return read_position_ + (channels.empty() ? 0 : static_cast<int64_t>(channels.front().size()));
}

void AudioMixTimeline::MixNext(float* const* out, int count, const float* gains, float* peaks) {
    for (int c = 0; c < channels_; ++c) {
        std::fill_n(out[c], count, 0.0f);
    }
    for (size_t i = 0; i < tracks_.size(); ++i) {
        float peak = 0.0f;
        for (int c = 0; c < channels_; ++c) {
            std::vector<float>& samples = tracks_[i].channels[static_cast<size_t>(c)];
            const auto available = static_cast<int>(std::min<size_t>(samples.size(), static_cast<size_t>(count)));
            for (int s = 0; s < available; ++s) {
                const float value = samples[static_cast<size_t>(s)] * gains[i];
                out[c][s] += value;
                peak = std::max(peak, std::fabs(value));
            }
            samples.erase(samples.begin(), samples.begin() + available);
        }
        peaks[i] = peak;
    }
    for (int c = 0; c < channels_; ++c) {
        std::for_each(out[c], out[c] + count, [](float& v) { v = std::clamp(v, -1.0f, 1.0f); });
    }
    read_position_ += count;
}

}  // namespace mvp
