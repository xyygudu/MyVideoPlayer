// The camera preview with cameras that open only when the test lets them.
#include "recorder/camera_preview_worker.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "capture/camera_source.h"

namespace mvp {
namespace {

using namespace std::chrono_literals;
constexpr auto kTimeout = 5s;

/// The cameras of one test, as the drivers see them.
class FakeCameras {
  public:
    /// Called by a camera: waits until it may open.
    bool Open(const std::string& id) {
        std::unique_lock lock(mutex_);
        opened_.push_back(id);
        most_in_use_ = std::max(most_in_use_, ++in_use_);
        changed_.notify_all();
        changed_.wait_for(lock, kTimeout, [this] { return ready_; });
        if (id == "broken") --in_use_;
        return id != "broken";
    }
    void Close() {
        std::lock_guard lock(mutex_);
        --in_use_;
    }

    void LetThemOpen() {
        std::lock_guard lock(mutex_);
        ready_ = true;
        changed_.notify_all();
    }
    bool WaitUntilOpening(const std::string& id) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, kTimeout, [&] { return !opened_.empty() && opened_.back() == id; });
    }
    std::vector<std::string> Opened() const { std::lock_guard lock(mutex_); return opened_; }
    int InUse() const { std::lock_guard lock(mutex_); return in_use_; }
    int MostInUse() const { std::lock_guard lock(mutex_); return most_in_use_; }

  private:
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    bool ready_{false};
    std::vector<std::string> opened_;
    int in_use_{0};
    int most_in_use_{0};
};

class FakeCamera : public capture::CameraSource {
  public:
    FakeCamera(FakeCameras* cameras, std::string id) : cameras_(cameras), id_(std::move(id)) {}

    bool Open() override { return open_ = cameras_->Open(id_); }
    void Close() override {
        if (open_) cameras_->Close();
        open_ = false;
    }
    int Width() const override { return 64; }
    int Height() const override { return 48; }
    double FrameRate() const override { return 30.0; }
    std::string Description() const override { return id_; }
    ReadStatus Read(uint8_t* dst, int stride) override {
        std::this_thread::sleep_for(2ms);
        constexpr uint8_t kGray[4] = {128, 128, 128, 0};  // Media Foundation leaves the fourth byte at 0
        for (int i = 0; i < stride * Height(); ++i) dst[i] = kGray[i % 4];
        return ReadStatus::kFrame;
    }
    void Interrupt() override {}

  private:
    FakeCameras* const cameras_;
    const std::string id_;
    bool open_{false};
};

class CameraPreviewWorkerTest : public ::testing::Test {
  protected:
    CameraPreviewWorker::Request Preview(const std::string& id) {
        return {id, 64, [this](const CapturedFrame&) { ++frames_; }, [this] { ++failures_; }};
    }
    /// Stops the preview and waits until its camera is free.
    void Release() {
        std::promise<void> released;
        worker_.Stop([&released] { released.set_value(); });
        EXPECT_EQ(released.get_future().wait_for(2 * kTimeout), std::future_status::ready);
    }
    static bool WaitFor(const std::atomic<int>& count) {
        const auto deadline = std::chrono::steady_clock::now() + kTimeout;
        while (count == 0 && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(1ms);
        return count > 0;
    }

    FakeCameras cameras_;
    std::atomic<int> frames_{0};
    std::atomic<int> failures_{0};
    CameraPreviewWorker worker_{[this](const std::string& id) { return std::make_unique<FakeCamera>(&cameras_, id); }};
};

TEST_F(CameraPreviewWorkerTest, TheOwnerNeverWaitsForACameraToOpen) {
    const auto begin = std::chrono::steady_clock::now();
    worker_.Start(Preview("a"));
    ASSERT_TRUE(cameras_.WaitUntilOpening("a"));
    worker_.Stop();
    worker_.Start(Preview("a"));
    EXPECT_LT(std::chrono::steady_clock::now() - begin, kTimeout / 2);  // Opening takes kTimeout until allowed
    EXPECT_EQ(frames_, 0);
    cameras_.LetThemOpen();
    EXPECT_TRUE(WaitFor(frames_));
}

TEST_F(CameraPreviewWorkerTest, StoppingWhileOpeningTellsWhenTheCameraIsFree) {
    worker_.Start(Preview("a"));
    ASSERT_TRUE(cameras_.WaitUntilOpening("a"));
    std::thread driver([this] {
        std::this_thread::sleep_for(50ms);
        cameras_.LetThemOpen();
    });
    Release();
    EXPECT_EQ(cameras_.InUse(), 0);
    Release();  // Nothing is open: told at once
    EXPECT_EQ(cameras_.Opened().size(), size_t{1});
    EXPECT_EQ(frames_, 0);
    EXPECT_EQ(failures_, 0);
    driver.join();
}

TEST_F(CameraPreviewWorkerTest, QuickSwitchingOpensOnlyTheLastCameraOneAtATime) {
    std::atomic<int> last_frames{0};
    worker_.Start(Preview("a"));
    ASSERT_TRUE(cameras_.WaitUntilOpening("a"));
    worker_.Start(Preview("b"));
    worker_.Start({"c", 64, [&](const CapturedFrame&) { ++last_frames; }, [] {}});
    cameras_.LetThemOpen();
    EXPECT_TRUE(WaitFor(last_frames));
    Release();
    EXPECT_EQ(cameras_.Opened(), (std::vector<std::string>{"a", "c"}));
    EXPECT_EQ(cameras_.MostInUse(), 1);
    EXPECT_EQ(frames_, 0);
}

// The byte a camera leaves unused was taken for alpha: a preview nobody could see.
TEST_F(CameraPreviewWorkerTest, PicturesAreOpaque) {
    std::promise<CapturedFrame> first;
    std::atomic<bool> delivered{false};
    cameras_.LetThemOpen();
    worker_.Start({"a", 64, [&](const CapturedFrame& frame) { if (!delivered.exchange(true)) first.set_value(frame); }, [] {}});
    std::future<CapturedFrame> picture = first.get_future();
    const bool shown = picture.wait_for(kTimeout) == std::future_status::ready;
    worker_.Stop();
    ASSERT_TRUE(shown);
    const CapturedFrame frame = picture.get();
    ASSERT_EQ(frame.rgba.size(), size_t{64 * 48 * 4});
    for (size_t i = 0; i < frame.rgba.size(); ++i) {
        ASSERT_EQ(frame.rgba[i], i % 4 == 3 ? 255 : 128) << "byte " << i;
    }
}

TEST_F(CameraPreviewWorkerTest, ReportsACameraThatCannotBeOpenedAndCanTryAgain) {
    cameras_.LetThemOpen();
    worker_.Start(Preview("broken"));
    EXPECT_TRUE(WaitFor(failures_));
    worker_.Start(Preview("a"));
    EXPECT_TRUE(WaitFor(frames_));
    EXPECT_EQ(failures_, 1);
}

}  // namespace
}  // namespace mvp