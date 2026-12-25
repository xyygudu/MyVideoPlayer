// The GPU parts of the recording path against exact expectations or the
// system-memory path. Skipped on machines without a suitable GPU.
#ifdef _WIN32

#include "capture/screen_source.h"
#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

extern "C" {
#include <libavutil/pixfmt.h>
}

#include "gpu/d3d11_render.h"
#include "gpu/gpu_device.h"
#include "graph/media_graph.h"
#include "mvp/capture_devices.h"
#include "nodes/video_compositor_node.h"
#include "test_support.h"

namespace mvp {
namespace {

using namespace std::chrono_literals;
using graph::MediaBuffer;
using graph::OutputCallback;
using graph::Rational;

std::shared_ptr<gpu::GpuDevice> PrimaryDevice() {
    for (const MonitorInfo& monitor : CaptureDevices::Monitors()) {
        if (monitor.primary) return gpu::GpuDevice::CreateForDisplay(monitor.id);
    }
    return nullptr;
}

/// A BGRA picture whose pixel at (x, y) is `color(x, y)`, 0xRRGGBB.
template <typename Color>
MediaFrame Picture(int width, int height, Color color) {
    MediaFramePool pool;
    MediaFrame frame = pool.Acquire(width, height, AV_PIX_FMT_BGRA);
    for (int y = 0; y < height; ++y) {
        auto* row = reinterpret_cast<uint32_t*>(frame.PlaneData(0) + y * frame.PlaneLinesize(0));
        for (int x = 0; x < width; ++x) row[x] = 0xFF000000u | color(x, y);
    }
    return frame;
}

/// The same picture in GPU memory; `pool` must outlive it.
MediaFrame OnGpu(gpu::GpuDevice* device, AVBufferRef* pool, const MediaFrame& picture) {
    AVFramePtr frame;
    EXPECT_EQ(av_hwframe_get_buffer(pool, frame.get(), 0), 0);
    MediaFrame hardware(frame.get());
    device->WritePixels(picture, 0, 0, &hardware);
    return hardware;
}

uint32_t PixelAt(const MediaFrame& bgra, int x, int y) {
    return reinterpret_cast<const uint32_t*>(bgra.PlaneData(0) + y * bgra.PlaneLinesize(0))[x] & 0xFFFFFF;
}

struct Rgb {
    double r, g, b;
};

Rgb Unpack(uint32_t rgb) {
    return {(rgb >> 16 & 0xFF) / 255.0, (rgb >> 8 & 0xFF) / 255.0, (rgb & 0xFF) / 255.0};
}

double Luma(const Rgb& c) { return 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b; }

TEST(BgraConverterTest, FollowsBt709WithLeftSitedChroma) {
    const auto device = PrimaryDevice();
    if (!device) GTEST_SKIP() << "no suitable GPU";
    constexpr int kWidth = 64;
    constexpr int kHeight = 32;
    const auto color = [](int x, int y) {
        return static_cast<uint32_t>((x * 4) << 16 | (y * 8) << 8 | (x * 37 & 0xFF));
    };
    const AVBufferRefPtr pool =
        gpu::d3d11::CreateRenderFramePool(device->DeviceRef(), AV_PIX_FMT_BGRA, kWidth, kHeight);
    const auto converter = device->CreateBgraConverter(kWidth, kHeight);
    ASSERT_TRUE(pool && converter);
    const MediaFrame nv12 =
        TransferToSoftware(converter->Convert(OnGpu(device.get(), pool.get(), Picture(kWidth, kHeight, color))));
    ASSERT_TRUE(nv12.IsValid());
    ASSERT_EQ(nv12.format(), AV_PIX_FMT_NV12);

    const auto at = [&](int x, int y) { return Unpack(color(std::clamp(x, 0, kWidth - 1), y)); };
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const double expected = 16 + 219 * Luma(at(x, y));
            ASSERT_NEAR(nv12.PlaneData(0)[y * nv12.PlaneLinesize(0) + x], expected, 1.0) << x << "," << y;
        }
    }
    for (int j = 0; j < kHeight / 2; ++j) {
        for (int i = 0; i < kWidth / 2; ++i) {
            Rgb mean{0, 0, 0};
            for (int row = 2 * j; row < 2 * j + 2; ++row) {
                for (int k = -1; k <= 1; ++k) {
                    const Rgb c = at(2 * i + k, row);
                    const double weight = (k == 0 ? 0.5 : 0.25) / 2;
                    mean.r += c.r * weight;
                    mean.g += c.g * weight;
                    mean.b += c.b * weight;
                }
            }
            const uint8_t* cbcr = nv12.PlaneData(1) + j * nv12.PlaneLinesize(1) + 2 * i;
            ASSERT_NEAR(cbcr[0], 128 + 224 * (mean.b - Luma(mean)) / 1.8556, 1.5) << i << "," << j;
            ASSERT_NEAR(cbcr[1], 128 + 224 * (mean.r - Luma(mean)) / 1.5748, 1.5) << i << "," << j;
        }
    }
}

TEST(GpuDeviceTest, WritePixelsClipsToTheFrame) {
    const auto device = PrimaryDevice();
    if (!device) GTEST_SKIP() << "no suitable GPU";
    const AVBufferRefPtr pool = gpu::d3d11::CreateRenderFramePool(device->DeviceRef(), AV_PIX_FMT_BGRA, 16, 16);
    MediaFrame frame = OnGpu(device.get(), pool.get(), Picture(16, 16, [](int, int) { return 0u; }));
    const MediaFrame stamp = Picture(8, 8, [](int x, int y) { return static_cast<uint32_t>(1 + x + 8 * y); });
    device->WritePixels(stamp, -3, -2, &frame);
    device->WritePixels(stamp, 12, 13, &frame);
    device->WritePixels(stamp, 40, 0, &frame);
    const MediaFrame result = TransferToSoftware(frame);
    EXPECT_EQ(PixelAt(result, 0, 0), 1u + 3 + 8 * 2);
    EXPECT_EQ(PixelAt(result, 4, 5), 1u + 7 + 8 * 7);
    EXPECT_EQ(PixelAt(result, 5, 5), 0u);
    EXPECT_EQ(PixelAt(result, 12, 13), 1u);
    EXPECT_EQ(PixelAt(result, 15, 15), 1u + 3 + 8 * 2);
}

// --- Camera overlay ---

/// Hands prepared buffers to the node under test.
class FeedNode : public graph::INode {
  public:
    explicit FeedNode(graph::MediaFormat format) : format_(std::move(format)) {}
    void Push(MediaBuffer buffer) { output_.Push(std::move(buffer)); }

    bool Negotiate() override {
        output_.SetFormat(format_);
        return true;
    }
    bool Prepare() override { return true; }
    bool Start() override { return true; }
    void Stop() override {}
    void Flush() override {}
    void Process(MediaBuffer, OutputCallback) override {}
    std::vector<graph::InputPort*> Inputs() override { return {}; }
    std::vector<graph::OutputPort*> Outputs() override { return {&output_}; }
    graph::NodeType Type() const override { return graph::NodeType::kSource; }
    graph::ThreadingMode Threading() const override { return graph::ThreadingMode::kActive; }
    graph::NodeState State() const override { return graph::NodeState::kRunning; }
    std::string Name() const override { return "FeedNode"; }

  private:
    graph::MediaFormat format_;
    graph::OutputPort output_{this};
};

/// Keeps the frames it receives; read them after the graph stopped.
class KeepNode : public graph::INode {
  public:
    std::vector<MediaFrame> frames;

    bool Negotiate() override { return true; }
    bool Prepare() override { return true; }
    bool Start() override { return true; }
    void Stop() override {}
    void Flush() override {}
    void Process(MediaBuffer input, OutputCallback) override {
        if (input.IsFrame()) frames.push_back(std::move(input.AsFrame()));
    }
    std::vector<graph::InputPort*> Inputs() override { return {&input_}; }
    std::vector<graph::OutputPort*> Outputs() override { return {}; }
    graph::NodeType Type() const override { return graph::NodeType::kSink; }
    graph::ThreadingMode Threading() const override { return graph::ThreadingMode::kPassive; }
    graph::NodeState State() const override { return graph::NodeState::kRunning; }
    std::string Name() const override { return "KeepNode"; }

  private:
    graph::InputPort input_{this};
};

/// The screen with the camera drawn into it, back in system memory.
MediaFrame Composite(const std::shared_ptr<gpu::GpuDevice>& device, const MediaFrame& screen, MediaFrame camera) {
    using graph::MediaFormat;
    graph::MediaGraph graph;
    graph.SetGpuDevice(device);
    const int w = screen.width();
    const int h = screen.height();
    const MediaFormat bgra = MediaFormat::Video(w, h, PixelFormat::kRGB32, Rational{30, 1});
    const MediaFormat hardware =
        MediaFormat::Video(w, h, PixelFormat::kD3D11, Rational{30, 1}, PixelFormat::kRGB32);
    auto* main = static_cast<FeedNode*>(graph.AddNode(std::make_unique<FeedNode>(device ? hardware : bgra)));
    auto* overlay = static_cast<FeedNode*>(graph.AddNode(std::make_unique<FeedNode>(
        MediaFormat::Video(camera.width(), camera.height(), PixelFormat::kRGB32, Rational{30, 1}))));
    CameraOverlayOptions options;
    options.corner = OverlayCorner::kTopRight;
    auto* compositor = graph.AddNode(std::make_unique<graph::VideoCompositorNode>(options));
    auto* keep = static_cast<KeepNode*>(graph.AddNode(std::make_unique<KeepNode>()));
    graph.Connect(main->Outputs()[0], compositor->Inputs()[0], graph::LinkCapacity::ForFrames(4));
    graph.Connect(overlay->Outputs()[0], compositor->Inputs()[1], graph::LinkCapacity::ForFrames(4));
    graph.Connect(compositor->Outputs()[0], keep->Inputs()[0], graph::LinkCapacity::ForFrames(4));
    EXPECT_TRUE(graph.Open() && graph.Negotiate() && graph.Prepare() && graph.Start());

    AVBufferRefPtr pool;
    if (device) pool = gpu::d3d11::CreateRenderFramePool(device->DeviceRef(), AV_PIX_FMT_BGRA, w, h);
    overlay->Push(MediaBuffer(std::move(camera), graph::Timestamp{0.0}));
    main->Push(MediaBuffer(device ? OnGpu(device.get(), pool.get(), screen) : MediaFrame(screen.RawFrame()),
                                  graph::Timestamp{0.0}));
    std::this_thread::sleep_for(200ms);
    graph.Stop();
    if (keep->frames.empty()) return MediaFrame();
    return device ? TransferToSoftware(keep->frames[0]) : std::move(keep->frames[0]);
}

TEST(VideoCompositorTest, DrawsTheSamePictureOnTheGpuAsInMemory) {
    const auto device = PrimaryDevice();
    if (!device) GTEST_SKIP() << "no suitable GPU";
    const auto screen_color = [](int x, int y) { return static_cast<uint32_t>((x & 0xFF) << 16 | (y & 0xFF) << 8); };
    const auto camera_color = [](int x, int y) {
        return static_cast<uint32_t>(0x200000 | (y & 0xFF) << 8 | (x & 0xFF));
    };
    const MediaFrame screen = Picture(640, 360, screen_color);
    const MediaFrame in_memory = Composite(nullptr, screen, Picture(320, 240, camera_color));
    const MediaFrame on_gpu = Composite(device, screen, Picture(320, 240, camera_color));
    ASSERT_TRUE(in_memory.IsValid() && on_gpu.IsValid());
    int overlay_pixels = 0;
    for (int y = 0; y < 360; ++y) {
        for (int x = 0; x < 640; ++x) {
            ASSERT_EQ(PixelAt(on_gpu, x, y), PixelAt(in_memory, x, y)) << x << "," << y;
            overlay_pixels += PixelAt(on_gpu, x, y) != screen_color(x, y);
        }
    }
    EXPECT_NEAR(overlay_pixels, 164 * 124, 200) << "160x120 plus a 2 px outline";
}

// --- Screen source ---

/// One picture of `area` in system memory; invalid when it cannot be taken.
MediaFrame GrabOnce(const DesktopRect& area, gpu::GpuDevice* device) {
    VideoCaptureOptions options;
    options.mode = CaptureMode::kRegion;
    options.region = area;
    const auto source = capture::CreateScreenSource(options, device);
    MediaFrame frame;
    if (!source->Open() || !source->Grab(&frame)) return MediaFrame();
    return device ? TransferToSoftware(frame) : std::move(frame);
}

int LargestDifference(const MediaFrame& a, const MediaFrame& b) {
    if (!a.IsValid() || !b.IsValid()) return 256;
    int largest = 0;
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            const uint32_t p = PixelAt(a, x, y);
            const uint32_t q = PixelAt(b, x, y);
            for (int shift = 0; shift < 24; shift += 8) {
                largest = std::max(largest, std::abs(static_cast<int>(p >> shift & 0xFF) -
                                                     static_cast<int>(q >> shift & 0xFF)));
            }
        }
    }
    return largest;
}

/// To inspect a failure.
void Save(const MediaFrame& bgra, const std::string& name) {
    CapturedFrame image;
    image.width = bgra.width();
    image.height = bgra.height();
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const uint32_t p = PixelAt(bgra, x, y);
            for (int shift : {16, 8, 0}) image.rgba.push_back(static_cast<uint8_t>(p >> shift & 0xFF));
            image.rgba.push_back(255);
        }
    }
    test::SaveImage(image, test::ScratchPath(name));
}

TEST(GpuScreenSourceTest, DrawsTheCursorLikeGdi) {
    const auto device = PrimaryDevice();
    if (!device) GTEST_SKIP() << "no suitable GPU";
    const capture::win::ScopedDpiAwareness dpi;
    POINT cursor{};
    CURSORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetCursorPos(&cursor) || !GetCursorInfo(&info) || !(info.flags & CURSOR_SHOWING)) {
        GTEST_SKIP() << "no visible cursor";
    }
    DesktopRect screen;
    for (const MonitorInfo& monitor : CaptureDevices::Monitors()) {
        if (monitor.primary) screen = monitor.bounds;
    }
    const DesktopRect area{std::clamp<int>(cursor.x - 100, 0, screen.width - 200),
                           std::clamp<int>(cursor.y - 100, 0, screen.height - 200), 200, 200};
    const test::SolidColorWindow window(area.x, area.y, area.width, area.height, 0x6090C0);
    // Whoever uses the machine may move the mouse between two pictures: try a few times.
    MediaFrame in_memory;
    MediaFrame on_gpu;
    for (int attempt = 0; attempt < 10 && LargestDifference(in_memory, on_gpu) > 2; ++attempt) {
        in_memory = GrabOnce(area, nullptr);
        on_gpu = GrabOnce(area, device.get());
    }
    ASSERT_TRUE(in_memory.IsValid() && on_gpu.IsValid());
    if (LargestDifference(in_memory, on_gpu) > 2) {
        Save(in_memory, "cursor_memory.ppm");
        Save(on_gpu, "cursor_gpu.ppm");
        ADD_FAILURE() << "compare cursor_memory.ppm and cursor_gpu.ppm";
    }
}

// Every recording captures on a thread of its own. When the last thread using
// COM ends, COM must not unload the capture DLL, which still has threads running.
TEST(GpuScreenSourceTest, SurvivesOneWindowCaptureAfterAnother) {
    const auto device = PrimaryDevice();
    if (!device) GTEST_SKIP() << "no suitable GPU";
    const test::SolidColorWindow window(40, 40, 320, 240, 0x4060A0);
    VideoCaptureOptions options;
    options.mode = CaptureMode::kWindow;
    options.window_id = window.id();
    for (int i = 0; i < 40; ++i) {
        std::thread([&] {
            const auto source = capture::CreateScreenSource(options, device.get());
            MediaFrame frame;
            EXPECT_TRUE(source->Open() && source->Grab(&frame) && frame.IsValid());
        }).join();
    }
}

}  // namespace
}  // namespace mvp

#endif  // _WIN32