// LiveAudioInput against simulated devices whose sample clock is off.
#include "audio/live_audio_input.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <type_traits>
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

static_assert(std::is_same_v<decltype(&LiveAudioInput::Write), void (LiveAudioInput::*)(const MediaFrame&, double)>);

/// A device that claims `nominal_rate` but runs `ppm` faster, playing a tone
/// that is exact in real time, in 10 ms packets with real timestamps.
class SimulatedDevice {
  public:
    SimulatedDevice(int nominal_rate, double ppm)
        : nominal_rate_(nominal_rate), real_rate_(nominal_rate * (1 + ppm * 1e-6)) {}

    double NextPts() const { return static_cast<double>(produced_) / real_rate_; }

    void Deliver(LiveAudioInput* input) {
        MediaFrame frame;
        AVFrame* raw = frame.RawFrame();
        ASSERT_NE(raw, nullptr);
        raw->format = AV_SAMPLE_FMT_FLT;
        raw->sample_rate = nominal_rate_;
        raw->nb_samples = nominal_rate_ / 100;
        av_channel_layout_default(&raw->ch_layout, 2);
        ASSERT_EQ(av_frame_get_buffer(raw, 0), 0);
        auto* samples = reinterpret_cast<float*>(frame.PlaneData(0));
        const double pts = NextPts();
        for (int i = 0; i < raw->nb_samples; ++i, ++produced_) {
            const double time = static_cast<double>(produced_) / real_rate_;
            samples[2 * i] = samples[2 * i + 1] = static_cast<float>(0.5 * std::sin(2 * kPi * kToneHz * time));
        }
        input->Write(frame, pts);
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
    MediaFrame frame;
    AVFrame* raw = frame.RawFrame();
    ASSERT_NE(raw, nullptr);
    raw->format = AV_SAMPLE_FMT_FLT;
    raw->sample_rate = kRate;
    raw->nb_samples = 480;
    av_channel_layout_default(&raw->ch_layout, 2);
    ASSERT_EQ(av_frame_get_buffer(raw, 0), 0);
    std::fill_n(reinterpret_cast<float*>(frame.PlaneData(0)), 960, 0.5f);
    for (int i = 0; i < 10; ++i) input.Write(frame, i * 0.01);
    for (int i = 0; i < 10; ++i) input.Write(frame, 0.5 + i * 0.01);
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

MediaFrame ConstantPacket(int rate, int samples, float value, int channels = 2,
                          AVSampleFormat format = AV_SAMPLE_FMT_FLT) {
    MediaFrame frame;
    AVFrame* raw = frame.RawFrame();
    EXPECT_NE(raw, nullptr);
    raw->sample_rate = rate;
    raw->nb_samples = samples;
    raw->format = format;
    av_channel_layout_default(&raw->ch_layout, channels);
    EXPECT_EQ(av_frame_get_buffer(raw, 0), 0);
    if (format == AV_SAMPLE_FMT_S16) {
        std::fill_n(reinterpret_cast<int16_t*>(frame.PlaneData(0)), samples * channels,
                    static_cast<int16_t>(value * 32768));
    } else {
        std::fill_n(reinterpret_cast<float*>(frame.PlaneData(0)), samples * channels, value);
    }
    return frame;
}

// Independent filter per segment: its tail belongs to this segment alone.
std::vector<float> IsolatedLeft(const MediaFrame& packet) {
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AudioResampler filter(AV_SAMPLE_FMT_FLTP, kRate, stereo, /*adjustable=*/true);
    AVFramePtr out;
    std::vector<float> left;
    const AVFrame* in = packet.RawFrame();
    for (;;) {
        if (!filter.Convert(in, out.get())) {
            ADD_FAILURE() << "Reference conversion failed";
            return {};
        }
        if (!in && !out->nb_samples) return left;
        if (out->nb_samples) {
            const auto* plane = reinterpret_cast<const float*>(out->data[0]);
            left.insert(left.end(), plane, plane + out->nb_samples);
        }
        in = nullptr;
    }
}

std::vector<float> ReadLeft(AudioMixTimeline& timeline, size_t count) {
    std::vector<float> left(count), right(count);
    float* planes[] = {left.data(), right.data()};
    const float gain = 1.0f;
    float peak = 0.0f;
    timeline.MixNext(planes, static_cast<int>(count), &gain, &peak);
    return left;
}

void CheckFormatSwitch(const MediaFrame& first, const MediaFrame& second, int gap) {
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AudioMixTimeline timeline(1, 2, 0);
    LiveAudioInput input(&timeline, 0, kRate, stereo, 0);
    auto expected = IsolatedLeft(first);
    const auto next = IsolatedLeft(second);
    ASSERT_FALSE(expected.empty());
    ASSERT_FALSE(next.empty());
    expected.resize(expected.size() + gap, 0.0f);
    input.Write(first, 0.0);
    input.Write(second, static_cast<double>(expected.size()) / kRate);
    input.Finish();
    expected.insert(expected.end(), next.begin(), next.end());
    EXPECT_EQ(timeline.BufferedEnd(0), static_cast<int64_t>(expected.size()));
    EXPECT_EQ(ReadLeft(timeline, expected.size()), expected);
}

TEST(LiveAudioInputTest, SampleRateSwitchKeepsTheOldTailExactlyOnce) {
    CheckFormatSwitch(ConstantPacket(44100, 441, 0.25f), ConstantPacket(kRate, 480, -0.5f), 0);
}

TEST(LiveAudioInputTest, LayoutSwitchAfterAGapDoesNotBackdateTheNewSegment) {
    CheckFormatSwitch(ConstantPacket(kRate, 480, 0.25f), ConstantPacket(kRate, 480, -0.5f, 1), kRate / 4);
}

TEST(LiveAudioInputTest, SampleFormatSwitchLeavesRealSilenceIntact) {
    CheckFormatSwitch(ConstantPacket(kRate, 480, 0.25f), ConstantPacket(kRate, 480, -0.5f, 2, AV_SAMPLE_FMT_S16), kRate / 4);
}

TEST(LiveAudioInputTest, LateSegmentTailIsNotReplayedAtTheMixersReadPosition) {
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AudioMixTimeline timeline(1, 2, 0);
    LiveAudioInput input(&timeline, 0, kRate, stereo, 0);
    ReadLeft(timeline, kRate / 10);  // The mixer already emitted the first 100 ms.
    input.Write(ConstantPacket(44100, 441, 0.5f), 0.0);
    input.Write(ConstantPacket(kRate, 480, -0.25f), 0.2);
    input.Finish();
    const auto samples = ReadLeft(timeline, kRate / 10 + 480);
    EXPECT_TRUE(std::all_of(samples.begin(), samples.begin() + kRate / 10, [](float s) { return s == 0.0f; }));
    EXPECT_NEAR(samples[kRate / 10], -0.25f, 0.01f);
}

TEST(LiveAudioInputTest, CoveredSegmentCannotAppendItsTailToThePreviousRecording) {
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    // At 75 ms the packet starts outside the jitter tolerance, but its tail
    // starts inside it. The tail has no new timestamp to align.
    for (double late_pts : {0.020, 0.075}) {
        SCOPED_TRACE(late_pts);
        AudioMixTimeline timeline(1, 2, kTolerance);
        LiveAudioInput input(&timeline, 0, kRate, stereo, kTolerance);
        input.Write(ConstantPacket(kRate, 4800, 0.25f), 0.0);
        input.Write(ConstantPacket(44100, 441, -0.5f), late_pts);
        ASSERT_EQ(timeline.BufferedEnd(0), 4800);
        const auto first = ReadLeft(timeline, 4800);
        EXPECT_NEAR(first.back(), 0.25f, 0.01f);

        input.Write(ConstantPacket(kRate, 480, 0.5f), 0.2);
        input.Finish();
        const auto rest = ReadLeft(timeline, 5280);
        EXPECT_TRUE(std::all_of(rest.begin(), rest.begin() + 4800, [](float s) { return s == 0.0f; }));
        EXPECT_NEAR(rest[4800], 0.5f, 0.01f);
    }
}

TEST(LiveAudioInputTest, DrainingAnOverlapKeepsOnlyTheUncoveredSuffix) {
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AudioMixTimeline timeline(1, 2, kTolerance);
    LiveAudioInput input(&timeline, 0, kRate, stereo, kTolerance);
    const auto late = ConstantPacket(44100, 1323, -0.5f);
    const auto reference = IsolatedLeft(late);
    constexpr int kEnd = 4800;
    constexpr int kSuffix = 8;
    const int start = kEnd + kSuffix - static_cast<int>(reference.size());
    ASSERT_GT(kEnd - start, kTolerance);
    input.Write(ConstantPacket(kRate, kEnd, 0.25f), 0.0);
    input.Write(late, static_cast<double>(start) / kRate);
    ASSERT_EQ(timeline.BufferedEnd(0), kEnd);
    input.Finish();
    EXPECT_EQ(timeline.BufferedEnd(0), kEnd + kSuffix);
    const auto result = ReadLeft(timeline, kEnd + kSuffix);
    EXPECT_NEAR(result[kEnd - 1], 0.25f, 0.01f);
    EXPECT_TRUE(std::equal(result.begin() + kEnd, result.end(), reference.end() - kSuffix));
}

TEST(LiveAudioInputTest, BufferedFirstPacketDoesNotMoveTheSegmentStart) {
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AudioMixTimeline timeline(1, 2, 0);
    LiveAudioInput input(&timeline, 0, kRate, stereo, 0);
    constexpr int kStart = 240;
    input.Write(ConstantPacket(kRate, 8, 0.5f), double{kStart} / kRate);
    EXPECT_EQ(timeline.BufferedEnd(0), 0);
    input.Write(ConstantPacket(kRate, 472, 0.5f), double{kStart + 8} / kRate);
    input.Finish();
    EXPECT_EQ(timeline.BufferedEnd(0), kStart + 480);
    const auto left = ReadLeft(timeline, kStart + 480);
    EXPECT_FLOAT_EQ(left[kStart - 1], 0.0f);
    EXPECT_NEAR(left[kStart], 0.5f, 0.01f);
}

TEST(LiveAudioInputTest, SegmentWithOnlyDrainOutputKeepsItsOwnTimestamp) {
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AudioMixTimeline timeline(1, 2, 0);
    LiveAudioInput input(&timeline, 0, kRate, stereo, 0);
    const auto short_packet = ConstantPacket(kRate, 24, 0.5f);
    const auto tail = IsolatedLeft(short_packet);
    ASSERT_FALSE(tail.empty());
    input.Write(short_packet, 0.5);
    EXPECT_EQ(timeline.BufferedEnd(0), 0);
    input.Finish();
    input.Finish();
    std::vector<float> expected(kRate / 2, 0.0f);
    expected.insert(expected.end(), tail.begin(), tail.end());
    EXPECT_EQ(timeline.BufferedEnd(0), static_cast<int64_t>(expected.size()));
    EXPECT_EQ(ReadLeft(timeline, expected.size()), expected);
}

TEST(LiveAudioInputTest, FailedReconfigurationDoesNotBlockRecoveryOrDrain) {
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AudioMixTimeline timeline(1, 2, 0);
    LiveAudioInput input(&timeline, 0, kRate, stereo, 0);
    const auto valid = ConstantPacket(kRate, 480, 0.25f);
    auto invalid = ConstantPacket(kRate, 480, -0.25f);
    invalid.RawFrame()->format = AV_SAMPLE_FMT_NONE;
    input.Write(valid, 0.0);
    input.Write(invalid, 0.01);
    input.Write(valid, 0.02);
    input.Finish();
    EXPECT_EQ(timeline.BufferedEnd(0), 1440);
    const auto samples = ReadLeft(timeline, 1440);
    EXPECT_NEAR(samples[479], 0.25f, 0.01f);
    EXPECT_FLOAT_EQ(samples[720], 0.0f);
    EXPECT_NEAR(samples[960], 0.25f, 0.01f);
}

TEST(LiveAudioInputTest, ReleasingInputAfterWritePreservesPendingTail) {
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AudioMixTimeline timeline(1, 2, 0);
    LiveAudioInput input(&timeline, 0, kRate, stereo, 0);
    std::vector<float> expected;
    {
        auto packet = ConstantPacket(44100, 441, 0.375f);
        expected = IsolatedLeft(packet);
        input.Write(packet, 0.0);
        EXPECT_FLOAT_EQ(reinterpret_cast<const float*>(packet.PlaneData(0))[0], 0.375f);
        // Overwrite and free the source storage before Finish() drains the filter.
        std::fill_n(reinterpret_cast<float*>(packet.PlaneData(0)), 441 * 2, -1.0f);
    }
    input.Finish();
    ASSERT_EQ(timeline.BufferedEnd(0), static_cast<int64_t>(expected.size()));
    EXPECT_EQ(ReadLeft(timeline, expected.size()), expected);
}

TEST(LiveAudioInputTest, InvalidFrameBetweenPacketsDoesNotDrainOrResetFilter) {
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    auto make_tone = [](int offset) {
        MediaFrame frame;
        AVFrame* raw = frame.RawFrame();
        EXPECT_NE(raw, nullptr);
        raw->sample_rate = 44100;
        raw->nb_samples = 441;
        raw->format = AV_SAMPLE_FMT_FLT;
        av_channel_layout_default(&raw->ch_layout, 2);
        EXPECT_EQ(av_frame_get_buffer(raw, 0), 0);
        auto* dst = reinterpret_cast<float*>(frame.PlaneData(0));
        for (int i = 0; i < 441; ++i) {
            const float v = static_cast<float>(0.5 * std::sin(2 * kPi * 1000.0 * (offset + i) / 44100.0));
            dst[2 * i] = dst[2 * i + 1] = v;
        }
        return frame;
    };
    const auto first = make_tone(0);
    const auto second = make_tone(441);

    AudioMixTimeline clean_tl(1, 2, 0);
    LiveAudioInput clean(&clean_tl, 0, kRate, stereo, 0);
    clean.Write(first, 0.0);
    clean.Write(second, 0.01);
    clean.Finish();
    const auto expected = ReadLeft(clean_tl, static_cast<size_t>(clean_tl.BufferedEnd(0)));

    AudioMixTimeline noisy_tl(1, 2, 0);
    LiveAudioInput noisy(&noisy_tl, 0, kRate, stereo, 0);
    noisy.Write(first, 0.0);
    noisy.Write(MediaFrame{}, 0.005);
    noisy.Write(second, 0.01);
    noisy.Finish();
    ASSERT_EQ(noisy_tl.BufferedEnd(0), static_cast<int64_t>(expected.size()));
    EXPECT_EQ(ReadLeft(noisy_tl, expected.size()), expected);
}

}  // namespace
}  // namespace mvp