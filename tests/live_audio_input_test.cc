// LiveAudioInput against simulated devices whose sample clock is off.
#include "audio/live_audio_input.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
}

namespace mvp {
namespace {

constexpr int kRate = 48000;
constexpr int64_t kTolerance = kRate / 50;
constexpr double kPi = 3.14159265358979323846;
constexpr double kToneHz = 100.0;

/// A device that claims `nominal_rate` but runs `ppm` faster, playing a tone
/// that is exact in real time, in 10 ms packets with real timestamps.
class SimulatedDevice {
  public:
    SimulatedDevice(int nominal_rate, double ppm)
        : nominal_rate_(nominal_rate), real_rate_(nominal_rate * (1 + ppm * 1e-6)) {}

    double NextPts() const { return static_cast<double>(produced_) / real_rate_; }

    void Deliver(LiveAudioInput* input) {
        AVFramePtr frame;
        frame->format = AV_SAMPLE_FMT_FLT;
        frame->sample_rate = nominal_rate_;
        frame->nb_samples = nominal_rate_ / 100;
        av_channel_layout_default(&frame->ch_layout, 2);
        ASSERT_EQ(av_frame_get_buffer(frame.get(), 0), 0);
        auto* samples = reinterpret_cast<float*>(frame->data[0]);
        const double pts = NextPts();
        for (int i = 0; i < frame->nb_samples; ++i, ++produced_) {
            const double time = static_cast<double>(produced_) / real_rate_;
            samples[2 * i] = samples[2 * i + 1] = static_cast<float>(0.5 * std::sin(2 * kPi * kToneHz * time));
        }
        input->Write(frame.get(), pts);
    }

  private:
    const int nominal_rate_;
    const double real_rate_;
    int64_t produced_{0};
};

/// The left channel of `seconds` of mixed audio from one device.
std::vector<float> Mix(SimulatedDevice device, double seconds, double* drift_ppm) {
    AVChannelLayout stereo{};
    av_channel_layout_default(&stereo, 2);
    AudioMixTimeline timeline(1, 2, kTolerance);
    LiveAudioInput input(&timeline, 0, kRate, stereo, kTolerance);
    std::vector<float> mixed;
    std::vector<float> left(1024), right(1024);
    while (device.NextPts() < seconds) {
        device.Deliver(&input);
        while (timeline.BufferedEnd(0) >= timeline.ReadPosition() + 1024) {
            float* out[2] = {left.data(), right.data()};
            const float gain = 1.0f;
            float peak = 0.0f;
            timeline.MixNext(out, 1024, &gain, &peak);
            mixed.insert(mixed.end(), left.begin(), left.end());
        }
    }
    *drift_ppm = -1e6 * input.Drift();
    return mixed;
}

/// Largest step between neighbouring samples; a gap or a cut makes a big one.
double LargestStep(const std::vector<float>& audio) {
    double largest = 0;
    for (size_t i = 1; i < audio.size(); ++i) largest = std::max(largest, std::fabs(double{audio[i]} - audio[i - 1]));
    return largest;
}

/// Largest deviation from the tone at its real time, over the last second.
double FinalDeviation(const std::vector<float>& audio) {
    double largest = 0;
    for (size_t i = audio.size() - kRate; i < audio.size(); ++i) {
        const double expected = 0.5 * std::sin(2 * kPi * kToneHz * static_cast<double>(i) / kRate);
        largest = std::max(largest, std::fabs(audio[i] - expected));
    }
    return largest;
}

// 300 ppm add up to 54 ms in three minutes: without compensation the timeline
// has to insert silence or drop samples, and lags by up to 20 ms before.
TEST(LiveAudioInputTest, FollowsTheClockOfItsDeviceWithoutGaps) {
    const double tone_step = 0.5 * 2 * kPi * kToneHz / kRate;
    for (const double ppm : {300.0, -300.0}) {
        for (const int rate : {48000, 44100}) {
            double drift_ppm = 0;
            const std::vector<float> audio = Mix(SimulatedDevice(rate, ppm), 180, &drift_ppm);
            ASSERT_GT(audio.size(), size_t{179 * kRate});
            EXPECT_LT(LargestStep(audio), 1.1 * tone_step) << ppm << " ppm at " << rate << " Hz";
            EXPECT_NEAR(drift_ppm, ppm, 2.0) << "at " << rate << " Hz";
            // 0.1 ms off a 100 Hz tone of amplitude 0.5 deviates by 0.031.
            EXPECT_LT(FinalDeviation(audio), 0.031) << ppm << " ppm at " << rate << " Hz";
        }
    }
}

// The system falls silent and loopback delivers nothing for a while: what
// follows belongs at its timestamp, not right after what came before.
TEST(LiveAudioInputTest, KeepsRealGaps) {
    AVChannelLayout stereo{};
    av_channel_layout_default(&stereo, 2);
    AudioMixTimeline timeline(1, 2, kTolerance);
    LiveAudioInput input(&timeline, 0, kRate, stereo, kTolerance);
    AVFramePtr frame;
    frame->format = AV_SAMPLE_FMT_FLT;
    frame->sample_rate = kRate;
    frame->nb_samples = 480;
    av_channel_layout_default(&frame->ch_layout, 2);
    ASSERT_EQ(av_frame_get_buffer(frame.get(), 0), 0);
    std::fill_n(reinterpret_cast<float*>(frame->data[0]), 960, 0.5f);
    for (int i = 0; i < 10; ++i) input.Write(frame.get(), i * 0.01);
    for (int i = 0; i < 10; ++i) input.Write(frame.get(), 0.5 + i * 0.01);
    input.Finish();
    EXPECT_NEAR(static_cast<double>(timeline.BufferedEnd(0)), 0.6 * kRate, 40);

    std::vector<float> left(static_cast<size_t>(0.6 * kRate)), right(left.size());
    float* out[2] = {left.data(), right.data()};
    const float gain = 1.0f;
    float peak = 0.0f;
    timeline.MixNext(out, static_cast<int>(left.size()), &gain, &peak);
    EXPECT_NEAR(left[static_cast<size_t>(0.05 * kRate)], 0.5f, 0.01f);
    EXPECT_FLOAT_EQ(left[static_cast<size_t>(0.3 * kRate)], 0.0f);
    EXPECT_NEAR(left[static_cast<size_t>(0.55 * kRate)], 0.5f, 0.01f);
}

}  // namespace
}  // namespace mvp