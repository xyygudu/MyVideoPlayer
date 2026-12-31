// Concurrency primitives of the graph: wakeups that used to be lost, stale
// messages and clock updates across seek epochs.
#include <chrono>
#include <future>
#include <memory>
#include <thread>
#include <utility>

#include <gtest/gtest.h>

#include "graph/link.h"
#include "graph/media_graph.h"
#include "graph/message_bus.h"
#include "graph/port.h"
#include "nodes/audio_mixer_node.h"
#include "nodes/audio_sink_node.h"
#include "nodes/color_effect_node.h"
#include "nodes/decoder_node.h"
#include "nodes/demux_node.h"
#include "nodes/mux_node.h"
#include "nodes/transform_effect_node.h"
#include "nodes/video_compositor_node.h"
#include "nodes/video_sink_node.h"
#include "sync/clock.h"
#include "test_support.h"

namespace mvp {
namespace {

using namespace std::chrono_literals;

class VideoPortNode : public graph::INode {
  public:
    explicit VideoPortNode(PixelFormat format) : format_(format) {}

    void DeclareCaps() override {
        const auto caps = graph::FormatCaps::VideoFrames({format_});
        input.SetCaps(caps);
        output.SetCaps(caps);
    }
    graph::ClockOffer ProvideClock() override {
        ADD_FAILURE() << "Clock arbitration before rejecting incompatible caps";
        return {};
    }
    bool Negotiate() override {
        ADD_FAILURE() << "Node negotiation before rejecting incompatible caps";
        return false;
    }
    bool Prepare() override { return true; }
    bool Start() override { return true; }
    void Flush() override {}
    void Stop() override {}
    std::vector<graph::InputPort*> Inputs() override { return {&input}; }
    std::vector<graph::OutputPort*> Outputs() override { return {&output}; }
    graph::NodeType Type() const override { return graph::NodeType::kTransform; }
    graph::ThreadingMode Threading() const override { return graph::ThreadingMode::kPassive; }
    graph::NodeState State() const override { return graph::NodeState::kIdle; }
    std::string Name() const override { return format_ == PixelFormat::kNV12 ? "NV12" : "D3D11"; }

    graph::InputPort input{this};
    graph::OutputPort output{this};

  private:
    const PixelFormat format_;
};

TEST(MediaGraphTest, RejectsConflictsAfterDeclarationsBeforeClockArbitration) {
    graph::MediaGraph pipeline;
    auto* a = pipeline.AddNode(std::make_unique<VideoPortNode>(PixelFormat::kNV12));
    auto* b = pipeline.AddNode(std::make_unique<VideoPortNode>(PixelFormat::kD3D11));
    auto* output = a->Outputs().front();
    auto* input = b->Inputs().front();
    ASSERT_TRUE(pipeline.Connect(output, input, graph::LinkCapacity::ForFrames(1)));
    ASSERT_TRUE(pipeline.Open());
    EXPECT_TRUE(output->Caps().IsEmpty() && input->Caps().IsEmpty());
    EXPECT_FALSE(pipeline.Negotiate());
    EXPECT_EQ(output->Caps().AsVideo().pixel_formats, std::vector<PixelFormat>{PixelFormat::kNV12});
    EXPECT_EQ(input->Caps().AsVideo().pixel_formats, std::vector<PixelFormat>{PixelFormat::kD3D11});
}

class StageProbeNode : public graph::INode {
  public:
    explicit StageProbeNode(graph::MediaFormat published = {}) : published_(std::move(published)) {}

    bool clock_arbitrated{false};
    bool node_negotiated{false};
    graph::OutputPort output{this};

    graph::ClockOffer ProvideClock() override {
        clock_arbitrated = true;
        return {};
    }
    bool Negotiate() override {
        node_negotiated = true;
        if (published_.media_type() != MediaType::kUnknown) {
            output.SetFormat(published_);
        }
        return true;
    }
    bool Prepare() override { return true; }
    bool Start() override { return true; }
    void Flush() override {}
    void Stop() override {}
    std::vector<graph::InputPort*> Inputs() override { return {}; }
    std::vector<graph::OutputPort*> Outputs() override { return {&output}; }
    graph::NodeType Type() const override { return graph::NodeType::kSource; }
    graph::ThreadingMode Threading() const override { return graph::ThreadingMode::kPassive; }
    graph::NodeState State() const override { return graph::NodeState::kIdle; }
    std::string Name() const override { return "StageProbeNode"; }

  private:
    graph::MediaFormat published_;
};

TEST(MediaGraphTest, DeclaredPacketToFrameMismatchFailsInCapsValidation) {
    {
        graph::MediaGraph video_graph;
        auto* demux = video_graph.AddNode(
            std::make_unique<graph::DemuxNode>(test::MediaPath("h264_aac_25fps.mp4"), 0, -1));
        auto* sink = video_graph.AddNode(std::make_unique<graph::VideoSinkNode>());
        auto* probe = static_cast<StageProbeNode*>(video_graph.AddNode(std::make_unique<StageProbeNode>()));
        ASSERT_TRUE(video_graph.Connect(demux->Outputs()[0], sink->Inputs()[0], graph::LinkCapacity::ForFrames(2)));
        ASSERT_TRUE(video_graph.Open());
        EXPECT_FALSE(video_graph.Negotiate());
        EXPECT_FALSE(probe->clock_arbitrated);
        video_graph.Stop();
    }
    {
        graph::MediaGraph audio_graph;
        auto* demux = audio_graph.AddNode(
            std::make_unique<graph::DemuxNode>(test::MediaPath("audio_only.m4a"), -1, 0));
        auto* sink = audio_graph.AddNode(std::make_unique<graph::AudioSinkNode>());
        auto* probe = static_cast<StageProbeNode*>(audio_graph.AddNode(std::make_unique<StageProbeNode>()));
        ASSERT_TRUE(audio_graph.Connect(demux->Outputs()[0], sink->Inputs()[0], graph::LinkCapacity::ForFrames(2)));
        ASSERT_TRUE(audio_graph.Open());
        EXPECT_FALSE(audio_graph.Negotiate());
        EXPECT_FALSE(probe->clock_arbitrated);
        audio_graph.Stop();
    }
}

TEST(MediaGraphTest, UndeclaredSourcePublishingEncodedAudioFailsInNodeNegotiation) {
    AVCodecParameters* raw_par = avcodec_parameters_alloc();
    ASSERT_NE(raw_par, nullptr);
    raw_par->codec_type = AVMEDIA_TYPE_AUDIO;
    raw_par->codec_id = AV_CODEC_ID_AAC;
    raw_par->sample_rate = 48000;
    av_channel_layout_default(&raw_par->ch_layout, 2);
    const auto encoded_audio =
        graph::MediaFormat::FromStream(AV_CODEC_ID_AAC, {1, 48000}, {}, raw_par, MediaType::kAudio);
    avcodec_parameters_free(&raw_par);

    graph::MediaGraph pipeline;
    auto* source = static_cast<StageProbeNode*>(pipeline.AddNode(std::make_unique<StageProbeNode>(encoded_audio)));
    auto* sink = pipeline.AddNode(std::make_unique<graph::AudioSinkNode>());
    ASSERT_TRUE(pipeline.Connect(source->Outputs()[0], sink->Inputs()[0], graph::LinkCapacity::ForFrames(2)));
    ASSERT_TRUE(pipeline.Open());
    EXPECT_FALSE(pipeline.Negotiate());
    EXPECT_TRUE(source->clock_arbitrated);
    EXPECT_TRUE(source->node_negotiated);
}

TEST(MediaGraphTest, AudioSinkAcceptsUnknownSampleFormatWhenRateAndChannelsAreValid) {
    const auto unknown_sample_fmt =
        graph::MediaFormat::Audio(48000, 2, SampleFormat::kUnknown);
    graph::MediaGraph valid_graph;
    auto* source = valid_graph.AddNode(std::make_unique<StageProbeNode>(unknown_sample_fmt));
    auto* sink = valid_graph.AddNode(std::make_unique<graph::AudioSinkNode>());
    ASSERT_TRUE(valid_graph.Connect(source->Outputs()[0], sink->Inputs()[0], graph::LinkCapacity::ForFrames(2)));
    ASSERT_TRUE(valid_graph.Open());
    EXPECT_TRUE(valid_graph.Negotiate());

    graph::MediaGraph invalid_graph;
    auto* bad_source = invalid_graph.AddNode(
        std::make_unique<StageProbeNode>(graph::MediaFormat::Audio(0, 2, SampleFormat::kUnknown)));
    auto* bad_sink = invalid_graph.AddNode(std::make_unique<graph::AudioSinkNode>());
    ASSERT_TRUE(invalid_graph.Connect(bad_source->Outputs()[0], bad_sink->Inputs()[0],
                                      graph::LinkCapacity::ForFrames(2)));
    ASSERT_TRUE(invalid_graph.Open());
    EXPECT_FALSE(invalid_graph.Negotiate());
}

TEST(MediaGraphTest, EffectsNeverRelayPacketsAcrossMiswiredLinks) {
    {
        graph::MediaGraph packets_into_effect;
        auto* demux = packets_into_effect.AddNode(
            std::make_unique<graph::DemuxNode>(test::MediaPath("h264_aac_25fps.mp4"), 0, -1));
        auto* effect = packets_into_effect.AddNode(std::make_unique<graph::ColorEffectNode>(false));
        auto* sink = packets_into_effect.AddNode(std::make_unique<graph::VideoSinkNode>());
        auto* probe = static_cast<StageProbeNode*>(
            packets_into_effect.AddNode(std::make_unique<StageProbeNode>()));
        ASSERT_TRUE(packets_into_effect.Connect(demux->Outputs()[0], effect->Inputs()[0],
                                                graph::LinkCapacity::ForFrames(2)));
        ASSERT_TRUE(packets_into_effect.Connect(effect->Outputs()[0], sink->Inputs()[0],
                                                graph::LinkCapacity::ForFrames(2)));
        ASSERT_TRUE(packets_into_effect.Open());
        EXPECT_FALSE(packets_into_effect.Negotiate());
        EXPECT_FALSE(probe->clock_arbitrated);
        packets_into_effect.Stop();
    }
    {
        graph::MediaGraph effect_into_mux;
        auto* demux = effect_into_mux.AddNode(
            std::make_unique<graph::DemuxNode>(test::MediaPath("h264_aac_25fps.mp4"), 0, -1));
        auto* decoder = effect_into_mux.AddNode(std::make_unique<graph::DecoderNode>(false));
        auto* effect = effect_into_mux.AddNode(std::make_unique<graph::TransformEffectNode>(false));
        auto* mux = effect_into_mux.AddNode(
            std::make_unique<graph::MuxNode>(test::ScratchPath("miswired_mux.mp4"), true, false));
        auto* probe = static_cast<StageProbeNode*>(
            effect_into_mux.AddNode(std::make_unique<StageProbeNode>()));
        ASSERT_TRUE(effect_into_mux.Connect(demux->Outputs()[0], decoder->Inputs()[0],
                                            graph::LinkCapacity::ForPackets()));
        ASSERT_TRUE(effect_into_mux.Connect(decoder->Outputs()[0], effect->Inputs()[0],
                                            graph::LinkCapacity::ForFrames(2)));
        ASSERT_TRUE(effect_into_mux.Connect(effect->Outputs()[0], mux->Inputs()[0],
                                            graph::LinkCapacity::ForPackets()));
        ASSERT_TRUE(effect_into_mux.Open());
        EXPECT_FALSE(effect_into_mux.Negotiate());
        EXPECT_FALSE(probe->clock_arbitrated);
        EXPECT_TRUE(effect->Inputs()[0]->Caps().IsVideoFrame());
        effect_into_mux.Stop();
    }
}

TEST(MediaGraphTest, DualInputNodesRejectMiswiredSecondaryInputsAtExpectedStage) {
    {
        graph::MediaGraph declared_mismatch;
        auto* main_src = declared_mismatch.AddNode(
            std::make_unique<StageProbeNode>(graph::MediaFormat::Video(64, 64, PixelFormat::kRGB32)));
        auto* demux = declared_mismatch.AddNode(
            std::make_unique<graph::DemuxNode>(test::MediaPath("h264_aac_25fps.mp4"), 0, -1));
        auto* comp = declared_mismatch.AddNode(
            std::make_unique<graph::VideoCompositorNode>(CameraOverlayOptions{}));
        auto* probe = static_cast<StageProbeNode*>(main_src);
        ASSERT_TRUE(declared_mismatch.Connect(main_src->Outputs()[0], comp->Inputs()[0],
                                              graph::LinkCapacity::ForFrames(2)));
        ASSERT_TRUE(declared_mismatch.Connect(demux->Outputs()[0], comp->Inputs()[1],
                                              graph::LinkCapacity::ForFrames(2)));
        ASSERT_TRUE(declared_mismatch.Open());
        EXPECT_FALSE(declared_mismatch.Negotiate());
        EXPECT_FALSE(probe->clock_arbitrated);
        declared_mismatch.Stop();
    }
    {
        graph::MediaGraph undeclared_overlay;
        auto* main_src = undeclared_overlay.AddNode(
            std::make_unique<StageProbeNode>(graph::MediaFormat::Video(64, 64, PixelFormat::kRGB32)));
        auto* bad_overlay = static_cast<StageProbeNode*>(undeclared_overlay.AddNode(
            std::make_unique<StageProbeNode>(graph::MediaFormat::Video(64, 64, PixelFormat::kYUV420P))));
        auto* comp = undeclared_overlay.AddNode(
            std::make_unique<graph::VideoCompositorNode>(CameraOverlayOptions{}));
        ASSERT_TRUE(undeclared_overlay.Connect(main_src->Outputs()[0], comp->Inputs()[0],
                                               graph::LinkCapacity::ForFrames(2)));
        ASSERT_TRUE(undeclared_overlay.Connect(bad_overlay->Outputs()[0], comp->Inputs()[1],
                                               graph::LinkCapacity::ForFrames(2)));
        ASSERT_TRUE(undeclared_overlay.Open());
        EXPECT_FALSE(undeclared_overlay.Negotiate());
        EXPECT_TRUE(bad_overlay->clock_arbitrated);
    }
    {
        graph::MediaGraph undeclared_mixer;
        auto* ok_audio = undeclared_mixer.AddNode(
            std::make_unique<StageProbeNode>(graph::MediaFormat::Audio(48000, 2, SampleFormat::kFloat)));
        auto* bad_second = static_cast<StageProbeNode*>(undeclared_mixer.AddNode(
            std::make_unique<StageProbeNode>(graph::MediaFormat::Video(64, 64, PixelFormat::kRGB32))));
        auto* mixer = undeclared_mixer.AddNode(std::make_unique<graph::AudioMixerNode>(2));
        ASSERT_TRUE(undeclared_mixer.Connect(ok_audio->Outputs()[0], mixer->Inputs()[0],
                                             graph::LinkCapacity::ForFrames(2)));
        ASSERT_TRUE(undeclared_mixer.Connect(bad_second->Outputs()[0], mixer->Inputs()[1],
                                             graph::LinkCapacity::ForFrames(2)));
        ASSERT_TRUE(undeclared_mixer.Open());
        EXPECT_FALSE(undeclared_mixer.Negotiate());
        EXPECT_TRUE(bad_second->clock_arbitrated);
    }
}

TEST(MediaBufferTest, CountsPacketPayloadWithoutPaddingOrTransportMetadata) {
    AVPacketPtr packet;
    ASSERT_TRUE(packet);
    ASSERT_EQ(av_new_packet(packet.get(), 123), 0);
    auto* bytes = packet->data;
    graph::MediaBuffer buffer(std::move(packet));
    EXPECT_EQ(buffer.ByteSize(), 123);
    const graph::MediaBuffer moved(std::move(buffer));
    EXPECT_EQ(buffer.ByteSize(), 0);
    EXPECT_EQ(moved.ByteSize(), 123);
    EXPECT_EQ(moved.AsPacket()->data, bytes);
    EXPECT_EQ(graph::MediaBuffer{}.ByteSize(), 0);
    EXPECT_EQ(graph::MediaBuffer::MakeEos(3).ByteSize(), 0);
}

TEST(LinkTest, OversizePacketBlocksOnlyTheNextPushAndReleasesAllBytes) {
    graph::Link link(graph::LinkCapacity::ForPackets());
    enum class Release { kPop, kTryPop, kFlush };
    for (auto release : {Release::kPop, Release::kTryPop, Release::kFlush}) {
        AVPacketPtr packet;
        ASSERT_TRUE(packet);
        ASSERT_EQ(av_new_packet(packet.get(), static_cast<int>(graph::kPacketQueueBytes + 1)), 0);
        graph::MediaBuffer big(std::move(packet));
        big.set_serial(17);
        auto first = std::async(std::launch::async, [&] { return link.Push(std::move(big)); });
        if (first.wait_for(2s) != std::future_status::ready) {
            link.Abort();
            FAIL() << "An empty link must admit an oversized packet";
        }
        ASSERT_TRUE(first.get());
        auto next = std::async(std::launch::async, [&] { return link.Push(graph::MediaBuffer::MakeEos(18)); });
        EXPECT_EQ(next.wait_for(50ms), std::future_status::timeout);
        if (release == Release::kFlush) {
            link.Flush();
        } else {
            const auto out = release == Release::kPop ? link.Pop() : link.TryPop();
            EXPECT_TRUE(out && out->serial() == 17 && out->ByteSize() == graph::kPacketQueueBytes + 1);
        }
        if (next.wait_for(2s) != std::future_status::ready) {
            link.Abort();
            FAIL() << "Releasing an oversized packet must wake the producer";
        }
        ASSERT_TRUE(next.get());
        const auto eos = link.TryPop();
        ASSERT_TRUE(eos);
        EXPECT_EQ(eos->serial(), 18);
        EXPECT_EQ(link.Size(), 0);
    }
}

// Abort must wake a consumer that is already waiting, whatever the timing
// (Abort used to set its flag without the mutex, so a wakeup could be lost).
TEST(LinkTest, AbortWakesBlockedConsumer) {
    for (int i = 0; i < 200; ++i) {
        graph::Link link(graph::LinkCapacity::ForFrames(1));
        auto popped = std::async(std::launch::async, [&link] { return link.Pop(); });
        std::this_thread::sleep_for(std::chrono::microseconds((i % 5) * 100));
        link.Abort();
        ASSERT_EQ(popped.wait_for(2s), std::future_status::ready) << "iteration " << i;
        EXPECT_FALSE(popped.get().has_value());
    }
}

TEST(LinkTest, AbortWakesBlockedProducer) {
    graph::Link link(graph::LinkCapacity::ForFrames(1));
    ASSERT_TRUE(link.Push(graph::MediaBuffer::MakeEos(0)));
    auto pushed = std::async(std::launch::async,
                             [&link] { return link.Push(graph::MediaBuffer::MakeEos(0)); });
    EXPECT_EQ(pushed.wait_for(50ms), std::future_status::timeout) << "a full link must block";
    link.Abort();
    ASSERT_EQ(pushed.wait_for(2s), std::future_status::ready);
    EXPECT_FALSE(pushed.get());
}

TEST(LinkTest, AbortedLinkStillDrainsQueuedBuffers) {
    graph::Link link(graph::LinkCapacity::ForFrames(2));
    ASSERT_TRUE(link.Push(graph::MediaBuffer::MakeEos(3)));
    link.Abort();
    std::optional<graph::MediaBuffer> buf = link.Pop();
    ASSERT_TRUE(buf.has_value());
    EXPECT_EQ(buf->serial(), 3);
    EXPECT_FALSE(link.Pop().has_value());
}

TEST(MessageBusTest, DeliversInOrderAndShutdownWakesTheConsumer) {
    graph::MessageBus bus;
    bus.Post({graph::GraphMessageType::kFirstFrame, nullptr, 1, {}, 2.5});
    bus.Post({graph::GraphMessageType::kEos, nullptr, 1, {}});

    std::optional<graph::GraphMessage> first = bus.Wait();
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->type, graph::GraphMessageType::kFirstFrame);
    EXPECT_DOUBLE_EQ(first->pts, 2.5);
    std::optional<graph::GraphMessage> second = bus.Wait();
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->type, graph::GraphMessageType::kEos);

    auto waiting = std::async(std::launch::async, [&bus] { return bus.Wait(); });
    EXPECT_EQ(waiting.wait_for(50ms), std::future_status::timeout);
    bus.Shutdown();
    ASSERT_EQ(waiting.wait_for(2s), std::future_status::ready);
    EXPECT_FALSE(waiting.get().has_value());

    bus.Post({graph::GraphMessageType::kError, nullptr, 1, "late"});  // Dropped, never blocks.
    EXPECT_FALSE(bus.Wait().has_value());
}

// A frame decoded before a seek must not drag the clock back (ffplay's serial).
TEST(ClockTest, IgnoresUpdatesFromAnOlderEpoch) {
    Clock clock;
    clock.SetPaused(true);
    clock.Reset(10.0, 2);
    clock.Set(3.0, 1);
    EXPECT_NEAR(clock.Get(), 10.0, 1e-9);
    clock.Set(10.5, 2);
    EXPECT_NEAR(clock.Get(), 10.5, 1e-9);
}

TEST(ClockTest, ExtrapolatesWhileRunning) {
    Clock clock;
    clock.Reset(5.0, 1);
    clock.Set(5.0, 1);
    std::this_thread::sleep_for(100ms);
    const double now = clock.Get();
    EXPECT_GT(now, 5.05);
    EXPECT_LT(now, 5.5);
    clock.SetPaused(true);
    const double frozen = clock.Get();
    std::this_thread::sleep_for(50ms);
    EXPECT_DOUBLE_EQ(clock.Get(), frozen);
}

}  // namespace
}  // namespace mvp
