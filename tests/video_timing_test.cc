#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "graph/media_graph.h"
#include "nodes/decoder_node.h"
#include "nodes/demux_node.h"
#include "nodes/encoder_node.h"
#include "nodes/transcode_timing.h"
#include "test_support.h"

namespace mvp::graph {
namespace {

using namespace std::chrono_literals;
using Result = VideoTimeline::Result;

TEST(DemuxSelectionTest, RejectsWrongStreamTypeAndInvalidIndex) {
    const auto path = test::MediaPath("h264_aac_25fps.mp4");  // Video 0, audio 1.
    for (const auto [video, audio] : {std::pair{1, -1}, {-1, 0}, {2, -1}, {-1, 2}, {0, -2}}) {
        SCOPED_TRACE(::testing::Message() << "video=" << video << ", audio=" << audio);
        DemuxNode demux(path, video, audio);
        ASSERT_TRUE(demux.Open());
        EXPECT_FALSE(demux.Negotiate());
    }
    DemuxNode empty(path);
    EXPECT_FALSE(empty.Open());
}

TEST(DemuxSelectionTest, AudioOnlyUsesPortZeroForFormatPacketsAndEos) {
    DecoderNode receiver;
    DemuxNode demux(test::MediaPath("h264_aac_25fps.mp4"), -1, 1);
    ASSERT_EQ(demux.Outputs().size(), 1u);
    OutputPort* output = demux.Outputs().front();
    InputPort* input = receiver.Inputs().front();
    ASSERT_TRUE(output->Connect(input, LinkCapacity::ForPackets()));
    ASSERT_TRUE(demux.Open());
    // Reverse topological order: DecoderNode declares caps before DemuxNode publishes format.
    receiver.DeclareCaps();
    demux.DeclareCaps();
    EXPECT_TRUE(output->Caps().IsPacket());
    EXPECT_EQ(output->Caps().media_type(), MediaType::kAudio);
    EXPECT_TRUE(FormatCaps::Compatible(output->Caps(), input->Caps()));
    ASSERT_TRUE(demux.Negotiate());
    ASSERT_EQ(input->Format().media_type(), MediaType::kAudio);
    ASSERT_TRUE(input->Format().IsEncoded());
    ASSERT_TRUE(receiver.Negotiate());
    EXPECT_EQ(receiver.Outputs().front()->Format().AsAudio().sample_format, SampleFormat::kUnknown);
    ASSERT_TRUE(demux.Prepare());
    ASSERT_TRUE(demux.Start());
    int packets = 0;
    const bool ended = test::WaitUntil([&] {
        while (auto buf = input->TryPull()) {
            if (HasFlag(buf->flags(), BufferFlags::kEos)) {
                return true;
            }
            EXPECT_EQ(buf->AsPacket()->stream_index, 1);
            ++packets;
        }
        return false;
    }, 3s);
    output->AbortLink();
    demux.Stop();
    EXPECT_TRUE(ended);
    EXPECT_GT(packets, 0);
    EXPECT_FALSE(input->TryPull());
}

TEST(VideoTimingTest, RealZeroWinsOverEstimateAndMissingTimeIsDistinct) {
    AVFrame frame{};
    frame.pts = 0;
    frame.best_effort_timestamp = 4500;
    frame.duration = 3600;
    EXPECT_DOUBLE_EQ(SetOfflineFrameTiming(frame, {1, 90000}), 0.0);
    EXPECT_EQ(frame.pts, 0);
    EXPECT_EQ(frame.duration, 3600);
    EXPECT_EQ(frame.time_base.den, 90000);
    frame.pts = AV_NOPTS_VALUE;
    EXPECT_DOUBLE_EQ(SetOfflineFrameTiming(frame, {1, 90000}), 0.05);
    EXPECT_EQ(frame.pts, 4500);
    frame.pts = frame.best_effort_timestamp = AV_NOPTS_VALUE;
    EXPECT_TRUE(std::isnan(SetOfflineFrameTiming(frame, {1, 90000})));
    EXPECT_EQ(frame.pts, AV_NOPTS_VALUE);
}

TEST(VideoTimingTest, MissingPtsAdvanceBySourceDurationFromZero) {
    VideoTimeline timeline({1, 90000}, {25, 1});
    VideoTimeline::Stamp previous;
    AVFrame frame{};
    frame.pts = AV_NOPTS_VALUE;
    frame.time_base = {1, 90000};
    frame.duration = 1500;
    for (int i = 0; i < 240; ++i) {
        ASSERT_EQ(timeline.Push(frame, previous), Result::kAccepted);
        EXPECT_EQ(previous.pts, i == 0 ? AV_NOPTS_VALUE : (i - 1) * 1500);
    }
    ASSERT_TRUE(timeline.Finish(previous));
    EXPECT_EQ(previous.pts + previous.duration, 360000);
}

TEST(VideoTimingTest, FractionalFrameRateUsesCumulativePositions) {
    VideoTimeline timeline({1, 1000}, {30000, 1001});
    VideoTimeline::Stamp previous;
    AVFrame frame{};
    frame.pts = AV_NOPTS_VALUE;
    for (int i = 0; i < 300; ++i) {
        ASSERT_EQ(timeline.Push(frame, previous), Result::kAccepted);
    }
    ASSERT_TRUE(timeline.Finish(previous));
    EXPECT_EQ(previous.pts + previous.duration, 10010);
}

TEST(VideoTimingTest, FineDistinctTimestampsAreNotDuplicates) {
    VideoTimeline timeline({1, 90000}, {25, 1});
    VideoTimeline::Stamp previous;
    AVFrame frame{};
    frame.time_base = {1, 90000};
    frame.pts = 90000;
    ASSERT_EQ(timeline.Push(frame, previous), Result::kAccepted);
    EXPECT_EQ(timeline.Push(frame, previous), Result::kDuplicate);
    --frame.pts;
    EXPECT_EQ(timeline.Push(frame, previous), Result::kDuplicate);
    frame.pts = 90001;
    ASSERT_EQ(timeline.Push(frame, previous), Result::kAccepted);
    EXPECT_EQ(previous.pts, 90000);
    EXPECT_EQ(previous.duration, 1);
    // A finer source than negotiated: a real timestamp collision is fatal.
    frame.time_base = {1, 900000};
    frame.pts = 900011;
    EXPECT_EQ(timeline.Push(frame, previous), Result::kUnrepresentable);
}

TEST(VideoTimingTest, NoClockOrDurationCannotInventAFrameRate) {
    VideoTimeline timeline({1, 1000}, {0, 1});
    VideoTimeline::Stamp previous;
    AVFrame frame{};
    frame.pts = AV_NOPTS_VALUE;
    ASSERT_EQ(timeline.Push(frame, previous), Result::kAccepted);
    EXPECT_EQ(timeline.Push(frame, previous), Result::kMissingTiming);
    EXPECT_FALSE(timeline.Finish(previous));
}

// Drive just the encoder with real active links. The decoder ports are
// endpoints only: no additional threads or external media are needed.
struct VideoEncoder {
    explicit VideoEncoder(bool offline = true) : encoder(Params(), offline) {}
    ~VideoEncoder() { Stop(); }

    static EncodeParams Params() {
        EncodeParams params;
        params.codec_name = "libx264";
        params.max_b_frames = 2;
        return params;
    }

    bool Start(Rational rate, Rational sar = {}) {
        encoder.Attach(&graph);
        if (!source->Connect(encoder.Inputs().front(), LinkCapacity::ForFrames(24)) ||
            !encoder.Outputs().front()->Connect(sink, LinkCapacity::ForPackets())) {
            return false;
        }
        source->SetFormat(MediaFormat::Video(64, 64, PixelFormat::kYUV420P, rate,
                                             PixelFormat::kUnknown, {1, 1000}, sar));
        return encoder.Negotiate() && encoder.Prepare() && encoder.Start();
    }

    bool Send(int64_t pts, int64_t duration, bool invalid_format = false) {
        auto frame = pool.Acquire(64, 64, AV_PIX_FMT_YUV420P);
        if (!frame.IsValid()) {
            return false;
        }
        AVFrame* raw = frame.RawFrame();
        std::memset(raw->buf[0]->data, 128, raw->buf[0]->size);
        if (invalid_format) {
            raw->format = AV_PIX_FMT_NONE;
        }
        raw->pts = pts;
        raw->duration = duration;
        const double seconds = SetOfflineFrameTiming(*raw, {1, 1000});
        return source->Push(MediaBuffer(std::move(frame), {seconds, {1, 1000}}));
    }

    void Stop() {
        source->AbortLink();
        encoder.Outputs().front()->AbortLink();
        encoder.Stop();
    }

    void ExpectError(const char* stage) {
        ASSERT_TRUE(source->Push(MediaBuffer::MakeEos(0)));
        const auto error = graph.Bus().WaitFor(3s);
        Stop();
        ASSERT_TRUE(error);
        EXPECT_EQ(error->type, GraphMessageType::kError);
        EXPECT_EQ(error->source, &encoder);
        EXPECT_NE(error->detail.find(stage), std::string::npos) << error->detail;
        EXPECT_TRUE(encoder.Failed());
        EXPECT_FALSE(graph.Bus().WaitFor(0ms));
        EXPECT_FALSE(sink->TryPull());  // No packets or successful EOS.
    }

    bool Finish() {
        if (!source->Push(MediaBuffer::MakeEos(0))) {
            return false;
        }
        const bool ended = test::WaitUntil([this] {
            while (auto buf = sink->TryPull()) {
                if (HasFlag(buf->flags(), BufferFlags::kEos)) {
                    return true;
                }
                packets.push_back(std::move(buf->AsPacket()));
            }
            return false;
        }, 3s);
        Stop();
        return ended && !encoder.Failed();
    }

    MediaGraph graph;
    DecoderNode producer;
    DecoderNode consumer;
    OutputPort* source{producer.Outputs().front()};
    InputPort* sink{consumer.Inputs().front()};
    EncoderNode encoder;
    MediaFramePool pool;
    std::vector<AVPacketPtr> packets;
};

TEST(VideoEncoderTest, ConversionFailurePostsOneErrorInsteadOfEos) {
    VideoEncoder video;
    ASSERT_TRUE(video.Start({25, 1}));
    ASSERT_TRUE(video.Send(0, 40, /*invalid_format=*/true));
    video.ExpectError("video conversion");
}

TEST(VideoEncoderTest, UnrecoverableMissingTimestampsFailInsteadOfDroppingFrames) {
    VideoEncoder video;
    ASSERT_TRUE(video.Start({0, 1}));
    ASSERT_TRUE(video.Send(AV_NOPTS_VALUE, 0));
    ASSERT_TRUE(video.Send(AV_NOPTS_VALUE, 0));
    video.ExpectError("video timing");
}

TEST(VideoEncoderTest, PreservesSarAndMatchesDurationsByDisplayPts) {
    VideoEncoder video;
    ASSERT_TRUE(video.Start({25, 1}, {4, 3}));
    const auto& format = video.sink->Format();
    ASSERT_EQ(format.time_base().den, 1000);
    const auto sar = format.AsEncoded().codec_params->sample_aspect_ratio;
    EXPECT_EQ(sar.num, 4);
    EXPECT_EQ(sar.den, 3);
    std::map<int64_t, int64_t> expected;
    int64_t pts = 1000;
    for (int i = 0; i < 12; ++i) {
        const int duration = i < 6 ? 17 : 67;
        expected.emplace(pts, duration);
        ASSERT_TRUE(video.Send(pts, i == 11 ? duration : 0));
        if (i == 4) {
            ASSERT_TRUE(video.Send(pts, 200));  // A genuine duplicate.
        }
        pts += duration;
    }
    ASSERT_TRUE(video.Finish());
    ASSERT_EQ(video.packets.size(), expected.size());
    int64_t last_dts = AV_NOPTS_VALUE;
    for (const auto& packet : video.packets) {
        EXPECT_GT(packet->dts, last_dts);
        last_dts = packet->dts;
        const auto it = expected.find(packet->pts);
        ASSERT_NE(it, expected.end());
        EXPECT_EQ(packet->duration, it->second);
        expected.erase(it);
    }
}

TEST(VideoEncoderTest, RecordingUsesNominalTicksAndLeavesSarUnspecified) {
    VideoEncoder video(/*offline=*/false);
    ASSERT_TRUE(video.Start({25, 1}));
    const auto& format = video.sink->Format();
    EXPECT_EQ(format.time_base().num, 1);
    EXPECT_EQ(format.time_base().den, 25);
    EXPECT_EQ(format.AsEncoded().codec_params->sample_aspect_ratio.num, 0);
    ASSERT_TRUE(video.Send(0, 40));
    ASSERT_TRUE(video.Send(40, 40));
    ASSERT_TRUE(video.Finish());
    ASSERT_EQ(video.packets.size(), 2u);
    EXPECT_EQ(video.packets[0]->duration, 1);
    EXPECT_EQ(video.packets[1]->duration, 1);
}

}  // namespace
}  // namespace mvp::graph
