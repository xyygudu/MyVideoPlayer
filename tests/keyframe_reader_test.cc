#include "mvp/keyframe_reader.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "test_support.h"

namespace mvp {
namespace {

constexpr int kWidth = 320;
// The clips have a keyframe every 2 s (at the latest).
constexpr double kKeyframeDistance = 2.0;

std::unique_ptr<KeyframeReader> OpenClip(const std::string& clip, bool hardware_decode = false) {
    return KeyframeReader::Open(test::MediaPath(clip), {kWidth, hardware_decode});
}

class KeyframeReaderDeviceTest : public ::testing::TestWithParam<bool> {};

// One open reader serves positions in any order, the last second included.
TEST_P(KeyframeReaderDeviceTest, ReadsTheKeyframeBeforeEachPosition) {
    const auto reader = OpenClip("long_30s.mp4", GetParam());
    ASSERT_NE(reader, nullptr);
    for (const double position : {7.3, 0.0, 29.9, 15.1, 3.9}) {
        SCOPED_TRACE(position);
        const CapturedFrame frame = reader->ReadAt(position);
        ASSERT_EQ(frame.width, kWidth);
        EXPECT_EQ(frame.height, 180);
        EXPECT_LE(frame.pts, position + 1e-6);
        EXPECT_GE(frame.pts, position - kKeyframeDistance);
    }
}

INSTANTIATE_TEST_SUITE_P(Devices, KeyframeReaderDeviceTest, ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool>& info) { return info.param ? "Gpu" : "Cpu"; });

// Without an index the seek lands between keyframes; timestamps start at 10 s.
TEST(KeyframeReaderTest, TransportStreamPositionsStartAtZero) {
    const auto reader = OpenClip("ts_offset10.ts");
    ASSERT_NE(reader, nullptr);
    const CapturedFrame frame = reader->ReadAt(1.0);
    ASSERT_GT(frame.width, 0);
    EXPECT_NEAR(frame.pts, 1.0, kKeyframeDistance);
}

TEST(KeyframeReaderTest, ReadsEveryCodecOnTheGpuOrFallsBack) {
    for (const char* clip : {"hevc_main10.mkv", "av1.mkv", "vp9_opus.webm", "mpeg2_mp2.ts", "mjpeg_pcm.avi"}) {
        SCOPED_TRACE(clip);
        const auto reader = OpenClip(clip, /*hardware_decode=*/true);
        ASSERT_NE(reader, nullptr);
        EXPECT_EQ(reader->ReadAt(2.0).width, kWidth);
    }
}

TEST(KeyframeReaderTest, ReportsFilesWithoutPictures) {
    EXPECT_EQ(OpenClip("audio_only.m4a"), nullptr);
    EXPECT_EQ(OpenClip("missing.mp4"), nullptr);
    const auto reader = OpenClip("no_pictures.mp4");
    EXPECT_TRUE(!reader || reader->ReadAt(1.0).width == 0);
}

}  // namespace
}  // namespace mvp
