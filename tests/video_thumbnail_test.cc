#include "mvp/video_thumbnail.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

#include "base/media_frame.h"
#include "video/frame_capture.h"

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

TEST(FrameCaptureTest, KeepsOddSizesNeverScalesUpPacksTightlyAndLeavesPtsUntouched) {
    MediaFramePool pool;
    MediaFrame src = pool.Acquire(33, 21, AV_PIX_FMT_BGRA);
    ASSERT_TRUE(src.IsValid());
    ASSERT_GT(src.PlaneLinesize(0), 33 * 4);  // Padded row stride from pool alignment.
    for (int y = 0; y < 21; ++y) {
        auto* row = src.PlaneData(0) + y * src.PlaneLinesize(0);
        for (int x = 0; x < 33; ++x) {
            row[4 * x + 0] = 10;   // B
            row[4 * x + 1] = 20;   // G
            row[4 * x + 2] = 30;   // R
            row[4 * x + 3] = 255;  // A
        }
    }

    CapturedFrame unscaled;
    unscaled.pts = 12.5;
    ASSERT_TRUE(ConvertToRgba(src, 100, &unscaled));
    EXPECT_EQ(unscaled.width, 33);
    EXPECT_EQ(unscaled.height, 21);
    EXPECT_DOUBLE_EQ(unscaled.pts, 12.5);
    ASSERT_EQ(unscaled.rgba.size(), 33u * 21u * 4u);
    EXPECT_EQ(unscaled.rgba[0], 30);
    EXPECT_EQ(unscaled.rgba[1], 20);
    EXPECT_EQ(unscaled.rgba[2], 10);
    EXPECT_EQ(unscaled.rgba[3], 255);

    CapturedFrame rounded;
    rounded.pts = 7.25;
    ASSERT_TRUE(ConvertToRgba(src, 17, &rounded));
    EXPECT_EQ(rounded.width, 17);
    EXPECT_EQ(rounded.height, 11);  // int(21 * 17.0 / 33.0 + 0.5) = 11 (odd preserved)
    EXPECT_DOUBLE_EQ(rounded.pts, 7.25);
    EXPECT_EQ(rounded.rgba.size(), 17u * 11u * 4u);
}

TEST(FrameCaptureTest, SameSizeYuvFramesRespectTheirOwnColorimetryTags) {
    auto make_yuv = [](AVColorSpace space, AVColorRange range) {
        MediaFramePool pool;
        MediaFrame frame = pool.Acquire(16, 16, AV_PIX_FMT_YUV420P);
        EXPECT_TRUE(frame.IsValid());
        std::fill_n(frame.PlaneData(0), frame.PlaneLinesize(0) * 16, uint8_t{140});
        std::fill_n(frame.PlaneData(1), frame.PlaneLinesize(1) * 8, uint8_t{60});
        std::fill_n(frame.PlaneData(2), frame.PlaneLinesize(2) * 8, uint8_t{210});
        frame.RawFrame()->colorspace = space;
        frame.RawFrame()->color_range = range;
        return frame;
    };
    CapturedFrame bt601_tv;
    CapturedFrame bt709_pc;
    ASSERT_TRUE(ConvertToRgba(make_yuv(AVCOL_SPC_SMPTE170M, AVCOL_RANGE_MPEG), 16, &bt601_tv));
    ASSERT_TRUE(ConvertToRgba(make_yuv(AVCOL_SPC_BT709, AVCOL_RANGE_JPEG), 16, &bt709_pc));
    ASSERT_EQ(bt601_tv.rgba.size(), bt709_pc.rgba.size());
    // Different YUV matrix + range on identical sample bytes must produce distinct RGB.
    EXPECT_NE(bt601_tv.rgba, bt709_pc.rgba);
}

}  // namespace
}  // namespace mvp
