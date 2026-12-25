#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "audio/audio_timeline.h"
#include "graph/media_graph.h"
#include "nodes/encoder_node.h"

namespace mvp {
namespace {

constexpr int kRate = 48000;

AVFramePtr Tone(int count, int64_t pts, int16_t value = 1000, int rate = kRate) {
    AVFramePtr frame;
    frame->format = AV_SAMPLE_FMT_S16;
    frame->ch_layout = AV_CHANNEL_LAYOUT_MONO;
    frame->sample_rate = rate;
    frame->nb_samples = count;
    frame->pts = pts;
    frame->time_base = {1, rate};
    EXPECT_GE(av_frame_get_buffer(frame.get(), 0), 0);
    std::fill_n(reinterpret_cast<int16_t*>(frame->data[0]), count, value);
    return frame;
}

class AudioTimelineTest : public testing::Test {
  protected:
    AudioTimelineTest() {
        encoder.sample_fmt = AV_SAMPLE_FMT_S16;
        encoder.ch_layout = AV_CHANNEL_LAYOUT_MONO;
        encoder.sample_rate = kRate;
    }

    AudioTimeline Timeline(bool offline = true, AudioFifoIo io = {}) {
        return AudioTimeline(encoder, offline, running, [this](AVFrame* frame) {
            if (encoder.frame_size > 0) {
                EXPECT_EQ(frame->nb_samples, encoder.frame_size);
            }
            if (!starts.empty()) {
                EXPECT_EQ(frame->pts, starts.front() + static_cast<int64_t>(samples.size()));
            }
            starts.push_back(frame->pts);
            const auto* data = reinterpret_cast<const int16_t*>(frame->data[0]);
            samples.insert(samples.end(), data, data + frame->nb_samples);
            return true;
        }, io);
    }

    AVCodecContext encoder{};
    std::atomic<bool> running{true};
    std::vector<int64_t> starts;
    std::vector<int16_t> samples;
};

TEST_F(AudioTimelineTest, LateStartMissingPtsAndJitterUseTheInputClock) {
    encoder.frame_size = 960;
    auto timeline = Timeline();
    auto frame = Tone(480, 225000);
    frame->time_base = {1, 90000};  // Start 2.5 seconds into the source.
    ASSERT_TRUE(timeline.Push(*frame.get(), 0));
    for (int i = 1; i < 100; ++i) {
        frame->pts = i % 4 < 2 ? AV_NOPTS_VALUE : 225000 + i * 900 + (i % 2 ? -90 : 90);
        ASSERT_TRUE(timeline.Push(*frame.get(), 0));
    }
    frame->time_base = {1, 100};
    frame->pts = 351;  // One tick late on a 10 ms grid.
    ASSERT_TRUE(timeline.Push(*frame.get(), 0));
    frame->pts = 350;  // One tick early.
    ASSERT_TRUE(timeline.Push(*frame.get(), 0));
    ASSERT_TRUE(timeline.Finish());
    ASSERT_EQ(starts.size(), 51u);
    EXPECT_EQ(starts.front(), 120000);
    EXPECT_EQ(samples, std::vector<int16_t>(102 * 480, 1000));
}

TEST_F(AudioTimelineTest, A100msOverlapIsTrimmedOnlyOnceAcrossFrames) {
    auto timeline = Timeline();
    ASSERT_TRUE(timeline.Push(*Tone(9600, 0).get(), 0));
    // Restart at 100 ms. Trim four whole frames and 704 samples of the fifth.
    for (int i = 0; i < 7; ++i) {
        auto frame = Tone(1024, i == 1 || i == 4 ? AV_NOPTS_VALUE : 4800 + i * 1024);
        auto* data = reinterpret_cast<int16_t*>(frame->data[0]);
        std::iota(data, data + 1024, i * 1024);
        ASSERT_TRUE(timeline.Push(*frame.get(), 0));
    }
    ASSERT_TRUE(timeline.Finish());
    ASSERT_EQ(samples.size(), 9600u + 7 * 1024 - 4800);
    EXPECT_EQ(samples[9599], 1000);
    EXPECT_EQ(samples[9600], 4800);
    EXPECT_EQ(samples.back(), 7 * 1024 - 1);
}

TEST_F(AudioTimelineTest, GapCountsQueuedSamplesAndPadsOnlyAtEos) {
    encoder.frame_size = 1024;
    auto timeline = Timeline();
    ASSERT_TRUE(timeline.Push(*Tone(721, AV_NOPTS_VALUE).get(), 123));
    ASSERT_TRUE(timeline.Push(*Tone(400, 721 + kRate, 2000).get(), 123));
    ASSERT_EQ(starts.size(), 47u);  // 49,121 samples, 47 full frames.
    ASSERT_TRUE(timeline.Finish());
    EXPECT_EQ(starts.front(), 0);
    std::vector<int16_t> expected(48 * 1024, 0);
    std::fill_n(expected.begin(), 721, 1000);
    std::fill_n(expected.begin() + 721 + kRate, 400, 2000);
    EXPECT_EQ(samples, expected);
}

TEST_F(AudioTimelineTest, DrainsAndRestartsTheSameRateConverterAtAGap) {
    auto timeline = Timeline();
    ASSERT_TRUE(timeline.Push(*Tone(4410, 0, 1000, 44100).get(), 0));
    ASSERT_TRUE(timeline.Push(*Tone(4410, 8820, 2000, 44100).get(), 0));
    ASSERT_TRUE(timeline.Finish());
    ASSERT_EQ(samples.size(), 14400u);
    EXPECT_GT(samples[4799], 900);
    EXPECT_TRUE(std::all_of(samples.begin() + 4800, samples.begin() + 9600,
                            [](int16_t sample) { return sample == 0; }));
    EXPECT_GT(samples[9600], 1900);
    EXPECT_GT(samples.back(), 1900);
}

TEST_F(AudioTimelineTest, FractionalResamplingWithMissingPtsAndFormatChangesDoesNotDrift) {
    auto timeline = Timeline();
    // Rounding every 1024-sample frame independently would drift beyond 1 ms.
    constexpr int kFrames = 441;
    for (int i = 0; i < kFrames; ++i) {
        auto frame = Tone(1024, i % 5 ? AV_NOPTS_VALUE : i * 1024, 1000, 44100);
        ASSERT_TRUE(timeline.Push(*frame.get(), 0));
    }
    // Switch the rate every 10 ms, without PTS to re-anchor each span.
    for (int i = 0; i < 100; ++i) {
        const int rate = i % 2 ? 44100 : 32000;
        ASSERT_TRUE(timeline.Push(*Tone(rate / 100, AV_NOPTS_VALUE, 1000, rate).get(), 0));
    }
    ASSERT_TRUE(timeline.Finish());
    EXPECT_EQ(samples.size(), 1024u * 480 + kRate);
    EXPECT_TRUE(std::all_of(samples.begin(), samples.end(), [](int16_t s) { return s > 900; }));
}

TEST_F(AudioTimelineTest, RecorderUsesLiveStartAndIgnoresSourceDiscontinuities) {
    encoder.frame_size = 960;
    auto timeline = Timeline(false);
    ASSERT_TRUE(timeline.Push(*Tone(480, 0).get(), 1234));
    auto invalid = Tone(480, 480);
    invalid->format = AV_SAMPLE_FMT_NONE;
    ASSERT_FALSE(timeline.Push(*invalid.get(), 1714));
    EXPECT_TRUE(timeline.Error().empty());  // Live conversion failures are recoverable.
    ASSERT_TRUE(timeline.Push(*Tone(480, 10 * kRate).get(), 9876));
    ASSERT_TRUE(timeline.Finish());
    EXPECT_EQ(starts, std::vector<int64_t>{1234});
    EXPECT_EQ(samples.size(), 960u);
}

TEST_F(AudioTimelineTest, StopsDuringLargeGapWithoutReportingAnAudioError) {
    encoder.frame_size = 1024;
    int sent = 0;
    AudioTimeline timeline(encoder, true, running, [&](AVFrame*) {
        if (++sent == 3) {
            running = false;
        }
        return true;
    });
    ASSERT_TRUE(timeline.Push(*Tone(480, 0).get(), 0));
    EXPECT_FALSE(timeline.Push(*Tone(480, 86400LL * kRate).get(), 0));
    EXPECT_EQ(sent, 3);
    EXPECT_TRUE(timeline.Error().empty());
}

TEST_F(AudioTimelineTest, InvalidPositionOrConversionFailsBeforeWriting) {
    for (auto tb : {AVRational{0, 1}, AVRational{1, 1}, AVRational{1, kRate}}) {
        auto timeline = Timeline();
        auto frame = Tone(480, INT64_MAX - 10);
        frame->time_base = tb;
        EXPECT_FALSE(timeline.Push(*frame.get(), 0));
        EXPECT_NE(timeline.Error().find("timeline"), std::string::npos);
    }
    auto timeline = Timeline();
    auto frame = Tone(480, 0);
    frame->format = AV_SAMPLE_FMT_NONE;
    EXPECT_FALSE(timeline.Push(*frame.get(), 0));
    EXPECT_NE(timeline.Error().find("resampler"), std::string::npos);
    EXPECT_FALSE(timeline.Finish());
    EXPECT_TRUE(samples.empty());
}

TEST_F(AudioTimelineTest, ShortFifoIoStopsAndPreservesTheFirstErrorThroughEos) {
    encoder.frame_size = 480;
    for (bool write : {true, false}) {
        AudioFifoIo io;
        auto short_io = [](AVAudioFifo*, void* const*, int count) { return count - 1; };
        if (write) {
            io.write = short_io;
        } else {
            io.read = short_io;
        }
        auto timeline = Timeline(true, io);
        ASSERT_FALSE(timeline.Push(*Tone(480, 0).get(), 0));
        const auto first = timeline.Error();
        EXPECT_NE(first.find(write ? "FIFO write" : "FIFO read"), std::string::npos);
        EXPECT_FALSE(timeline.Push(*Tone(480, 480).get(), 0));
        EXPECT_FALSE(timeline.Finish());
        EXPECT_EQ(timeline.Error(), first);
    }
    EXPECT_TRUE(samples.empty());
}

TEST_F(AudioTimelineTest, FailedDrainAndPaddingWritesIdentifyTheEosStage) {
    encoder.frame_size = 1024;
    AudioFifoIo io;
    io.write = [](AVAudioFifo* fifo, void* const* data, int count) {
        return av_audio_fifo_size(fifo) ? 0 : av_audio_fifo_write(fifo, data, count);
    };
    for (int rate : {44100, kRate}) {
        auto timeline = Timeline(true, io);
        ASSERT_TRUE(timeline.Push(*Tone(441, 0, 1000, rate).get(), 0));
        EXPECT_FALSE(timeline.Finish());
        EXPECT_NE(timeline.Error().find(rate == 44100 ? "drain" : "tail padding"), std::string::npos);
    }
    EXPECT_TRUE(samples.empty());
}

TEST(AudioEncoderTest, OfflineResamplerFailurePostsOneErrorAndSuppressesEos) {
    graph::MediaGraph graph;
    EncodeParams params;
    params.codec_name = "pcm_s16le";
    graph::EncoderNode node(params, true);
    node.Attach(&graph);
    graph::OutputPort source(nullptr);
    graph::InputPort sink(&node);
    ASSERT_TRUE(source.Connect(node.Inputs().front(), graph::LinkCapacity::ForFrames(2)));
    ASSERT_TRUE(node.Outputs().front()->Connect(&sink, graph::LinkCapacity::ForPackets()));
    source.SetFormat(graph::MediaFormat::Audio(kRate, 1, SampleFormat::kS16));
    ASSERT_TRUE(node.Negotiate());
    ASSERT_TRUE(node.Prepare());

    // Keep a valid payload through the port, but make filter setup fail.
    MediaFrame frame(Tone(480, 0).get());
    frame.RawFrame()->format = AV_SAMPLE_FMT_NONE;
    ASSERT_TRUE(source.Push(graph::MediaBuffer(std::move(frame))));
    ASSERT_TRUE(source.Push(graph::MediaBuffer::MakeEos(0)));
    ASSERT_TRUE(node.Start());
    auto message = graph.Bus().WaitFor(std::chrono::seconds(2));
    source.AbortLink();
    node.Stop();

    ASSERT_TRUE(message);
    EXPECT_EQ(message->type, graph::GraphMessageType::kError);
    EXPECT_NE(message->detail.find("audio resampler"), std::string::npos);
    EXPECT_TRUE(node.Failed());
    EXPECT_FALSE(graph.Bus().WaitFor(std::chrono::milliseconds(0)));
    EXPECT_FALSE(sink.TryPull());
}

}  // namespace
}  // namespace mvp
