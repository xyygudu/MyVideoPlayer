#include "nodes/frame_callback_sink_node.h"

#include <algorithm>
#include <chrono>
#include <future>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace mvp::graph {
namespace {

class InterruptedPreview : public FrameCallbackSinkNode {
  public:
    using FrameCallbackSinkNode::FrameCallbackSinkNode;

  protected:
    int ScaleToRgba(const MediaFrame& src, CapturedFrame& out) override {
        switch (src.RawFrame()->data[0][0]) {
            case 2: return AVERROR(EINVAL);
            case 3: return 0;
            case 4:
                std::fill_n(out.rgba.begin(), out.width * 4, 0xff);
                return 1;
            default: return FrameCallbackSinkNode::ScaleToRgba(src, out);
        }
    }
};

TEST(FrameCallbackSinkTest, OnlyDeliversCompleteFramesAndRecoversAfterShortWrites) {
    std::promise<void> last;
    std::vector<CapturedFrame> delivered;
    OutputPort source(nullptr);
    InterruptedPreview sink(16, [&](const CapturedFrame& frame) {
        delivered.push_back(frame);
        if (frame.pts == 5.0) last.set_value();
    });
    ASSERT_TRUE(source.Connect(sink.Inputs()[0], LinkCapacity::ForFrames(6)));
    source.SetFormat(MediaFormat::Video(16, 16, PixelFormat::kRGB32));
    ASSERT_TRUE(sink.Negotiate() && sink.Prepare());
    MediaFramePool pool;
    for (int i = 1; i <= 5; ++i) {
        MediaFrame frame = pool.Acquire(16, 16, AV_PIX_FMT_BGRA);
        ASSERT_TRUE(frame.IsValid());
        auto* buffer = frame.RawFrame()->buf[0];
        std::fill_n(buffer->data, buffer->size, static_cast<uint8_t>(i));
        ASSERT_TRUE(source.Push(MediaBuffer(std::move(frame), {static_cast<double>(i)})));
    }
    ASSERT_TRUE(source.Push(MediaBuffer::MakeEos(0)));
    ASSERT_TRUE(sink.Start());
    const auto status = last.get_future().wait_for(std::chrono::seconds(5));
    source.AbortLink();
    sink.Stop();
    ASSERT_EQ(status, std::future_status::ready);
    ASSERT_EQ(delivered.size(), 2u);
    EXPECT_DOUBLE_EQ(delivered.front().pts, 1.0);
    EXPECT_DOUBLE_EQ(delivered.back().pts, 5.0);
    for (const CapturedFrame& frame : delivered) {
        EXPECT_EQ(frame.width, 16);
        EXPECT_EQ(frame.height, 16);
        EXPECT_EQ(frame.rgba, std::vector<uint8_t>(16 * 16 * 4, static_cast<uint8_t>(frame.pts)));
    }
}

TEST(FrameCallbackSinkTest, PreviewUsesEvenSizesNeverScalesUpAndStampsConsecutivePts) {
    std::promise<void> done;
    std::vector<CapturedFrame> delivered;
    OutputPort source(nullptr);
    FrameCallbackSinkNode sink(100, [&](const CapturedFrame& frame) {
        delivered.push_back(frame);
        if (delivered.size() == 3u) done.set_value();
    });
    ASSERT_TRUE(source.Connect(sink.Inputs()[0], LinkCapacity::ForFrames(6)));
    source.SetFormat(MediaFormat::Video(33, 21, PixelFormat::kRGB32));
    ASSERT_TRUE(sink.Negotiate() && sink.Prepare());
    MediaFramePool pool;
    const double timestamps[] = {0.25, 0.50, 1.25};
    for (int i = 0; i < 3; ++i) {
        MediaFrame frame = pool.Acquire(33, 21, AV_PIX_FMT_BGRA);
        ASSERT_TRUE(frame.IsValid());
        ASSERT_GT(frame.PlaneLinesize(0), 33 * 4);
        std::fill_n(frame.RawFrame()->buf[0]->data, frame.RawFrame()->buf[0]->size,
                    static_cast<uint8_t>(40 + i));
        ASSERT_TRUE(source.Push(MediaBuffer(std::move(frame), {timestamps[i]})));
    }
    ASSERT_TRUE(source.Push(MediaBuffer::MakeEos(0)));
    ASSERT_TRUE(sink.Start());
    const auto status = done.get_future().wait_for(std::chrono::seconds(5));
    source.AbortLink();
    sink.Stop();
    ASSERT_EQ(status, std::future_status::ready);
    ASSERT_EQ(delivered.size(), 3u);
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(delivered[i].width, 32);
        EXPECT_EQ(delivered[i].height, 20);
        EXPECT_DOUBLE_EQ(delivered[i].pts, timestamps[i]);
        EXPECT_EQ(delivered[i].rgba, std::vector<uint8_t>(32u * 20u * 4u, static_cast<uint8_t>(40 + i)));
    }
}

}  // namespace
}  // namespace mvp::graph
