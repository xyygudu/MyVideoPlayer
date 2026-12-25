// Direct fan-in tests: no demuxer, encoder, external clips or device timing.
#include <chrono>
#include <cstring>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

extern "C" {
#include <libavformat/avformat.h>
}
#include <gtest/gtest.h>

#include "nodes/mux_node.h"
#include "test_support.h"

namespace mvp::graph {
namespace {

using namespace std::chrono_literals;

// Real, uncompressed MOV tracks. Each packet's first byte identifies it at
// the FFmpeg boundary, before the container does its own reordering.
constexpr Rational kVideoClock{1, 25};
constexpr Rational kAudioClock{1, 48000};

MediaBuffer Packet(MediaType type, int id, int64_t dts, std::optional<int64_t> pts = {}) {
    const bool video = type == MediaType::kVideo;
    const auto clock = video ? kVideoClock : kAudioClock;
    AVPacketPtr pkt;
    // 2x2 RGB24, or 480 mono S16 samples.
    if (!pkt || av_new_packet(pkt.get(), video ? 12 : 960) < 0) {
        ADD_FAILURE() << "packet allocation failed";
        return {};
    }
    std::memset(pkt->data, id, pkt->size);
    pkt->dts = dts;
    pkt->pts = pts.value_or(dts);
    pkt->duration = video ? 1 : 480;
    pkt->flags = AV_PKT_FLAG_KEY;
    Timestamp ts{static_cast<double>(pkt->pts) / clock.den, clock};
    return MediaBuffer(std::move(pkt), ts);
}

TEST(LinkReadyTest, PacketAndEosBetweenScanAndWaitCannotBeLost) {
    auto signal = std::make_shared<LinkReadySignal>();
    Link video(LinkCapacity::ForPackets());
    Link audio(LinkCapacity::ForPackets());
    video.BindReadySignal(signal);
    audio.BindReadySignal(signal);

    for (bool eos : {false, true}) {
        std::promise<void> scanned, resume;
        auto consumer = std::async(std::launch::async, [&] {
            const auto before = signal->Snapshot();
            EXPECT_FALSE(video.TryPop());
            EXPECT_FALSE(audio.TryPop());
            scanned.set_value();
            resume.get_future().wait();  // Force the lost-wakeup window.
            signal->Wait(before.generation);
            return !signal->Snapshot().aborted;
        });
        scanned.get_future().wait();
        EXPECT_TRUE(eos ? video.Push(MediaBuffer::MakeEos(0))
                        : audio.Push(Packet(MediaType::kAudio, 1, 0)));
        resume.set_value();
        if (consumer.wait_for(2s) != std::future_status::ready) {
            signal->Abort();  // Release the worker, even on a regression.
            FAIL() << "missed " << (eos ? "EOS" : "packet");
        }
        ASSERT_TRUE(consumer.get());
        auto buf = eos ? video.TryPop() : audio.TryPop();
        ASSERT_TRUE(buf);
        EXPECT_EQ(HasFlag(buf->flags(), BufferFlags::kEos), eos);
    }
}

TEST(LinkReadyTest, EmptyWaitBlocksUntilAbortAndLinksDoNotOwnTheSignal) {
    Link first(LinkCapacity::ForPackets()), second(LinkCapacity::ForPackets());
    auto signal = std::make_shared<LinkReadySignal>();
    std::weak_ptr<LinkReadySignal> lifetime = signal;
    first.BindReadySignal(signal);
    second.BindReadySignal(signal);
    std::promise<void> armed;
    auto waiter = std::async(std::launch::async, [&] {
        const auto before = signal->Snapshot();
        armed.set_value();
        signal->Wait(before.generation);
        return signal->Snapshot().aborted;
    });
    armed.get_future().wait();
    EXPECT_EQ(waiter.wait_for(30ms), std::future_status::timeout);
    second.Abort();
    if (waiter.wait_for(2s) != std::future_status::ready) {
        signal->Abort();
        FAIL() << "empty link abort failed to wake consumer";
    }
    EXPECT_TRUE(waiter.get());
    signal.reset();
    EXPECT_TRUE(lifetime.expired());
    EXPECT_TRUE(first.Push(MediaBuffer::MakeEos(0)));
    first.Abort();

    auto late = std::make_shared<LinkReadySignal>();
    second.BindReadySignal(late);
    EXPECT_TRUE(late->Snapshot().aborted);
}

class ObservedMux final : public MuxNode {
  public:
    ObservedMux(const std::string& path, MuxOptions options) : MuxNode(path, true, true, options) {}

    int reject_id{-1};
    bool capture_only{false};
    bool fail_trailer{false};
    bool fail_close{false};
    std::vector<int> submitted;
    int waits{0};
    int trailers{0};
    int closes{0};
    std::promise<void> waiting;
    std::promise<void> closed;

  private:
    void WaitForInput(uint64_t generation) override {
        if (++waits == 1) waiting.set_value();
        MuxNode::WaitForInput(generation);
    }

    int WriteFrame(AVPacket* pkt) override {
        submitted.push_back(pkt->size ? pkt->data[0] : 0);
        if (submitted.back() == reject_id) return AVERROR(EINVAL);  // No AVIO error.
        if (capture_only) {
            av_packet_unref(pkt);
            return 0;
        }
        return MuxNode::WriteFrame(pkt);
    }

    int WriteTrailer() override {
        ++trailers;
        const int ret = MuxNode::WriteTrailer();
        return fail_trailer ? AVERROR(EIO) : ret;
    }

    int CloseFile() override {
        const int ret = MuxNode::CloseFile();  // Always release the actual handle.
        if (++closes == 1) closed.set_value();
        return fail_close ? AVERROR(EIO) : ret;
    }
};

std::string OutputPath() {
    const auto* test_info = testing::UnitTest::GetInstance()->current_test_info();
    return test::ScratchPath("mux_" + std::string(test_info->name()) + ".mov");
}

struct MuxInputs {
    explicit MuxInputs(MuxOptions options = {false, true}) : path(OutputPath()), mux(path, options) {}

    ~MuxInputs() {
        mux.Stop();  // Join before the observed writer and links are destroyed.
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }

    bool Prepare() {
        mux.Attach(&graph);
        const auto inputs = mux.Inputs();
        if (!graph.Connect(&video, inputs[0], LinkCapacity::ForPackets()) ||
            !graph.Connect(&audio, inputs[1], LinkCapacity::ForPackets())) {
            return false;
        }
        AVCodecParameters v{};
        v.codec_type = AVMEDIA_TYPE_VIDEO;
        v.codec_id = AV_CODEC_ID_RAWVIDEO;
        v.format = AV_PIX_FMT_RGB24;
        v.width = v.height = 2;
        v.sample_aspect_ratio = {4, 3};
        video.SetFormat(MediaFormat::FromStream(v.codec_id, kVideoClock, {25, 1}, &v,
                                                MediaType::kVideo));

        AVCodecParameters a{};
        a.codec_type = AVMEDIA_TYPE_AUDIO;
        a.codec_id = AV_CODEC_ID_PCM_S16LE;
        a.format = AV_SAMPLE_FMT_S16;
        a.sample_rate = kAudioClock.den;
        a.bits_per_coded_sample = 16;
        a.block_align = 2;
        av_channel_layout_default(&a.ch_layout, 1);
        audio.SetFormat(MediaFormat::FromStream(a.codec_id, kAudioClock, {}, &a, MediaType::kAudio));
        av_channel_layout_uninit(&a.ch_layout);
        return mux.Negotiate() && mux.Prepare();
    }

    void EndBoth() {
        EXPECT_TRUE(video.Push(MediaBuffer::MakeEos(0)));
        EXPECT_TRUE(audio.Push(MediaBuffer::MakeEos(0)));
    }

    // Wait for the writer, not Stop(): calling Stop first would turn an
    // expected EOS into cancellation and mask a stuck schedule.
    void JoinWriter() {
        const auto status = mux.closed.get_future().wait_for(3s);
        if (status != std::future_status::ready) {
            video.AbortLink();
            audio.AbortLink();
            ADD_FAILURE() << "writer did not finalize";
        }
        mux.Stop();
        EXPECT_EQ(mux.closes, 1);
    }

    void ExpectVerdict(GraphMessageType type, const std::string& stage = {}) {
        auto result = graph.Bus().WaitFor(0ms);
        ASSERT_TRUE(result);
        EXPECT_EQ(result->source, &mux);
        EXPECT_EQ(result->type, type) << result->detail;
        EXPECT_NE(result->detail.find(stage), std::string::npos) << result->detail;
        EXPECT_FALSE(graph.Bus().WaitFor(0ms));
    }

    std::string path;
    MediaGraph graph;
    OutputPort video{nullptr}, audio{nullptr};
    ObservedMux mux;
};

TEST(MuxReliabilityTest, StopReleasesPreparedFileWithoutWorkerOrTrailer) {
    for (bool fail_close : {false, true}) {
        MuxInputs h;
        h.mux.fail_close = fail_close;
        ASSERT_TRUE(h.Prepare());
        h.mux.Stop();
        h.mux.Stop();
        EXPECT_EQ(h.mux.State(), NodeState::kIdle);
        EXPECT_EQ(h.mux.closes, 1);
        EXPECT_EQ(h.mux.trailers, 0);
        EXPECT_EQ(h.mux.Failed(), fail_close);
        EXPECT_FALSE(h.mux.HasPackets());
        EXPECT_TRUE(std::filesystem::remove(h.path));
    }
}

TEST(MuxReliabilityTest, DirectStopWakesEmptyWriterWithoutLinkAbortOrFalseEos) {
    MuxInputs h;
    ASSERT_TRUE(h.Prepare());
    ASSERT_TRUE(h.mux.Start());
    ASSERT_EQ(h.mux.waiting.get_future().wait_for(2s), std::future_status::ready);
    EXPECT_FALSE(h.graph.Bus().WaitFor(30ms));
    auto stopped = std::async(std::launch::async, [&] { h.mux.Stop(); });
    if (stopped.wait_for(2s) != std::future_status::ready) {
        h.video.AbortLink();
        h.audio.AbortLink();
        FAIL() << "Stop failed to wake mux";
    }
    stopped.get();
    EXPECT_EQ(h.mux.waits, 1);  // No rescanning or timed polling while idle.
    EXPECT_EQ(h.mux.trailers, 1);
    EXPECT_EQ(h.mux.closes, 1);
    EXPECT_FALSE(h.mux.HasPackets());
    EXPECT_FALSE(h.mux.Failed());
    EXPECT_FALSE(h.graph.Bus().WaitFor(0ms));
}

TEST(MuxReliabilityTest, AbortTakesPriorityOverQueuedPacketsAndEos) {
    MuxInputs h;
    ASSERT_TRUE(h.Prepare());
    ASSERT_TRUE(h.video.Push(Packet(MediaType::kVideo, 1, 0)));
    h.EndBoth();
    h.audio.AbortLink();
    ASSERT_TRUE(h.mux.Start());
    h.JoinWriter();
    EXPECT_TRUE(h.mux.submitted.empty());
    EXPECT_FALSE(h.mux.HasPackets());
    EXPECT_FALSE(h.mux.Failed());
    EXPECT_FALSE(h.graph.Bus().WaitFor(0ms));
}

TEST(MuxReliabilityTest, SideDataAloneDoesNotMakeCancellationPlayable) {
    MuxInputs h;
    ASSERT_TRUE(h.Prepare());
    h.mux.capture_only = true;
    AVPacketPtr pkt;
    ASSERT_NE(av_packet_new_side_data(pkt.get(), AV_PKT_DATA_NEW_EXTRADATA, 1), nullptr);
    ASSERT_TRUE(h.video.Push(MediaBuffer(std::move(pkt), {0.0, kVideoClock})));
    ASSERT_TRUE(h.mux.Start());
    ASSERT_EQ(h.mux.waiting.get_future().wait_for(2s), std::future_status::ready);
    h.mux.Stop();
    EXPECT_EQ(h.mux.submitted.size(), 1u);
    EXPECT_FALSE(h.mux.HasPackets());
    EXPECT_FALSE(h.mux.Failed());
}

TEST(MuxReliabilityTest, DrainsBeyondQueueLimitWhileOtherStreamIsSilent) {
    constexpr int kFrames = kPacketQueueCount + 50;
    std::promise<void> written;
    int count = 0;
    MuxInputs h;
    ASSERT_TRUE(h.Prepare());
    h.mux.SetProgressHook([&](double) {
        if (++count == kFrames) written.set_value();
    });
    // TryPull must retain the same stale-epoch and malformed-buffer filtering as Pull.
    ASSERT_TRUE(h.video.Push(MediaBuffer::MakeEos(1)));
    ASSERT_TRUE(h.video.Push(MediaBuffer{}));
    ASSERT_TRUE(h.mux.Start());
    auto producer = std::async(std::launch::async, [&] {
        for (int i = 0; i < kFrames; ++i) {
            if (!h.video.Push(Packet(MediaType::kVideo, i, i))) return false;
        }
        return true;
    });
    if (written.get_future().wait_for(3s) != std::future_status::ready) {
        h.video.AbortLink();
        h.audio.AbortLink();
        FAIL() << "video stalled waiting for audio";
    }
    ASSERT_TRUE(producer.get());
    EXPECT_FALSE(h.graph.Bus().WaitFor(0ms));
    ASSERT_TRUE(h.video.Push(MediaBuffer::MakeEos(0)));
    ASSERT_TRUE(h.audio.Push(Packet(MediaType::kAudio, 42, kFrames * 1920)));
    ASSERT_TRUE(h.audio.Push(MediaBuffer::MakeEos(0)));
    h.JoinWriter();
    h.ExpectVerdict(GraphMessageType::kEos);
    EXPECT_FALSE(h.mux.Failed());
    EXPECT_TRUE(h.mux.HasPackets());
    EXPECT_EQ(h.mux.trailers, 1);
    ASSERT_EQ(h.mux.submitted.size(), kFrames + 1);
    for (int i = 0; i < kFrames; ++i) EXPECT_EQ(h.mux.submitted[i], i % 256);
    EXPECT_EQ(h.mux.submitted.back(), 42);
}

TEST(MuxReliabilityTest, AvailableHeadsUseNativeDecodeTimesAndKeepStreamFifo) {
    std::vector<double> progress;
    MuxInputs h;
    ASSERT_TRUE(h.Prepare());
    h.mux.SetProgressHook([&](double pts) { progress.push_back(pts); });
    // Native DTS in ms: video 40,80; audio 20,60. Video presentation is reversed.
    ASSERT_TRUE(h.video.Push(Packet(MediaType::kVideo, 1, 1, 4)));
    ASSERT_TRUE(h.video.Push(Packet(MediaType::kVideo, 2, 2, 2)));
    ASSERT_TRUE(h.audio.Push(Packet(MediaType::kAudio, 3, 960)));
    ASSERT_TRUE(h.audio.Push(Packet(MediaType::kAudio, 4, 2880)));
    h.EndBoth();
    ASSERT_TRUE(h.mux.Start());
    h.JoinWriter();
    h.ExpectVerdict(GraphMessageType::kEos);
    EXPECT_EQ(h.mux.submitted, (std::vector<int>{3, 1, 4, 2}));
    EXPECT_EQ(progress, (std::vector<double>{0.16, 0.08}));
    EXPECT_EQ(h.mux.trailers, 1);
}

TEST(MuxReliabilityTest, MissingDtsFallsBackToPtsThenRoundRobin) {
    MuxInputs h;
    ASSERT_TRUE(h.Prepare());
    h.mux.capture_only = true;  // Do not depend on FFmpeg accepting undated MOV packets.
    ASSERT_TRUE(h.video.Push(Packet(MediaType::kVideo, 1, 1)));
    ASSERT_TRUE(h.video.Push(Packet(MediaType::kVideo, 2, AV_NOPTS_VALUE)));
    ASSERT_TRUE(h.audio.Push(Packet(MediaType::kAudio, 3, AV_NOPTS_VALUE, 960)));
    ASSERT_TRUE(h.audio.Push(Packet(MediaType::kAudio, 4, AV_NOPTS_VALUE)));
    h.EndBoth();
    ASSERT_TRUE(h.mux.Start());
    h.JoinWriter();
    EXPECT_EQ(h.mux.submitted, (std::vector<int>{3, 1, 4, 2}));
}

TEST(MuxReliabilityTest, OfflineRejectsEmptySelectedTrackEvenWithOtherMedia) {
    MuxInputs h;
    ASSERT_TRUE(h.Prepare());
    ASSERT_TRUE(h.video.Push(Packet(MediaType::kVideo, 1, 0)));
    h.EndBoth();
    ASSERT_TRUE(h.mux.Start());
    h.JoinWriter();
    h.ExpectVerdict(GraphMessageType::kError, "audio");
    EXPECT_TRUE(h.mux.HasPackets());
    EXPECT_TRUE(h.mux.Failed());
    EXPECT_EQ(h.mux.trailers, 1);
}

TEST(MuxReliabilityTest, PacketRejectionWithHealthyIoIsFatalOnlyOffline) {
    for (bool offline : {true, false}) {
        MuxInputs h({false, offline});
        ASSERT_TRUE(h.Prepare());
        h.mux.reject_id = 1;
        h.mux.fail_close = offline;  // A later failure must not replace the first write error.
        ASSERT_TRUE(h.video.Push(Packet(MediaType::kVideo, 1, 0)));
        ASSERT_TRUE(h.video.Push(Packet(MediaType::kVideo, 2, 1)));
        h.EndBoth();  // Empty audio must remain permissible for recordings.
        ASSERT_TRUE(h.mux.Start());
        h.JoinWriter();
        EXPECT_EQ(h.mux.Failed(), offline);
        EXPECT_EQ(h.mux.HasPackets(), !offline);
        if (offline) {
            h.ExpectVerdict(GraphMessageType::kError, "av_interleaved_write_frame failed for video");
            EXPECT_EQ(h.mux.submitted, (std::vector<int>{1}));
        } else {
            h.ExpectVerdict(GraphMessageType::kEos);
            EXPECT_EQ(h.mux.submitted, (std::vector<int>{1, 2}));
        }
    }
}

TEST(MuxReliabilityTest, AbortFinishesOnlyPendingPacketAndRetainsWriteFailure) {
    for (bool reject : {false, true}) {
        MuxInputs h;
        ASSERT_TRUE(h.Prepare());
        if (reject) h.mux.reject_id = 2;
        ASSERT_TRUE(h.video.Push(Packet(MediaType::kVideo, 1, 0)));
        ASSERT_TRUE(h.audio.Push(Packet(MediaType::kAudio, 2, 480)));
        ASSERT_TRUE(h.audio.Push(Packet(MediaType::kAudio, 3, 960)));
        // The first scan has already pulled 2, but 3 is still in the link.
        h.mux.SetProgressHook([&](double) { h.video.AbortLink(); });
        ASSERT_TRUE(h.mux.Start());
        h.JoinWriter();
        EXPECT_EQ(h.mux.submitted, (std::vector<int>{1, 2}));
        EXPECT_EQ(h.audio.GetLink()->Size(), 1);
        EXPECT_EQ(h.mux.trailers, 1);
        EXPECT_TRUE(h.mux.HasPackets());
        EXPECT_EQ(h.mux.Failed(), reject);
        EXPECT_FALSE(h.graph.Bus().WaitFor(0ms));
        if (!reject) {
            AVFormatContext* input = nullptr;
            ASSERT_GE(avformat_open_input(&input, h.path.c_str(), nullptr, nullptr), 0);
            EXPECT_EQ(input->nb_streams, 2u);
            if (input->nb_streams) {
                const auto sar = input->streams[0]->sample_aspect_ratio;
                EXPECT_EQ(sar.num, 4);
                EXPECT_EQ(sar.den, 3);
            }
            avformat_close_input(&input);
        }
    }
}

TEST(MuxReliabilityTest, TrailerAndCloseFailuresSurviveEosAndCancellation) {
    for (bool cancel : {false, true}) {
        for (bool trailer : {false, true}) {
            SCOPED_TRACE(testing::Message() << "cancel=" << cancel << " trailer=" << trailer);
            MuxInputs h;
            ASSERT_TRUE(h.Prepare());
            h.mux.fail_trailer = trailer;
            h.mux.fail_close = !trailer;
            ASSERT_TRUE(h.video.Push(Packet(MediaType::kVideo, 1, 0)));
            ASSERT_TRUE(h.audio.Push(Packet(MediaType::kAudio, 2, 480)));
            h.EndBoth();
            if (cancel) h.mux.SetProgressHook([&](double) { h.audio.AbortLink(); });
            ASSERT_TRUE(h.mux.Start());
            h.JoinWriter();
            EXPECT_TRUE(h.mux.HasPackets());
            EXPECT_TRUE(h.mux.Failed());
            EXPECT_EQ(h.mux.trailers, 1);
            if (cancel) {
                EXPECT_FALSE(h.graph.Bus().WaitFor(0ms));
            } else {
                h.ExpectVerdict(GraphMessageType::kError, trailer ? "av_write_trailer" : "closing");
            }
        }
    }
}

}  // namespace
}  // namespace mvp::graph
