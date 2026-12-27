#include "mvp/video_thumbnail.h"

#include <gtest/gtest.h>

#include <string>

namespace mvp {
namespace {

std::string Media(const char* name) { return std::string(MVP_TEST_MEDIA_DIR "/") + name; }

// color_bt709_tv.mp4 is 320x240 and shows a single blue.
TEST(VideoThumbnailTest, ScalesDownAndKeepsTheColor) {
    const CapturedFrame frame = VideoThumbnail::Extract(Media("color_bt709_tv.mp4"), 160);
    ASSERT_EQ(frame.width, 160);
    ASSERT_EQ(frame.height, 120);
    ASSERT_EQ(frame.rgba.size(), 160u * 120u * 4u);
    const uint8_t* center = &frame.rgba[(60 * 160 + 80) * 4];
    EXPECT_NEAR(center[0], 48, 8);
    EXPECT_NEAR(center[1], 101, 8);
    EXPECT_NEAR(center[2], 202, 8);
}

TEST(VideoThumbnailTest, NeverScalesUp) {
    EXPECT_EQ(VideoThumbnail::Extract(Media("color_bt709_tv.mp4"), 4000).width, 320);
}

TEST(VideoThumbnailTest, PicksAFrameNearTheBeginning) {
    const CapturedFrame frame = VideoThumbnail::Extract(Media("long_30s.mp4"), 160);
    ASSERT_GT(frame.width, 0);
    EXPECT_LE(frame.pts, 3.0);
}

// Neither an index nor a known duration.
TEST(VideoThumbnailTest, ReadsRawStreams) {
    EXPECT_GT(VideoThumbnail::Extract(Media("untimed.h264"), 160).width, 0);
}

TEST(VideoThumbnailTest, FailsWithoutAPicture) {
    EXPECT_EQ(VideoThumbnail::Extract(Media("audio_only.m4a"), 160).width, 0);
    EXPECT_EQ(VideoThumbnail::Extract(Media("no_pictures.mp4"), 160).width, 0);
    EXPECT_EQ(VideoThumbnail::Extract(Media("missing.mp4"), 160).width, 0);
}

}  // namespace
}  // namespace mvp
