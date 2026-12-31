// Following the default audio device, with a scripted device instead of
// switching the default of the machine the tests run on.
#include "nodes/audio_capture_node.h"

#ifdef _WIN32
#include "capture/win/audio_endpoints.h"
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
}

#include "base/media_frame.h"
#include "graph/node.h"
#include "graph/port.h"
#include "nodes/audio_mixer_node.h"

namespace mvp::graph {
namespace {

using namespace std::chrono_literals;
using ReadStatus = capture::AudioSource::ReadStatus;

/// Each Open() moves on to the "next default device", told apart by its
/// sample rate; the first device ends with `ending`.
class ScriptedSource : public capture::AudioSource {
  public:
    explicit ScriptedSource(ReadStatus ending) : ending_(ending) {}

    bool Open() override {
        ++opened_;
        return true;
    }
    void Close() override {}
    int SampleRate() const override { return opened_ == 1 ? 48000 : 44100; }
    int Channels() const override { return 2; }
    SampleFormat Format() const override { return SampleFormat::kFloat; }
    std::string Description() const override { return "scripted device " + std::to_string(opened_); }

    ReadStatus Read(const FrameSink& sink) override {
        MediaFrame frame = DeviceFrame();
        if (!frame.IsValid()) return ReadStatus::kLost;
        sink(std::move(frame), 0.0);
        return opened_ == 1 && ++reads_ == 3 ? ending_ : ReadStatus::kOk;
    }

  protected:
    MediaFrame DeviceFrame() const {
        MediaFrame frame;
        auto* raw = frame.RawFrame();
        if (!raw) return frame;
        raw->format = Format() == SampleFormat::kFloat ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_S16;
        raw->sample_rate = SampleRate();
        raw->nb_samples = SampleRate() / 100;
        av_channel_layout_default(&raw->ch_layout, Channels());
        if (av_frame_get_buffer(raw, 0) < 0) return {};
        return frame;
    }

  private:
    const ReadStatus ending_;
    int opened_{0};
    int reads_{0};
};

struct DeliveryTrace {
    std::atomic<bool> enabled{false};
    std::array<const AVFrame*, 2> descriptors{};
    std::array<const uint8_t*, 2> samples{};
    std::promise<void> sent;
};

class ChangingDevice : public ScriptedSource {
  public:
    explicit ChangingDevice(DeliveryTrace& trace) : ScriptedSource(ReadStatus::kDefaultChanged), trace_(trace) {}
    int Channels() const override { return SampleRate() == 48000 ? 2 : 1; }
    SampleFormat Format() const override { return SampleRate() == 48000 ? SampleFormat::kFloat : SampleFormat::kS16; }

    ReadStatus Read(const FrameSink& sink) override {
        if (!trace_.enabled || sent_ == 2) return ReadStatus::kOk;
        MediaFrame frame = DeviceFrame();
        if (!frame.IsValid()) return ReadStatus::kLost;
        frame.PlaneData(0)[0] = static_cast<uint8_t>(11 + sent_);
        trace_.descriptors[sent_] = frame.RawFrame();
        trace_.samples[sent_] = frame.PlaneData(0);
        sink(std::move(frame), sent_ == 0 ? -0.005 : 0.01);
        if (++sent_ == 1) return ReadStatus::kDefaultChanged;
        trace_.sent.set_value();
        return ReadStatus::kOk;
    }

  private:
    DeliveryTrace& trace_;
    size_t sent_{0};
};

TEST(AudioCaptureNodeTest, QueuedPacketsRetainDeviceFormatAndSignedAgeAcrossReopen) {
    DeliveryTrace trace;
    auto sent = trace.sent.get_future();
    AudioMixerNode mixer(1);
    auto* input = mixer.Inputs().front();
    AudioCaptureNode node(AudioDeviceKind::kOutput, [&] { return std::make_unique<ChangingDevice>(trace); });
    ASSERT_TRUE(node.Outputs().front()->Connect(input, LinkCapacity::ForFrames(4)));
    ASSERT_TRUE(node.Open() && node.Negotiate() && node.Prepare() && node.Start());
    const auto clock = node.ProvideClock().clock;
    clock->SetPaused(true);
    clock->Set(2.0, 0);
    trace.enabled = true;
    const auto status = sent.wait_for(5s);
    node.Stop();
    ASSERT_EQ(status, std::future_status::ready);

    for (size_t i = 0; i < 2; ++i) {
        const auto queued = input->TryPull();
        ASSERT_TRUE(queued && queued->IsFrame());
        const auto* frame = queued->AsFrame().RawFrame();
        EXPECT_EQ(frame, trace.descriptors[i]);
        EXPECT_EQ(frame->data[0], trace.samples[i]);
        EXPECT_EQ(frame->data[0][0], 11 + i);
        EXPECT_EQ(frame->sample_rate, i == 0 ? 48000 : 44100);
        EXPECT_EQ(frame->nb_samples, i == 0 ? 480 : 441);
        EXPECT_EQ(frame->format, i == 0 ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_S16);
        EXPECT_EQ(frame->ch_layout.u.mask, i == 0 ? AV_CH_LAYOUT_STEREO : AV_CH_LAYOUT_MONO);
        EXPECT_DOUBLE_EQ(queued->timestamp().pts, i == 0 ? 2.005 : 1.99);
    }
}

/// Notes when the second device is first heard; called on the capture thread.
class SwitchDetector : public INode {
  public:
    bool Negotiate() override { return true; }
    bool Prepare() override { return true; }
    bool Start() override { return true; }
    void Stop() override {}
    void Flush() override {}
    void Process(MediaBuffer input, OutputCallback) override {
        if (input.IsFrame() && input.AsFrame().RawFrame()->sample_rate == 44100 && !switched_.exchange(true)) {
            switched_at_.set_value(std::chrono::steady_clock::now());
        }
    }
    std::vector<InputPort*> Inputs() override { return {&input_}; }
    std::vector<OutputPort*> Outputs() override { return {}; }
    NodeType Type() const override { return NodeType::kSink; }
    ThreadingMode Threading() const override { return ThreadingMode::kPassive; }
    NodeState State() const override { return NodeState::kRunning; }
    std::string Name() const override { return "SwitchDetector"; }

    std::future<std::chrono::steady_clock::time_point> SwitchedAt() { return switched_at_.get_future(); }

  private:
    InputPort input_{this};
    std::atomic<bool> switched_{false};
    std::promise<std::chrono::steady_clock::time_point> switched_at_;
};

// Seconds until the node delivers audio of the second device; -1 if never.
double SecondsToSwitch(ReadStatus ending) {
    SwitchDetector detector;
    auto switched_at = detector.SwitchedAt();
    AudioCaptureNode node(AudioDeviceKind::kOutput, [ending] { return std::make_unique<ScriptedSource>(ending); });
    node.Outputs()[0]->Connect(detector.Inputs()[0], LinkCapacity::ForFrames(64));
    if (!node.Open() || !node.Negotiate() || !node.Prepare() || !node.Start()) return -1.0;
    const auto start = std::chrono::steady_clock::now();
    const bool switched = switched_at.wait_for(5s) == std::future_status::ready;
    node.Stop();
    return switched ? std::chrono::duration<double>(switched_at.get() - start).count() : -1.0;
}

TEST(AudioCaptureNodeTest, FollowsANewDefaultDeviceAtOnce) {
    const double seconds = SecondsToSwitch(ReadStatus::kDefaultChanged);
    EXPECT_GE(seconds, 0.0);
    EXPECT_LT(seconds, 0.5);
}

TEST(AudioCaptureNodeTest, RetriesALostDeviceAfterAWhile) {
    const double seconds = SecondsToSwitch(ReadStatus::kLost);
    EXPECT_GE(seconds, 0.9);
    EXPECT_LT(seconds, 3.0);
}

#ifdef _WIN32
TEST(DefaultEndpointListenerTest, HeedsOnlyItsOwnDirectionAndTheConsoleRole) {
    const auto listener = Microsoft::WRL::Make<capture::win::DefaultEndpointListener>(AudioDeviceKind::kOutput);
    listener->OnDefaultDeviceChanged(eCapture, eConsole, L"mic");
    listener->OnDefaultDeviceChanged(eRender, eCommunications, L"headset");
    EXPECT_FALSE(listener->Changed());
    listener->OnDefaultDeviceChanged(eRender, eConsole, L"headphones");
    EXPECT_TRUE(listener->Changed());
}
#endif

}  // namespace
}  // namespace mvp::graph