// Following the default audio device, with a scripted device instead of
// switching the default of the machine the tests run on.
#include "nodes/audio_capture_node.h"

#ifdef _WIN32
#include "capture/win/audio_endpoints.h"
#endif

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
}

#include "base/ffmpeg_utils.h"
#include "graph/node.h"
#include "graph/port.h"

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
    int SampleFormat() const override { return AV_SAMPLE_FMT_FLT; }
    std::string Description() const override { return "scripted device " + std::to_string(opened_); }

    ReadStatus Read(const PacketSink& sink) override {
        AVFramePtr frame;
        frame->format = AV_SAMPLE_FMT_FLT;
        frame->sample_rate = SampleRate();
        frame->nb_samples = 480;
        av_channel_layout_default(&frame->ch_layout, 2);
        av_frame_get_buffer(frame.get(), 0);
        sink(frame.get(), 0.0);
        return opened_ == 1 && ++reads_ == 3 ? ending_ : ReadStatus::kOk;
    }

  private:
    const ReadStatus ending_;
    int opened_{0};
    int reads_{0};
};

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