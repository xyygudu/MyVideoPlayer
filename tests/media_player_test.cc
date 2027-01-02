// MediaPlayer end to end: a real pipeline rendering into a hidden window,
// observed through the public API (state, position, captured frames).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <spdlog/spdlog.h>

#include "mvp/media_player.h"
#include "test_support.h"

namespace mvp {
namespace {

using namespace std::chrono_literals;
using test::MeanLuma;
using test::WaitUntil;

constexpr char kMainClip[] = "h264_aac_25fps.mp4";  // 6 s, 640x360, 25 fps, B-frames

const EffectParam* FindParam(const std::vector<EffectInfo>& effects, const std::string& effect_id,
                             const std::string& param_id) {
    for (const EffectInfo& effect : effects) {
        for (const EffectParam& param : effect.params) {
            if (effect.effect_id == effect_id && param.id == param_id) {
                return &param;
            }
        }
    }
    return nullptr;
}

class MediaPlayerTest : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_NE(window_.handle(), nullptr);
        player_.SetWindowHandle(window_.handle());
        player_.NotifyWindowResized(640, 360);
    }

    void TearDown() override { player_.Close(); }

    void OpenAndPlay(const std::string& clip) { OpenAndPlayFile(test::MediaPath(clip)); }

    void OpenAndPlayFile(const std::string& path) {
        ASSERT_TRUE(player_.Open(path));
        player_.Play();
        ASSERT_TRUE(WaitUntil([this] { return player_.GetPipelineInfo().frames_presented > 0; }, 5s))
            << "no frame presented";
    }

    bool WaitForPosition(double seconds, std::chrono::milliseconds timeout = 10s) {
        return WaitUntil([&] { return player_.CurrentPosition() >= seconds; }, timeout);
    }

    bool WaitForState(PlaybackState state, std::chrono::milliseconds timeout = 10s) {
        return WaitUntil([&] { return player_.State() == state; }, timeout);
    }

    // Pauses and returns the frame on screen once it no longer changes.
    CapturedFrame PauseAndCapture() {
        player_.Pause();
        test::PumpFor(300ms);
        return player_.CaptureFrame();
    }

    // Waits for the paused frame to be redrawn so that `accept` holds.
    bool WaitForRedraw(const std::function<bool(const CapturedFrame&)>& accept, CapturedFrame* shown) {
        return WaitUntil([&] {
            *shown = player_.CaptureFrame();
            return shown->width > 0 && accept(*shown);
        }, 5s);
    }

    test::HiddenWindow window_{640, 360};
    MediaPlayer player_;  // Declared after the window: destroyed first.
};

TEST_F(MediaPlayerTest, PlaysToTheEndThenReplaysFromTheStart) {
    std::atomic<int> finished{0};
    player_.SetPlaybackFinishedCallback([&finished] { ++finished; });
    OpenAndPlay(kMainClip);
    player_.Seek(player_.Duration() - 1.0);

    ASSERT_TRUE(WaitForState(PlaybackState::kFinished));
    EXPECT_EQ(finished.load(), 1);

    player_.Play();
    EXPECT_EQ(player_.State(), PlaybackState::kPlaying);
    EXPECT_TRUE(WaitUntil([&] {
        const double pos = player_.CurrentPosition();
        return pos > 0.3 && pos < 3.0;
    }, 5s));
}

// After a seek past the last frame the software decoder must not keep
// skipping frames: the replay shows every frame again.
TEST_F(MediaPlayerTest, SoftwareDecodeReplaysEveryFrameAfterSeekingPastTheEnd) {
    PlayerOptions options;
    options.hardware_decode = false;
    player_.SetOptions(options);
    OpenAndPlay(kMainClip);
    EXPECT_FALSE(player_.GetPipelineInfo().hardware_decoding);

    player_.Seek(player_.Duration() + 1.0);
    ASSERT_TRUE(WaitForState(PlaybackState::kFinished));
    player_.Play();
    ASSERT_TRUE(WaitForPosition(0.5));
    const int64_t start = player_.GetPipelineInfo().frames_presented;
    ASSERT_TRUE(WaitForPosition(2.5));
    const int64_t shown = player_.GetPipelineInfo().frames_presented - start;
    EXPECT_GE(shown, 40) << "2 s at 25 fps is 50 frames";
}

// --- Seek modes ---

// The clip has a keyframe every 2 s.
TEST_F(MediaPlayerTest, KeyframeSeekShowsAnEarlierPictureThanAnExactOne) {
    constexpr double kTarget = 13.7;
    OpenAndPlay("long_30s.mp4");
    player_.Pause();

    player_.Seek(kTarget, SeekMode::kKeyframe);
    EXPECT_DOUBLE_EQ(player_.CurrentPosition(), kTarget);
    CapturedFrame shown;
    ASSERT_TRUE(WaitForRedraw([](const CapturedFrame& f) { return f.pts > 10.0; }, &shown));
    EXPECT_LT(shown.pts, kTarget - 0.1);
    EXPECT_GE(shown.pts, kTarget - 2.0);

    player_.Seek(kTarget, SeekMode::kExact);
    EXPECT_TRUE(WaitForRedraw([&](const CapturedFrame& f) { return std::abs(f.pts - kTarget) < 0.05; }, &shown))
        << "shows " << shown.pts;
    EXPECT_EQ(player_.State(), PlaybackState::kPaused);
}

// Neighbouring frames include some no other frame refers to. Decoders skip
// those on the way to the target, but the target itself may be one.
TEST_F(MediaPlayerTest, ExactSeekLandsOnEveryKindOfFrame) {
    constexpr double kInterval = 0.04;
    for (const bool hardware : {true, false}) {
        SCOPED_TRACE(hardware ? "hardware" : "software");
        PlayerOptions options;
        options.hardware_decode = hardware;
        player_.SetOptions(options);
        OpenAndPlay("long_30s.mp4");
        PauseAndCapture();
        for (int frame = 325; frame < 334; ++frame) {
            const int64_t before = player_.GetPipelineInfo().frames_presented;
            player_.Seek((frame - 0.5) * kInterval);
            ASSERT_TRUE(WaitUntil([&] { return player_.GetPipelineInfo().frames_presented > before; }, 5s));
            EXPECT_NEAR(player_.CaptureFrame().pts, frame * kInterval, 0.001);
        }
        player_.Close();
    }
}

// Demuxers go to a keyframe by decoding time, or without an index to anywhere
// between two: the next keyframe they came across was often shown too late.
TEST_F(MediaPlayerTest, ExactSeekLandsOnTheTargetInEveryContainer) {
    constexpr double kInterval = 0.04;
    for (const char* clip : {"open_gop.mp4", "ts_offset10.ts", "mpeg2_mp2.ts"}) {
        SCOPED_TRACE(clip);
        OpenAndPlay(clip);
        PauseAndCapture();
        for (const double target : {0.31, 1.3, 1.86, 1.9, 1.94, 2.5, 3.7, 0.0, 0.9}) {
            const int64_t before = player_.GetPipelineInfo().frames_presented;
            player_.Seek(target);
            EXPECT_TRUE(WaitUntil([&] { return player_.GetPipelineInfo().frames_presented > before; }, 2s)) << target;
            const double shown = player_.CaptureFrame().pts;
            EXPECT_GE(shown, target - 0.001);
            EXPECT_LE(shown, target + kInterval + 0.001);
        }
        player_.Close();
    }
}

// Each seek used to discard the picture the one before was about to show, so
// the screen stood still for as long as the requests kept coming.
TEST_F(MediaPlayerTest, EndlessKeyframeSeeksKeepShowingPictures) {
    OpenAndPlay("long_30s.mp4");
    player_.Pause();
    test::PumpFor(100ms);

    const int64_t before = player_.GetPipelineInfo().frames_presented;
    const auto start = std::chrono::steady_clock::now();
    double target = 0.0;
    for (auto elapsed = 0ms; elapsed < 1000ms;
         elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start)) {
        target = 2.0 + elapsed.count() * 0.025;
        player_.Seek(target, SeekMode::kKeyframe);
        EXPECT_DOUBLE_EQ(player_.CurrentPosition(), target);
    }
    EXPECT_GE(player_.GetPipelineInfo().frames_presented - before, 10);

    CapturedFrame shown;
    EXPECT_TRUE(WaitForRedraw([&](const CapturedFrame& f) { return f.pts > target - 2.0 && f.pts <= target; }, &shown))
        << "the newest request was lost: shows " << shown.pts << ", wanted " << target;
}

// --- Files that end before the length they claim ---

// An incomplete download of a 30 s clip: claims 30 s, holds roughly the first 12 s.
std::string TruncatedCopy(const std::string& clip) {
    const std::string path = test::ScratchPath("truncated_" + clip);
    std::filesystem::copy_file(test::MediaPath(clip), path);
    std::filesystem::resize_file(path, std::filesystem::file_size(path) * 2 / 5);
    return path;
}

// Such a seek used to show nothing and report a position the file does not have.
TEST_F(MediaPlayerTest, SeekPastTheEndOfATruncatedFileShowsItsLastPicture) {
    for (const char* clip : {"index_at_end.mkv", "index_at_start.mp4"}) {
        SCOPED_TRACE(clip);
        OpenAndPlayFile(TruncatedCopy(clip));
        player_.Seek(25.0);

        ASSERT_TRUE(WaitForState(PlaybackState::kFinished));
        const double end = player_.Duration();
        EXPECT_GT(end, 8.0);
        EXPECT_LT(end, 20.0);
        EXPECT_NEAR(player_.CaptureFrame().pts, end, 0.3);
        EXPECT_NEAR(player_.CurrentPosition(), end, 0.3);

        player_.Seek(end / 2);
        CapturedFrame shown;
        EXPECT_TRUE(WaitForRedraw([&](const CapturedFrame& f) { return std::abs(f.pts - end / 2) < 0.05; }, &shown))
            << "shows " << shown.pts;
        player_.Close();
    }
}

TEST_F(MediaPlayerTest, AnIndexAtTheStartTellsTheRealLengthBeforePlaying) {
    ASSERT_TRUE(player_.Open(test::MediaPath("index_at_start.mp4")));
    EXPECT_NEAR(player_.Duration(), 30.0, 0.1);
    ASSERT_TRUE(player_.Open(TruncatedCopy("index_at_start.mp4")));
    EXPECT_GT(player_.Duration(), 8.0);
    EXPECT_LT(player_.Duration(), 20.0);
}

TEST_F(MediaPlayerTest, PausedSeekPastTheEndShowsTheLastPictureOnEveryDecoder) {
    for (const bool hardware : {true, false}) {
        SCOPED_TRACE(hardware ? "hardware" : "software");
        PlayerOptions options;
        options.hardware_decode = hardware;
        player_.SetOptions(options);
        OpenAndPlay(kMainClip);
        player_.Pause();
        const double end = player_.Duration();
        player_.Seek(end + 5.0);
        CapturedFrame shown;
        EXPECT_TRUE(WaitForRedraw([&](const CapturedFrame& f) { return f.pts > end - 0.3; }, &shown))
            << "shows " << shown.pts;
        EXPECT_NEAR(player_.Duration(), end, 1e-6) << "a correct length must not change";
        EXPECT_TRUE(WaitUntil([&] { return player_.CurrentPosition() <= end + 0.1; }, 2s)) << player_.CurrentPosition();
        player_.Close();
    }
}

// --- Effects on every processing path ---

struct EffectPath {
    const char* name;
    PlayerOptions options;
};

// GPU passes on hardware frames; CPU effects on downloaded (NV12) hardware
// frames; CPU effects on software-decoded (yuv420p) frames.
const EffectPath kEffectPaths[] = {
    {"Gpu", {true, true, true}},
    {"CpuOnDownloadedFrames", {true, false, true}},
    {"SoftwareDecode", {false, true, true}},
};

class EffectPathTest : public MediaPlayerTest, public ::testing::WithParamInterface<EffectPath> {
  protected:
    // Plays the main clip with this path's options and pauses at about 1 s.
    CapturedFrame PausedFrame() {
        player_.SetOptions(GetParam().options);
        OpenAndPlay(kMainClip);
        EXPECT_TRUE(WaitForPosition(1.0));
        return PauseAndCapture();
    }
};

TEST_P(EffectPathTest, PausedColorChangeRedrawsTheFrameOnScreen) {
    const CapturedFrame before = PausedFrame();
    ASSERT_GT(before.width, 0);

    player_.SetEffectParam("color", "brightness", EffectParamValue(0.4f));
    CapturedFrame after;
    ASSERT_TRUE(WaitForRedraw([&](const CapturedFrame& f) { return MeanLuma(f) > MeanLuma(before) + 20; },
                              &after))
        << "luma stayed at " << MeanLuma(after) << " (was " << MeanLuma(before) << ")";
    EXPECT_NEAR(after.pts, before.pts, 1e-3) << "the same frame must be redrawn";
    EXPECT_EQ(player_.State(), PlaybackState::kPaused);
}

TEST_P(EffectPathTest, PausedFlipRedrawsAnExactMirror) {
    const CapturedFrame before = PausedFrame();
    ASSERT_GT(before.width, 0);

    player_.SetEffectParam("transform", "flip_h", EffectParamValue(true));
    const CapturedFrame mirror = test::Mirrored(before);
    CapturedFrame after;
    const bool redrawn = WaitForRedraw(
        [&](const CapturedFrame& f) { return test::MeanAbsDiff(f, mirror) < 2.0; }, &after);
    if (!redrawn) {
        test::SaveImage(mirror, test::ScratchPath(std::string("flip_expected_") + GetParam().name + ".ppm"));
        test::SaveImage(after, test::ScratchPath(std::string("flip_actual_") + GetParam().name + ".ppm"));
    }
    ASSERT_TRUE(redrawn) << "mean difference to the mirror image: " << test::MeanAbsDiff(after, mirror);
    EXPECT_NEAR(after.pts, before.pts, 1e-3);
}

INSTANTIATE_TEST_SUITE_P(Paths, EffectPathTest, ::testing::ValuesIn(kEffectPaths),
                         [](const ::testing::TestParamInfo<EffectPath>& info) {
                             return std::string(info.param.name);
                         });

// Each change used to decode again from the keyframe before the frame on
// screen: the further apart the keyframes, the longer the picture lagged.
TEST_F(MediaPlayerTest, PausedEffectChangesKeepUpWithASlider) {
    OpenAndPlay("one_keyframe_20s.mp4");
    player_.Pause();
    player_.Seek(19.0);
    CapturedFrame shown;
    ASSERT_TRUE(WaitForRedraw([](const CapturedFrame& f) { return std::abs(f.pts - 19.0) < 0.05; }, &shown));

    const int64_t before = player_.GetPipelineInfo().frames_presented;
    const auto end = std::chrono::steady_clock::now() + 1s;
    for (int i = 0; std::chrono::steady_clock::now() < end; ++i) {
        player_.SetEffectParam("color", "brightness", EffectParamValue(0.002f * static_cast<float>(i % 100)));
        test::PumpFor(10ms);
    }
    EXPECT_GE(player_.GetPipelineInfo().frames_presented - before, 25);
    EXPECT_NEAR(player_.CaptureFrame().pts, 19.0, 0.05);
}

TEST_F(MediaPlayerTest, EffectChangesAfterTheEndRedrawTheLastPicture) {
    OpenAndPlay(kMainClip);
    player_.Seek(player_.Duration() - 0.5);
    ASSERT_TRUE(WaitForState(PlaybackState::kFinished));
    const CapturedFrame last = player_.CaptureFrame();

    player_.SetEffectParam("color", "brightness", EffectParamValue(0.4f));
    CapturedFrame shown;
    EXPECT_TRUE(WaitForRedraw([&](const CapturedFrame& f) { return MeanLuma(f) > MeanLuma(last) + 20; }, &shown));
    EXPECT_NEAR(shown.pts, last.pts, 1e-3);
    EXPECT_EQ(player_.State(), PlaybackState::kFinished);
}

TEST_F(MediaPlayerTest, ResizingRedrawsThePictureWhilePausedAndAfterTheEnd) {
    const auto redraws_after_resize = [this](int width) {
        const int64_t before = player_.GetPipelineInfo().frames_presented;
        player_.NotifyWindowResized(width, 360);
        return WaitUntil([&] { return player_.GetPipelineInfo().frames_presented > before; }, 2s);
    };
    OpenAndPlay(kMainClip);
    PauseAndCapture();
    EXPECT_TRUE(redraws_after_resize(600));
    EXPECT_EQ(player_.State(), PlaybackState::kPaused);

    player_.Seek(player_.Duration() - 0.5);
    player_.Play();
    ASSERT_TRUE(WaitForState(PlaybackState::kFinished));
    EXPECT_TRUE(redraws_after_resize(620));
}

// A general transform resamples; every path must agree on the result (pure
// rotations used to snap to quarter turns on the CPU path).
TEST_F(MediaPlayerTest, TransformLooksTheSameOnEveryPath) {
    struct Setting {
        const char* param;
        float value;
    };
    const std::vector<std::vector<Setting>> transforms = {
        {{"rotate_deg", 20.0f}},
        {{"rotate_deg", 30.0f}, {"scale_x", 0.8f}, {"translate_x", 0.1f}},
    };
    OpenAndPlay(kMainClip);
    ASSERT_TRUE(WaitForPosition(1.0));
    const CapturedFrame original = PauseAndCapture();
    ASSERT_GT(original.width, 0);

    for (size_t t = 0; t < transforms.size(); ++t) {
        SCOPED_TRACE("transform #" + std::to_string(t));
        player_.ResetEffectParams("transform");
        for (const Setting& setting : transforms[t]) {
            player_.SetEffectParam("transform", setting.param, EffectParamValue(setting.value));
        }
        std::vector<CapturedFrame> shown;
        for (const EffectPath& path : kEffectPaths) {
            player_.SetOptions(path.options);
            CapturedFrame frame;
            ASSERT_TRUE(WaitForRedraw(
                [&](const CapturedFrame& f) { return std::abs(f.pts - original.pts) < 1e-3; }, &frame))
                << path.name;
            shown.push_back(std::move(frame));
        }
        EXPECT_GT(test::MeanAbsDiff(shown[0], original), 10.0) << "the transform changed nothing";
        for (size_t i = 1; i < shown.size(); ++i) {
            EXPECT_LT(test::MeanAbsDiff(shown[i], shown[0]), 3.0) << kEffectPaths[i].name << " vs Gpu";
        }
    }
}

TEST_F(MediaPlayerTest, ResetEffectParamsRestoresTheDefaults) {
    OpenAndPlay(kMainClip);
    ASSERT_TRUE(WaitForPosition(1.0));
    const CapturedFrame original = PauseAndCapture();
    ASSERT_GT(original.width, 0);

    player_.SetEffectParam("color", "brightness", EffectParamValue(0.4f));
    player_.SetEffectParam("color", "contrast", EffectParamValue(2.0f));
    CapturedFrame shown;
    ASSERT_TRUE(WaitForRedraw([&](const CapturedFrame& f) { return MeanLuma(f) > MeanLuma(original) + 20; },
                              &shown));

    player_.ResetEffectParams("color");
    for (const EffectInfo& effect : player_.EffectInfos()) {
        if (effect.effect_id != "color") continue;
        EXPECT_TRUE(effect.enabled);
        for (const EffectParam& param : effect.params) {
            EXPECT_EQ(param.value, param.default_value) << param.id;
        }
    }
    ASSERT_TRUE(WaitForRedraw(
        [&](const CapturedFrame& f) { return std::abs(MeanLuma(f) - MeanLuma(original)) < 1.0; }, &shown))
        << "luma " << MeanLuma(shown) << ", originally " << MeanLuma(original);
}

// Switching to software decoding rebuilds the pipeline: position, pause state
// and effect settings survive, and the CPU path renders what the GPU path did.
TEST_F(MediaPlayerTest, SwitchingDecodersKeepsPositionStateAndEffects) {
    OpenAndPlay(kMainClip);
    SPDLOG_INFO("test: hardware decoding before the switch: {}", player_.GetPipelineInfo().hardware_decoding);
    player_.SetEffectParam("color", "brightness", EffectParamValue(0.2f));
    ASSERT_TRUE(WaitForPosition(1.5));
    const CapturedFrame before = PauseAndCapture();
    ASSERT_GT(before.width, 0);

    PlayerOptions options;
    options.hardware_decode = false;
    player_.SetOptions(options);
    EXPECT_FALSE(player_.GetPipelineInfo().hardware_decoding);
    EXPECT_EQ(player_.State(), PlaybackState::kPaused);
    const std::vector<EffectInfo> effects = player_.EffectInfos();
    const EffectParam* brightness = FindParam(effects, "color", "brightness");
    ASSERT_NE(brightness, nullptr);
    EXPECT_EQ(brightness->value, EffectParamValue(0.2f));

    CapturedFrame after;
    ASSERT_TRUE(WaitForRedraw([](const CapturedFrame&) { return true; }, &after));
    EXPECT_NEAR(after.pts, before.pts, 1e-3);
    EXPECT_NEAR(MeanLuma(after), MeanLuma(before), 6.0);

    player_.Play();
    EXPECT_TRUE(WaitForPosition(before.pts + 0.5, 5s));
}

// A 2 fps clip: frames last 0.5 s. The video must follow the audio clock
// instead of running ahead (waits used to be capped at 0.1 s).
TEST_F(MediaPlayerTest, LowFrameRateVideoFollowsTheAudioClock) {
    OpenAndPlay("h264_aac_2fps.mp4");
    double worst_lead = -1.0;
    double worst_lag = 0.0;
    const auto end = std::chrono::steady_clock::now() + 4s;
    while (std::chrono::steady_clock::now() < end && player_.State() == PlaybackState::kPlaying) {
        const double position = player_.CurrentPosition();
        const double shown = player_.CaptureFrame().pts;
        worst_lead = std::max(worst_lead, shown - position);
        worst_lag = std::max(worst_lag, position - shown);
        test::PumpFor(50ms);
    }
    EXPECT_LT(worst_lead, 0.2) << "video ran ahead of the audio";
    EXPECT_LT(worst_lag, 0.75) << "video fell behind the audio";
}

// MPEG-TS timestamps start wherever the muxer left them (here 10 s); the
// player timeline starts at 0 anyway.
TEST_F(MediaPlayerTest, TransportStreamTimelineStartsAtZero) {
    OpenAndPlay("ts_offset10.ts");
    EXPECT_LT(player_.CurrentPosition(), 2.0);
    EXPECT_LT(player_.CaptureFrame().pts, 2.0);
    EXPECT_NEAR(player_.Duration(), 4.0, 0.5);
}

// Captures convert with the stream's own matrix and range.
TEST_F(MediaPlayerTest, CaptureKeepsTheSourceColors) {
    for (const char* clip : {"color_bt709_tv.mp4", "color_bt709_pc.mp4", "color_bt601_mjpeg.avi"}) {
        SCOPED_TRACE(clip);
        OpenAndPlay(clip);
        const CapturedFrame frame = PauseAndCapture();
        ASSERT_GT(frame.width, 0);
        const size_t center = (static_cast<size_t>(frame.height / 2) * frame.width + frame.width / 2) * 4;
        EXPECT_NEAR(frame.rgba[center + 0], 0x33, 4);
        EXPECT_NEAR(frame.rgba[center + 1], 0x66, 4);
        EXPECT_NEAR(frame.rgba[center + 2], 0xCC, 4);
        player_.Close();
    }
}

}  // namespace
}  // namespace mvp
