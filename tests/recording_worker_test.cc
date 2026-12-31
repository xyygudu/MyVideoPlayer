// Preparing, starting and cancelling recordings of the real screen, with
// devices that open only when the test lets them.
#include "recorder/recording_worker.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
}

#include "base/ffmpeg_utils.h"
#include "test_support.h"

namespace mvp {
namespace {

using namespace std::chrono_literals;
constexpr auto kTimeout = 10s;

/// Holds the devices back while they open; counts the open ones.
class Gate {
  public:
    void Pass() {
        std::unique_lock lock(mutex_);
        ++in_use_;
        changed_.notify_all();
        changed_.wait_for(lock, kTimeout, [this] { return open_; });
    }
    void Leave() {
        std::lock_guard lock(mutex_);
        --in_use_;
    }
    void Open() {
        std::lock_guard lock(mutex_);
        open_ = true;
        changed_.notify_all();
    }
    bool WaitUntilSomeoneIsOpening() {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, kTimeout, [this] { return in_use_ > 0; });
    }
    int InUse() {
        std::lock_guard lock(mutex_);
        return in_use_;
    }

  private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool open_{false};
    int in_use_{0};
};

class SlowCamera : public capture::CameraSource {
  public:
    SlowCamera(Gate* gate, bool works) : gate_(gate), works_(works) {}

    bool Open() override {
        gate_->Pass();
        if (!works_) gate_->Leave();
        return open_ = works_;
    }
    void Close() override {
        if (open_) gate_->Leave();
        open_ = false;
    }
    int Width() const override { return 64; }
    int Height() const override { return 48; }
    double FrameRate() const override { return 30.0; }
    std::string Description() const override { return "slow camera"; }
    ReadStatus Read(uint8_t* dst, int stride) override {
        std::this_thread::sleep_for(10ms);
        std::fill_n(dst, static_cast<size_t>(stride) * Height(), uint8_t{128});
        return ReadStatus::kFrame;
    }
    void Interrupt() override {}

  private:
    Gate* const gate_;
    const bool works_;
    bool open_{false};
};

/// Delivers a constant signal in 10 ms packets.
class SteadyMicrophone : public capture::AudioSource {
  public:
    bool Open() override { return true; }
    void Close() override {}
    int SampleRate() const override { return 48000; }
    int Channels() const override { return 2; }
    SampleFormat Format() const override { return SampleFormat::kFloat; }
    std::string Description() const override { return "steady microphone"; }
    ReadStatus Read(const FrameSink& sink) override {
        MediaFrame frame;
        auto* raw = frame.RawFrame();
        if (!raw) return ReadStatus::kLost;
        raw->format = AV_SAMPLE_FMT_FLT;
        raw->sample_rate = SampleRate();
        raw->nb_samples = 480;
        av_channel_layout_default(&raw->ch_layout, Channels());
        if (av_frame_get_buffer(raw, 0) < 0) return ReadStatus::kLost;
        std::fill_n(reinterpret_cast<float*>(frame.PlaneData(0)), raw->nb_samples * Channels(), 0.5f);
        sink(std::move(frame), 0.01);
        return ReadStatus::kOk;
    }
};

class RecordingWorkerTest : public ::testing::Test {
  protected:
    void SetUp() override {
        options_.video.mode = CaptureMode::kRegion;
        options_.video.region = {0, 0, 320, 240};
        options_.video_encoder.codec_name = "libx264";
        options_.audio_encoder.codec_name = "aac";
        options_.audio_encoder.bitrate_bps = 128000;
        options_.camera.enabled = true;
        options_.output_path = test::ScratchPath("recording_worker.mp4");
        worker_.emplace(CaptureDeviceFactory{
            [](AudioDeviceKind, const std::string&) { return std::make_unique<SteadyMicrophone>(); },
            [this](const std::string&) { return std::make_unique<SlowCamera>(&gate_, camera_works_); }});
        worker_->SetStateCallback([this](RecorderState state) { Note([&] { states_.push_back(state); }); });
        worker_->SetCompletionCallback([this](RecordResult result) { Note([&] { results_.push_back(result); }); });
    }

    bool WaitForState(RecorderState state) {
        return Await([&] { return std::find(states_.begin(), states_.end(), state) != states_.end(); });
    }
    /// The result of the `count`-th recording.
    std::optional<RecordResult> WaitForResult(size_t count = 1) {
        if (!Await([&] { return results_.size() >= count; })) return std::nullopt;
        std::lock_guard lock(mutex_);
        return results_[count - 1];
    }
    bool FileExists() const { return std::filesystem::exists(options_.output_path); }

    Gate gate_;
    bool camera_works_{true};
    RecordOptions options_;

    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<RecorderState> states_;
    std::vector<RecordResult> results_;

    std::optional<RecordingWorker> worker_;  // Last: its thread uses the members above

  private:
    void Note(const std::function<void()>& change) {
        std::lock_guard lock(mutex_);
        change();
        changed_.notify_all();
    }
    bool Await(const std::function<bool()>& condition) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, kTimeout, condition);
    }
};

TEST_F(RecordingWorkerTest, TheOwnerNeverWaitsForTheDevices) {
    const auto begin = std::chrono::steady_clock::now();
    ASSERT_TRUE(worker_->Prepare(options_));
    ASSERT_TRUE(gate_.WaitUntilSomeoneIsOpening());
    EXPECT_EQ(worker_->State(), RecorderState::kPreparing);
    EXPECT_FALSE(worker_->Prepare(options_)) << "one recording at a time";
    EXPECT_EQ(worker_->Stats().elapsed_seconds, 0.0);
    worker_->Start();  // Takes effect once the camera is open
    EXPECT_LT(std::chrono::steady_clock::now() - begin, kTimeout / 2);  // Opening takes kTimeout until allowed

    gate_.Open();
    ASSERT_TRUE(WaitForState(RecorderState::kRecording));
    EXPECT_TRUE(worker_->Sources().camera);
    std::this_thread::sleep_for(300ms);
    worker_->Stop();
    EXPECT_EQ(WaitForResult(), RecordResult::kSucceeded);
    EXPECT_TRUE(FileExists());
}

TEST_F(RecordingWorkerTest, CancellingWhileOpeningFreesTheDevicesAndLeavesNoFile) {
    ASSERT_TRUE(worker_->Prepare(options_));
    ASSERT_TRUE(gate_.WaitUntilSomeoneIsOpening());
    worker_->Stop();
    EXPECT_EQ(worker_->State(), RecorderState::kStopping);
    gate_.Open();
    EXPECT_EQ(WaitForResult(), RecordResult::kCancelled);
    EXPECT_EQ(gate_.InUse(), 0);
    EXPECT_FALSE(FileExists());
    EXPECT_TRUE(states_.empty());

    ASSERT_TRUE(worker_->Prepare(options_));
    worker_->Start();
    ASSERT_TRUE(WaitForState(RecorderState::kRecording));
    worker_->Stop();
    EXPECT_EQ(WaitForResult(2), RecordResult::kSucceeded);
}

TEST_F(RecordingWorkerTest, CancellingLeavesNoFileInAnyState) {
    gate_.Open();
    ASSERT_TRUE(worker_->Prepare(options_));
    ASSERT_TRUE(WaitForState(RecorderState::kReady));
    EXPECT_TRUE(FileExists());
    worker_->Cancel();
    EXPECT_EQ(WaitForResult(1), RecordResult::kCancelled);
    EXPECT_FALSE(FileExists());

    ASSERT_TRUE(worker_->Prepare(options_));
    worker_->Start();
    ASSERT_TRUE(WaitForState(RecorderState::kRecording));
    std::this_thread::sleep_for(200ms);
    worker_->Cancel();
    EXPECT_EQ(WaitForResult(2), RecordResult::kCancelled);
    EXPECT_FALSE(FileExists());
    EXPECT_EQ(gate_.InUse(), 0);
}

TEST_F(RecordingWorkerTest, DestructionWhileOpeningReportsNothing) {
    ASSERT_TRUE(worker_->Prepare(options_));
    ASSERT_TRUE(gate_.WaitUntilSomeoneIsOpening());
    std::thread driver([this] {
        std::this_thread::sleep_for(50ms);
        gate_.Open();
    });
    worker_.reset();
    driver.join();
    EXPECT_EQ(gate_.InUse(), 0);
    EXPECT_TRUE(results_.empty());
    EXPECT_FALSE(FileExists());
}

TEST_F(RecordingWorkerTest, TellsBeforeTheStartWhichDeviceIsMissing) {
    camera_works_ = false;
    gate_.Open();
    ASSERT_TRUE(worker_->Prepare(options_));
    ASSERT_TRUE(WaitForState(RecorderState::kReady));
    EXPECT_FALSE(worker_->Sources().camera);
    worker_->Cancel();
    EXPECT_EQ(WaitForResult(), RecordResult::kCancelled);
}

TEST_F(RecordingWorkerTest, AVolumeSetWhileOpeningCounts) {
    options_.microphone.enabled = true;
    ASSERT_TRUE(worker_->Prepare(options_));
    ASSERT_TRUE(gate_.WaitUntilSomeoneIsOpening());
    worker_->SetVolume(AudioSourceKind::kMicrophone, 0.5f);
    worker_->Start();
    gate_.Open();
    ASSERT_TRUE(WaitForState(RecorderState::kRecording));
    std::this_thread::sleep_for(300ms);
    EXPECT_NEAR(worker_->Stats().microphone_level, 0.25f, 0.02f);
    worker_->Cancel();
    EXPECT_EQ(WaitForResult(), RecordResult::kCancelled);
}

}  // namespace
}  // namespace mvp