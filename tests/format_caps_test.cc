#include "graph/media_format.h"

#include <vector>

#include <gtest/gtest.h>

namespace mvp::graph {
namespace {

void ExpectConflict(const FormatCaps& a, const FormatCaps& b) {
    EXPECT_FALSE(FormatCaps::Intersect(a, b).has_value());
    EXPECT_FALSE(FormatCaps::Intersect(b, a).has_value());
    EXPECT_FALSE(FormatCaps::Compatible(a, b));
    EXPECT_FALSE(FormatCaps::Compatible(b, a));
}

template <typename Check>
void ExpectIntersection(const FormatCaps& a, const FormatCaps& b, Check check) {
    const auto ab = FormatCaps::Intersect(a, b);
    const auto ba = FormatCaps::Intersect(b, a);
    ASSERT_TRUE(ab && ba);
    EXPECT_TRUE(FormatCaps::Compatible(a, b));
    EXPECT_TRUE(FormatCaps::Compatible(b, a));
    check(*ab);
    check(*ba);
}

TEST(FormatCapsTest, UndeclaredPortsDoNotDiscardConstraints) {
    const FormatCaps video = FormatCaps::VideoFrames({PixelFormat::kNV12});
    ExpectIntersection(FormatCaps::Any(), FormatCaps::Any(), [](const FormatCaps& caps) {
        EXPECT_TRUE(caps.IsEmpty());
        EXPECT_FALSE(caps.Accepts(MediaFormat{}));
        EXPECT_TRUE(caps.Accepts(MediaFormat::Video(64, 64, PixelFormat::kNV12)));
        EXPECT_TRUE(caps.Accepts(MediaFormat::FromStream(27, {1, 90000}, {25, 1}, nullptr, MediaType::kVideo)));
    });
    ExpectIntersection(FormatCaps::Any(), video, [&](const FormatCaps& caps) {
        ASSERT_TRUE(caps.IsVideoFrame());
        EXPECT_EQ(caps.media_type(), MediaType::kVideo);
        EXPECT_EQ(caps.AsVideo().pixel_formats, std::vector<PixelFormat>{PixelFormat::kNV12});
    });
}

TEST(FormatCapsTest, PayloadKindConflictsEvenWithSameMediaTypeAndEmptyLists) {
    const MediaFormat encoded_video =
        MediaFormat::FromStream(27, {1, 90000}, {25, 1}, nullptr, MediaType::kVideo);
    const MediaFormat raw_video = MediaFormat::Video(64, 64, PixelFormat::kYUV420P);

    ExpectConflict(FormatCaps::Packets(MediaType::kVideo), FormatCaps::VideoFrames());
    ExpectConflict(FormatCaps::Packets(MediaType::kAudio), FormatCaps::AudioFrames());
    ExpectConflict(FormatCaps::Packets(), FormatCaps::Frames());
    ExpectConflict(FormatCaps::Packets(), FormatCaps::VideoFrames());
    ExpectConflict(FormatCaps::Frames(), FormatCaps::Packets(MediaType::kAudio));

    EXPECT_FALSE(FormatCaps::VideoFrames().Accepts(encoded_video));
    EXPECT_FALSE(FormatCaps::Frames().Accepts(encoded_video));
    EXPECT_TRUE(FormatCaps::Packets(MediaType::kVideo).Accepts(encoded_video));
    EXPECT_FALSE(FormatCaps::Packets(MediaType::kVideo).Accepts(raw_video));
    EXPECT_FALSE(FormatCaps::Packets().Accepts(raw_video));
}

TEST(FormatCapsTest, UnknownMediaTypePreservesPayloadKindAndNarrowsWithPeer) {
    const FormatCaps any_packet = FormatCaps::Packets();
    const FormatCaps audio_packet =
        FormatCaps::Packets(MediaType::kAudio, {86018}, HeaderPlacement::kGlobal);
    ExpectIntersection(any_packet, FormatCaps::Any(), [](const FormatCaps& caps) {
        EXPECT_TRUE(caps.IsPacket());
        EXPECT_EQ(caps.media_type(), MediaType::kUnknown);
    });
    ExpectIntersection(any_packet, audio_packet, [](const FormatCaps& caps) {
        ASSERT_TRUE(caps.IsPacket());
        EXPECT_EQ(caps.media_type(), MediaType::kAudio);
        EXPECT_EQ(caps.AsPacket().codec_ids, std::vector<int>{86018});
        EXPECT_EQ(caps.RequiredHeaderPlacement(), HeaderPlacement::kGlobal);
    });

    const FormatCaps hw_video = FormatCaps::VideoFrames({PixelFormat::kYUV420P, PixelFormat::kD3D11});
    ExpectIntersection(FormatCaps::Frames(), hw_video, [](const FormatCaps& caps) {
        ASSERT_TRUE(caps.IsVideoFrame());
        EXPECT_TRUE(caps.AllowsPixelFormat(PixelFormat::kD3D11));
        EXPECT_FALSE(caps.AllowsPixelFormat(PixelFormat::kNV12));
        EXPECT_TRUE(caps.Accepts(MediaFormat::Video(128, 72, PixelFormat::kD3D11)));
    });
    EXPECT_TRUE(FormatCaps::Frames().AllowsPixelFormat(PixelFormat::kD3D11));
    EXPECT_FALSE(FormatCaps::AudioFrames().AllowsPixelFormat(PixelFormat::kD3D11));
    EXPECT_FALSE(FormatCaps::Packets(MediaType::kVideo).AllowsPixelFormat(PixelFormat::kD3D11));
}

TEST(FormatCapsTest, EmptyListIsAWildcardButDisjointListsConflict) {
    ExpectIntersection(FormatCaps::VideoFrames({PixelFormat::kNV12, PixelFormat::kYUV420P}),
                       FormatCaps::VideoFrames(),
                       [](const FormatCaps& caps) {
                           EXPECT_EQ(caps.AsVideo().pixel_formats,
                                     (std::vector<PixelFormat>{PixelFormat::kNV12, PixelFormat::kYUV420P}));
                       });
    ExpectConflict(FormatCaps::VideoFrames({PixelFormat::kNV12}),
                   FormatCaps::VideoFrames({PixelFormat::kD3D11}));
    ExpectIntersection(FormatCaps::VideoFrames({PixelFormat::kNV12, PixelFormat::kYUV420P}),
                       FormatCaps::VideoFrames({PixelFormat::kYUV420P, PixelFormat::kD3D11}),
                       [](const FormatCaps& caps) {
                           EXPECT_EQ(caps.AsVideo().pixel_formats, std::vector<PixelFormat>{PixelFormat::kYUV420P});
                       });

    ExpectConflict(FormatCaps::AudioFrames({SampleFormat::kFloat}),
                   FormatCaps::AudioFrames({SampleFormat::kS16}));
    ExpectConflict(FormatCaps::AudioFrames({}, {44100}), FormatCaps::AudioFrames({}, {48000}));
    ExpectConflict(FormatCaps::AudioFrames({}, {}, {1}), FormatCaps::AudioFrames({}, {}, {2}));
    ExpectIntersection(FormatCaps::AudioFrames({SampleFormat::kFloat, SampleFormat::kS16}, {44100, 48000}, {1, 2}),
                       FormatCaps::AudioFrames({SampleFormat::kS16}, {48000}, {2, 6}),
                       [](const FormatCaps& caps) {
                           EXPECT_EQ(caps.AsAudio().sample_formats, std::vector<SampleFormat>{SampleFormat::kS16});
                           EXPECT_EQ(caps.AsAudio().sample_rates, std::vector<int>{48000});
                           EXPECT_EQ(caps.AsAudio().channel_counts, std::vector<int>{2});
                       });

    ExpectConflict(FormatCaps::Packets(MediaType::kVideo, {1, 2}),
                   FormatCaps::Packets(MediaType::kVideo, {3}));
    ExpectIntersection(FormatCaps::Packets(MediaType::kVideo, {1, 2}),
                       FormatCaps::Packets(MediaType::kVideo, {2, 3}),
                       [](const FormatCaps& caps) {
                           EXPECT_EQ(caps.AsPacket().codec_ids, std::vector<int>{2});
                       });
}

TEST(FormatCapsTest, MediaTypeAndHeaderRequirementsMustAgree) {
    ExpectConflict(FormatCaps::AudioFrames(), FormatCaps::VideoFrames());
    ExpectConflict(FormatCaps::Packets(MediaType::kAudio), FormatCaps::Packets(MediaType::kVideo));

    const FormatCaps global = FormatCaps::Packets(MediaType::kVideo, {}, HeaderPlacement::kGlobal);
    const FormatCaps codec_only = FormatCaps::Packets(MediaType::kVideo, {42});
    ExpectIntersection(global, codec_only, [](const FormatCaps& caps) {
        EXPECT_EQ(caps.RequiredHeaderPlacement(), HeaderPlacement::kGlobal);
        EXPECT_EQ(caps.AsPacket().codec_ids, std::vector<int>{42});
    });
    ExpectConflict(global, FormatCaps::Packets(MediaType::kVideo, {42}, HeaderPlacement::kInBand));
}

TEST(FormatCapsTest, BoundsAreInclusiveAndZeroMaximumIsUnbounded) {
    const FormatCaps lower = FormatCaps::VideoFrames({}, 1280, 0, 720, 0);
    ExpectIntersection(lower, FormatCaps::VideoFrames(), [](const FormatCaps& caps) {
        EXPECT_TRUE(caps.Accepts(MediaFormat::Video(1920, 1080, PixelFormat::kNV12)));
        EXPECT_FALSE(caps.Accepts(MediaFormat::Video(1279, 720, PixelFormat::kNV12)));
        EXPECT_FALSE(caps.Accepts(MediaFormat::Video(1280, 719, PixelFormat::kNV12)));
    });
    ExpectIntersection(lower, FormatCaps::VideoFrames({}, 0, 1280, 0, 720), [](const FormatCaps& caps) {
        EXPECT_EQ(caps.AsVideo().min_width, 1280);
        EXPECT_EQ(caps.AsVideo().max_width, 1280);
        EXPECT_EQ(caps.AsVideo().min_height, 720);
        EXPECT_EQ(caps.AsVideo().max_height, 720);
    });
    ExpectConflict(lower, FormatCaps::VideoFrames({}, 0, 1279, 0, 720));
    ExpectConflict(lower, FormatCaps::VideoFrames({}, 0, 1280, 0, 719));
}

}  // namespace
}  // namespace mvp::graph
