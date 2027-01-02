// VideoSyncNode against effects of a known cost: when its frames reach the
// screen, compared with the master clock.
#include "nodes/video_sync_node.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "graph/media_graph.h"
#include "sync/clock.h"

namespace mvp::graph {
namespace {

using namespace std::chrono_literals;

constexpr int kFps = 25;
constexpr double kInterval = 1.0 / kFps;

void Spin(double seconds) {
    const double end = Clock::Now() + seconds;
    while (Clock::Now() < end) {
    }
}

/// The parts of a node no fake here cares about.
class FakeNode : public INode {
  public:
    bool Negotiate() override { return true; }
    bool Prepare() override { return true; }
    bool Start() override { return true; }
    void Stop() override {}
    void Flush() override {}
    std::vector<InputPort*> Inputs() override { return {}; }
    std::vector<OutputPort*> Outputs() override { return {}; }
    NodeType Type() const override { return NodeType::kTransform; }
    ThreadingMode Threading() const override { return ThreadingMode::kPassive; }
    NodeState State() const override { return NodeState::kIdle; }
    std::string Name() const override { return "FakeNode"; }
};

/// Stands for the audio device.
class MasterClockNode : public FakeNode {
  public:
    ClockOffer ProvideClock() override { return {clock, 100}; }
    std::shared_ptr<Clock> clock = std::make_shared<Clock>();
};

/// Decodes `frames` frames, each in `cost` seconds.
class FakeDecoder : public FakeNode {
  public:
    FakeDecoder(int frames, double cost) : frames_(frames), cost_(cost) {}

    bool Negotiate() override {
        output_.SetFormat(MediaFormat::Video(16, 16, PixelFormat::kYUV420P, Rational{kFps, 1}));
        return true;
    }
    bool Start() override {
        thread_ = std::thread([this] { Run(); });
        return true;
    }
    void Stop() override {
        if (thread_.joinable()) thread_.join();
    }
    std::vector<OutputPort*> Outputs() override { return {&output_}; }
    ThreadingMode Threading() const override { return ThreadingMode::kActive; }

  private:
    void Run() {
        MediaFramePool pool;
        for (int i = 0; i < frames_; ++i) {
            Spin(cost_);
            MediaBuffer frame(pool.Acquire(16, 16, AV_PIX_FMT_YUV420P), Timestamp{i * kInterval});
            if (!output_.Push(std::move(frame))) return;
        }
        output_.Push(MediaBuffer::MakeEos(0));
    }

    OutputPort output_{this};
    const int frames_;
    const double cost_;
    std::thread thread_;
};

class FakeEffect : public FakeNode {
  public:
    explicit FakeEffect(double cost) : cost_(cost) {}
    void Process(MediaBuffer input, OutputCallback emit) override {
        if (input.IsFrame()) Spin(cost_);
        emit(std::move(input));
    }
    std::vector<InputPort*> Inputs() override { return {&input_}; }
    std::vector<OutputPort*> Outputs() override { return {&output_}; }

  private:
    InputPort input_{this};
    OutputPort output_{this};
    const double cost_;
};

struct Shown {
    double pts;
    double late;  // Seconds behind the master clock
};

class FakeScreen : public FakeNode {
  public:
    explicit FakeScreen(const IClock* master) : master_(master) {}
    void Process(MediaBuffer input, OutputCallback) override {
        if (input.IsFrame()) {
            shown.push_back({input.timestamp().pts, master_->Get() - input.timestamp().pts});
        } else {
            ended.set_value();
        }
    }
    std::vector<InputPort*> Inputs() override { return {&input_}; }

    std::vector<Shown> shown;
    std::promise<void> ended;

  private:
    InputPort input_{this};
    const IClock* const master_;
};

struct Costs {
    double decoding{0.0};
    double effect{0.0};
};

/// Plays `frames` frames and returns what was shown when.
std::vector<Shown> Play(int frames, Costs costs, bool with_audio = true) {
    MediaGraph graph;
    auto* decoder = graph.AddNode(std::make_unique<FakeDecoder>(frames, costs.decoding));
    auto* sync = graph.AddNode(std::make_unique<VideoSyncNode>());
    auto* effect = graph.AddNode(std::make_unique<FakeEffect>(costs.effect));
    auto* audio = static_cast<MasterClockNode*>(graph.AddNode(std::make_unique<MasterClockNode>()));
    const std::shared_ptr<Clock> clock = audio->clock;
    if (!with_audio) audio->clock = nullptr;
    auto* screen = static_cast<FakeScreen*>(graph.AddNode(std::make_unique<FakeScreen>(clock.get())));
    graph.Connect(decoder->Outputs()[0], sync->Inputs()[0], LinkCapacity::ForFrames(3));
    graph.Connect(sync->Outputs()[0], effect->Inputs()[0], LinkCapacity::ForFrames(1));
    graph.Connect(effect->Outputs()[0], screen->Inputs()[0], LinkCapacity::ForFrames(1));
    EXPECT_TRUE(graph.Open() && graph.Negotiate() && graph.Prepare());
    clock->Reset(0.0, 0);
    EXPECT_TRUE(graph.Start());
    EXPECT_EQ(screen->ended.get_future().wait_for(20s), std::future_status::ready);
    graph.Stop();
    return screen->shown;
}

/// Of the second half: the sync needs a moment to settle.
double MedianLateness(const std::vector<Shown>& shown) {
    std::vector<double> late;
    for (size_t i = shown.size() / 2; i < shown.size(); ++i) late.push_back(shown[i].late);
    std::sort(late.begin(), late.end());
    return late.empty() ? 1e9 : late[late.size() / 2];
}

TEST(VideoSyncNodeTest, FramesAreOnScreenInTimeWhateverTheEffectsCost) {
    for (const double cost : {0.0, 0.015, 0.030}) {
        SCOPED_TRACE(cost);
        const std::vector<Shown> shown = Play(40, {0.0, cost});
        EXPECT_EQ(shown.size(), size_t{40});
        EXPECT_LT(std::abs(MedianLateness(shown)), 0.02);
    }
}

TEST(VideoSyncNodeTest, EffectsSlowerThanTheFrameRateCostFramesNotSync) {
    constexpr int kFrames = 75;
    const std::vector<Shown> shown = Play(kFrames, {0.0, 0.1});
    for (size_t i = shown.size() / 2; i + 1 < shown.size(); ++i) {
        EXPECT_LT(shown[i].late, 0.1) << "at " << shown[i].pts;
    }
    EXPECT_GE(shown.size(), size_t{20}) << "3 s leave time for about 30 frames";
    EXPECT_DOUBLE_EQ(shown.back().pts, (kFrames - 1) * kInterval) << "the last picture stays on screen";
}

// Skipping frames would win no time here.
TEST(VideoSyncNodeTest, EveryFrameIsShownWhenOnlyDecodingIsSlow) {
    EXPECT_EQ(Play(25, {0.06, 0.005}).size(), size_t{25});
}

TEST(VideoSyncNodeTest, EveryFrameIsShownWithoutAudioToFollow) {
    EXPECT_EQ(Play(25, {0.0, 0.06}, /*with_audio=*/false).size(), size_t{25});
}

}  // namespace
}  // namespace mvp::graph
