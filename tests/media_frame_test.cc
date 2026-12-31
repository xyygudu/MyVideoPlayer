#include "base/media_frame.h"

#include <algorithm>
#include <type_traits>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "graph/media_buffer.h"
#include "nodes/color_effect_node.h"

namespace mvp {
namespace {

static_assert(std::is_same_v<decltype(std::declval<MediaFrame&>().RawFrame()), AVFrame*>);
static_assert(std::is_same_v<decltype(std::declval<const MediaFrame&>().RawFrame()), const AVFrame*>);
static_assert(std::is_constructible_v<MediaFrame, const AVFrame*>);

TEST(MediaFrameTest, SharedVideoPlanesCountTheirSingleAllocationOnce) {
    MediaFramePool pool;
    MediaFrame frame = pool.Acquire(34, 18, AV_PIX_FMT_YUV420P);
    ASSERT_TRUE(frame.IsValid());
    ASSERT_NE(frame.PlaneData(2), nullptr);
    ASSERT_EQ(frame.RawFrame()->buf[1], nullptr);
    const auto* storage = frame.RawFrame()->buf[0];
    EXPECT_EQ(frame.ByteSize(), storage->size);
    const graph::MediaBuffer buffer(std::move(frame));
    EXPECT_EQ(frame.ByteSize(), 0);
    EXPECT_EQ(buffer.ByteSize(), storage->size);
    EXPECT_EQ(buffer.ByteSize(), storage->size);
    EXPECT_EQ(buffer.AsFrame().PlaneData(0), storage->data);
    EXPECT_EQ(av_buffer_get_ref_count(storage), 1);
}

TEST(MediaFrameTest, PlanarAudioIncludesExtendedBuffers) {
    MediaFrame frame;
    AVFrame* audio = frame.RawFrame();
    ASSERT_NE(audio, nullptr);
    audio->format = AV_SAMPLE_FMT_FLTP;
    audio->sample_rate = 48000;
    audio->nb_samples = 37;
    av_channel_layout_default(&audio->ch_layout, AV_NUM_DATA_POINTERS + 2);
    ASSERT_EQ(av_frame_get_buffer(audio, 0), 0);
    ASSERT_EQ(audio->nb_extended_buf, 2);
    int64_t expected = audio->extended_buf[0]->size + audio->extended_buf[1]->size;
    for (const auto* ref : audio->buf) expected += ref->size;
    graph::MediaBuffer buffer(std::move(frame));
    EXPECT_EQ(buffer.ByteSize(), expected);
    const graph::MediaBuffer moved(std::move(buffer));
    EXPECT_EQ(buffer.ByteSize(), 0);
    EXPECT_EQ(moved.ByteSize(), expected);
    EXPECT_EQ(moved.AsFrame().RawFrame(), audio);
}

TEST(MediaFrameTest, UniqueRvalueTransfersItsBuffer) {
    MediaFramePool pool;
    MediaFrame frame = pool.Acquire(32, 32, AV_PIX_FMT_BGRA);
    ASSERT_TRUE(frame.IsValid());
    const auto* data = frame.PlaneData(0);
    MediaFrame writable = std::move(frame).MakeWritable();
    EXPECT_FALSE(frame.IsValid());
    EXPECT_EQ(writable.PlaneData(0), data);
    EXPECT_TRUE(av_frame_is_writable(writable.RawFrame()));
}

TEST(MediaFrameTest, SharedRvalueWritesOnlyToItsCopy) {
    MediaFramePool pool;
    MediaFrame frame = pool.Acquire(32, 32, AV_PIX_FMT_BGRA);
    ASSERT_TRUE(frame.IsValid());
    frame.PlaneData(0)[0] = 42;
    MediaFrame other(frame.RawFrame());
    ASSERT_TRUE(other.IsValid());
    MediaFrame writable = std::move(frame).MakeWritable();
    ASSERT_TRUE(writable.IsValid());
    EXPECT_TRUE(av_frame_is_writable(writable.RawFrame()));
    writable.PlaneData(0)[0] = 7;
    EXPECT_EQ(other.PlaneData(0)[0], 42);
}

TEST(MediaFrameTest, UniqueLvalueKeepsItsPixels) {
    MediaFramePool pool;
    const MediaFrame frame = pool.Acquire(32, 32, AV_PIX_FMT_BGRA);
    ASSERT_TRUE(frame.IsValid());
    MediaFrame writable = frame.MakeWritable();
    ASSERT_TRUE(writable.IsValid());
    EXPECT_NE(writable.PlaneData(0), frame.PlaneData(0));
    EXPECT_TRUE(av_frame_is_writable(writable.RawFrame()));
}

TEST(MediaFrameTest, InvalidInputDoesNotProduceAWritableFrame) {
    MediaFrame empty;
    EXPECT_FALSE(empty.MakeWritable().IsValid());
    EXPECT_FALSE(std::move(empty).MakeWritable().IsValid());
}

TEST(MediaFrameTest, FailedCopyDoesNotExposeSharedPixelsOrConsumeTheInput) {
    MediaFramePool pool;
    MediaFrame frame = pool.Acquire(32, 32, AV_PIX_FMT_BGRA);
    ASSERT_TRUE(frame.IsValid());
    frame.PlaneData(0)[0] = 42;
    MediaFrame other(frame.RawFrame());
    ASSERT_TRUE(other.IsValid());
    // The reference is valid, but FFmpeg cannot allocate a new buffer for this format.
    frame.RawFrame()->format = AV_PIX_FMT_NONE;
    const auto* data = other.PlaneData(0);
    auto* ref = other.RawFrame()->buf[0];
    ASSERT_EQ(av_buffer_get_ref_count(ref), 2);
    const MediaFrame from_lvalue = frame.MakeWritable();
    EXPECT_FALSE(from_lvalue.IsValid());
    const MediaFrame from_rvalue = std::move(frame).MakeWritable();
    EXPECT_FALSE(from_rvalue.IsValid());
    EXPECT_EQ(av_buffer_get_ref_count(ref), 2);
    ASSERT_EQ(frame.PlaneData(0), data);
    EXPECT_EQ(frame.PlaneData(0)[0], 42);
}

TEST(ColorEffectTest, FailedWritableCopyPreservesInputAndNextFrameStillGetsTheEffect) {
    graph::ColorEffectNode color(false);
    color.SetParam("brightness", 0.25f);
    MediaFramePool pool;
    MediaFrame source = pool.Acquire(32, 32, AV_PIX_FMT_YUV420P);
    ASSERT_TRUE(source.IsValid());
    auto* buffer = source.RawFrame()->buf[0];
    std::fill_n(buffer->data, buffer->size, uint8_t{64});
    MediaFrame shared(source.RawFrame());
    ASSERT_TRUE(shared.IsValid());
    shared.RawFrame()->format = AV_PIX_FMT_NONE;
    graph::MediaBuffer input(std::move(shared), {2.5, {1, 30}}, graph::BufferFlags::kKeyFrame);
    input.set_serial(7);
    std::vector<graph::MediaBuffer> outputs;
    const auto keep = [&](graph::MediaBuffer out) { outputs.push_back(std::move(out)); };
    color.Process(std::move(input), keep);
    color.Process(graph::MediaBuffer(MediaFrame(source.RawFrame())), keep);
    color.Process(graph::MediaBuffer::MakeEos(7), keep);

    ASSERT_EQ(outputs.size(), 3u);
    ASSERT_TRUE(outputs[0].IsValid() && outputs[1].IsValid());
    EXPECT_EQ(outputs[0].AsFrame().PlaneData(0), source.PlaneData(0));
    EXPECT_DOUBLE_EQ(outputs[0].timestamp().pts, 2.5);
    EXPECT_EQ(outputs[0].timestamp().time_base.den, 30);
    EXPECT_EQ(outputs[0].flags(), graph::BufferFlags::kKeyFrame);
    EXPECT_EQ(outputs[0].serial(), 7);
    EXPECT_EQ(source.PlaneData(0)[0], 64);
    EXPECT_GT(outputs[1].AsFrame().PlaneData(0)[0], 64);
    EXPECT_TRUE(graph::HasFlag(outputs[2].flags(), graph::BufferFlags::kEos));
    EXPECT_EQ(outputs[2].serial(), 7);
}

}  // namespace
}  // namespace mvp
