// Screen recording end to end on this machine's real desktop and devices:
// device lists, the recorder graph and the files it writes (read back with
// libavformat). Device-dependent cases skip when the device is missing.
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include "mvp/capture_devices.h"
#include "mvp/recorder.h"
#include "mvp/source_probe.h"
#include "test_support.h"

namespace mvp {
namespace {

using namespace std::chrono_literals;

// What a demuxer sees in one stream of a finished recording.
struct StreamSummary {
    int packets{0};
    double end_seconds{0.0};  // Largest pts + duration
};

StreamSummary Summarize(const std::string& path, AVMediaType type) {
    StreamSummary summary;
    AVFormatContext* ctx = nullptr;
    if (avformat_open_input(&ctx, path.c_str(), nullptr, nullptr) < 0) {
        ADD_FAILURE() << "cannot open " << path;
        return summary;
    }
    avformat_find_stream_info(ctx, nullptr);
    const int index = av_find_best_stream(ctx, type, -1, -1, nullptr, 0);
    AVPacket* pkt = av_packet_alloc();
    while (index >= 0 && av_read_frame(ctx, pkt) >= 0) {
        if (pkt->stream_index == index) {
            ++summary.packets;
            if (pkt->pts != AV_NOPTS_VALUE) {
                const double end = (pkt->pts + pkt->duration) * av_q2d(ctx->streams[index]->time_base);
                summary.end_seconds = std::max(summary.end_seconds, end);
            }
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    avformat_close_input(&ctx);
    return summary;
}

using Yuv = std::array<double, 3>;

// Mean Y, Cb, Cr of every frame of an 8-bit 4:2:0 recording.
std::vector<Yuv> FramesYuv(const std::string& path) {
    std::vector<Yuv> frames;
    AVFormatContext* ctx = nullptr;
    if (avformat_open_input(&ctx, path.c_str(), nullptr, nullptr) < 0) return frames;
    avformat_find_stream_info(ctx, nullptr);
    const AVCodec* codec = nullptr;
    const int index = av_find_best_stream(ctx, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    AVCodecContext* decoder = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(decoder, ctx->streams[index]->codecpar);
    avcodec_open2(decoder, codec, nullptr);
    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    for (bool more = true; more;) {
        more = av_read_frame(ctx, pkt) >= 0;
        if (more && pkt->stream_index != index) {
            av_packet_unref(pkt);
            continue;
        }
        avcodec_send_packet(decoder, more ? pkt : nullptr);
        av_packet_unref(pkt);
        while (avcodec_receive_frame(decoder, frame) >= 0) {
            Yuv& mean = frames.emplace_back();
            for (int plane = 0; plane < 3; ++plane) {
                const int w = plane ? frame->width / 2 : frame->width;
                const int h = plane ? frame->height / 2 : frame->height;
                double sum = 0;
                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) sum += frame->data[plane][y * frame->linesize[plane] + x];
                }
                mean[plane] = sum / (static_cast<double>(w) * h);
            }
        }
    }
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&decoder);
    avformat_close_input(&ctx);
    return frames;
}

// The names of an MP4's top-level boxes, each followed by a space.
std::string TopLevelBoxes(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::string names;
    unsigned char head[8];
    while (file.read(reinterpret_cast<char*>(head), 8)) {
        const uint32_t size = head[0] << 24 | head[1] << 16 | head[2] << 8 | head[3];
        names.append(reinterpret_cast<char*>(head) + 4, 4).append(" ");
        if (size < 8) break;  // 64-bit or open-ended: not in these short files
        file.seekg(size - 8, std::ios::cur);
    }
    return names;
}

// Limited-range BT.709, the way the recorder encodes and tags the screen.
Yuv ExpectedYuv(uint32_t rgb) {
    const double r = (rgb >> 16 & 0xFF) / 255.0;
    const double g = (rgb >> 8 & 0xFF) / 255.0;
    const double b = (rgb & 0xFF) / 255.0;
    const double y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
    return {16 + 219 * y, 128 + 224 * (b - y) / 1.8556, 128 + 224 * (r - y) / 1.5748};
}

// 640x360 at the top-left of the primary monitor, 30 fps, H.264 + AAC.
RecordOptions RegionRecording(const std::string& path) {
    RecordOptions options;
    options.video.mode = CaptureMode::kRegion;
    options.video.region = {0, 0, 640, 360};
    options.video.frame_rate = 30;
    options.video_encoder.codec_name = "libx264";
    options.video_encoder.crf = 30;
    options.audio_encoder.codec_name = "aac";
    options.audio_encoder.rate_control = RateControlMode::kBitrate;
    options.audio_encoder.bitrate_bps = 128000;
    options.output_path = path;
    return options;
}

// Drives one recording: `script` runs between its first moment and Stop();
// then waits for the completion. kFailed if it did not complete in time.
RecordResult Record(Recorder& recorder, const RecordOptions& options, const std::function<void()>& script) {
    std::promise<void> recording;
    std::promise<RecordResult> done;
    std::future<RecordResult> result = done.get_future();
    recorder.SetStateCallback([&recording](RecorderState state) {
        if (state == RecorderState::kRecording) recording.set_value();
    });
    recorder.SetCompletionCallback([&done](RecordResult r) { done.set_value(r); });
    EXPECT_TRUE(recorder.Prepare(options));
    recorder.Start();
    if (recording.get_future().wait_for(10s) != std::future_status::ready) {
        ADD_FAILURE() << "the recording did not start";
        recorder.Cancel();
        result.wait();
        return RecordResult::kFailed;
    }
    script();
    recorder.Stop();
    const RecorderState after_stop = recorder.State();
    EXPECT_TRUE(after_stop == RecorderState::kStopping || after_stop == RecorderState::kIdle);
    if (result.wait_for(30s) != std::future_status::ready) {
        ADD_FAILURE() << "the recording did not complete";
        return RecordResult::kFailed;
    }
    EXPECT_EQ(recorder.State(), RecorderState::kIdle);
    return result.get();
}

RecordResult RecordFor(const RecordOptions& options, std::chrono::milliseconds duration) {
    Recorder recorder;
    return Record(recorder, options, [duration] { std::this_thread::sleep_for(duration); });
}

void ExpectTwoSecondsOfVideo(const std::string& path) {
    const SourceInfo info = SourceProbe::Probe(path);
    ASSERT_EQ(info.video_streams.size(), 1u);
    EXPECT_EQ(info.video_streams[0].width, 640);
    EXPECT_EQ(info.video_streams[0].height, 360);
    const StreamSummary video = Summarize(path, AVMEDIA_TYPE_VIDEO);
    EXPECT_GE(video.packets, 40) << "most 30 fps slots of 2 s should be captured";
    EXPECT_LE(video.packets, 62);
    EXPECT_NEAR(video.end_seconds, 2.0, 0.3);
}

TEST(CaptureDevicesTest, ListsMonitorsWithOnePrimaryAtTheOrigin) {
    const std::vector<MonitorInfo> monitors = CaptureDevices::Monitors();
    ASSERT_FALSE(monitors.empty());
    EXPECT_EQ(std::count_if(monitors.begin(), monitors.end(), [](const MonitorInfo& m) { return m.primary; }), 1);
    for (const MonitorInfo& monitor : monitors) {
        EXPECT_FALSE(monitor.id.empty());
        EXPECT_FALSE(monitor.bounds.IsEmpty());
        if (monitor.primary) {
            EXPECT_EQ(monitor.bounds.x, 0);
            EXPECT_EQ(monitor.bounds.y, 0);
        }
    }
}

TEST(CaptureDevicesTest, DeviceListsAreWellFormed) {
    for (AudioDeviceKind kind : {AudioDeviceKind::kOutput, AudioDeviceKind::kInput}) {
        const std::vector<AudioDeviceInfo> devices = CaptureDevices::AudioDevices(kind);
        EXPECT_LE(std::count_if(devices.begin(), devices.end(), [](const auto& d) { return d.is_default; }), 1);
        for (const AudioDeviceInfo& device : devices) {
            EXPECT_FALSE(device.id.empty());
        }
    }
    for (const CameraInfo& camera : CaptureDevices::Cameras()) {
        EXPECT_FALSE(camera.id.empty());
    }
    for (const WindowInfo& window : CaptureDevices::Windows()) {
        EXPECT_NE(window.id, 0u);
        EXPECT_FALSE(window.bounds.IsEmpty());
    }
}

TEST(CaptureDevicesTest, Libx264IsAlwaysAnAvailableEncoder) {
    const std::vector<std::string> encoders = CaptureDevices::VideoEncoders();
    EXPECT_NE(std::find(encoders.begin(), encoders.end(), "libx264"), encoders.end());
}

TEST(RecorderTest, RecordsARegionWithGdi) {
    RecordOptions options = RegionRecording(test::ScratchPath("record_gdi.mp4"));
    options.video.method = ScreenCaptureMethod::kGdi;
    ASSERT_EQ(RecordFor(options, 2s), RecordResult::kSucceeded);
    ExpectTwoSecondsOfVideo(options.output_path);
    EXPECT_TRUE(SourceProbe::Probe(options.output_path).audio_streams.empty());
}

TEST(RecorderTest, RecordsARegionWithDesktopDuplication) {
    RecordOptions options = RegionRecording(test::ScratchPath("record_dxgi.mkv"));
    options.video.method = ScreenCaptureMethod::kDesktopDuplication;  // GDI if unavailable
    options.video.highlight_clicks = true;
    ASSERT_EQ(RecordFor(options, 2s), RecordResult::kSucceeded);
    ExpectTwoSecondsOfVideo(options.output_path);
}

// One way pictures travel from the screen to the encoder.
struct PicturePath {
    const char* name;
    ScreenCaptureMethod method;
    bool gpu;
    const char* encoder;
};

// Whatever the display mode: 8-bit desktop duplication of an HDR desktop, for
// one, turns mid-tones into white.
class RecordedColorTest : public ::testing::TestWithParam<PicturePath> {};

TEST_P(RecordedColorTest, MatchesTheScreen) {
    const std::vector<std::string> encoders = CaptureDevices::VideoEncoders();
    if (std::find(encoders.begin(), encoders.end(), GetParam().encoder) == encoders.end()) {
        GTEST_SKIP() << "no " << GetParam().encoder;
    }
    for (const uint32_t rgb : {0x00C000u, 0xD0D0D0u, 0x4060A0u}) {
        const test::SolidColorWindow window(0, 0, 640, 360, rgb);
        RecordOptions options = RegionRecording(test::ScratchPath("record_color.mp4"));
        options.video.method = GetParam().method;
        options.gpu_processing = GetParam().gpu;
        options.video.capture_cursor = false;
        options.video_encoder.codec_name = GetParam().encoder;
        options.video_encoder.crf = 12;
        Recorder recorder;
        ASSERT_EQ(Record(recorder, options, [] { std::this_thread::sleep_for(500ms); }), RecordResult::kSucceeded);
        if (GetParam().gpu && !recorder.Sources().gpu_processing) {
            GTEST_SKIP() << "no GPU can process the pictures here";
        }
        EXPECT_EQ(recorder.Sources().gpu_processing, GetParam().gpu);
        const std::vector<Yuv> frames = FramesYuv(options.output_path);
        const Yuv expected = ExpectedYuv(rgb);
        ASSERT_GT(frames.size(), 5u);
        // The first one too: desktop duplication starts out with a black image.
        for (size_t i = 0; i < frames.size(); ++i) {
            for (size_t c = 0; c < 3; ++c) {
                ASSERT_NEAR(frames[i][c], expected[c], 2.0) << "frame " << i << " component " << c << " of " << rgb;
            }
        }
    }
}

INSTANTIATE_TEST_SUITE_P(
    Paths, RecordedColorTest,
    ::testing::Values(PicturePath{"GpuX264", ScreenCaptureMethod::kAuto, true, "libx264"},
                      PicturePath{"GpuNvenc", ScreenCaptureMethod::kAuto, true, "h264_nvenc"},
                      PicturePath{"MemoryX264", ScreenCaptureMethod::kAuto, false, "libx264"},
                      PicturePath{"MemoryNvenc", ScreenCaptureMethod::kAuto, false, "h264_nvenc"},
                      PicturePath{"GdiX264", ScreenCaptureMethod::kGdi, false, "libx264"}),
    [](const auto& info) { return std::string(info.param.name); });

// Window mode, with a script acting on the window in the middle of the recording.
class WindowRecordingTest : public ::testing::Test {
  protected:
    static constexpr uint32_t kColor = 0x4060A0;

    void RecordWindow(ScreenCaptureMethod method, const std::function<void()>& script) {
        RecordOptions options = RegionRecording(test::ScratchPath("record_window.mp4"));
        options.video.mode = CaptureMode::kWindow;
        options.video.window_id = window_.id();
        options.video.method = method;
        options.video.capture_cursor = false;
        options.video_encoder.crf = 12;
        ASSERT_EQ(Record(recorder_, options, [&] {
                      std::this_thread::sleep_for(400ms);
                      script();
                      std::this_thread::sleep_for(600ms);
                  }),
                  RecordResult::kSucceeded);
        on_gpu_ = recorder_.Sources().gpu_processing;
        frames_ = FramesYuv(options.output_path);
        ASSERT_GT(frames_.size(), 15u);
        const SourceInfo info = SourceProbe::Probe(options.output_path);
        ASSERT_EQ(info.video_streams.size(), 1u);
        EXPECT_EQ(info.video_streams[0].width, 320);
        EXPECT_EQ(info.video_streams[0].height, 240);
    }

    // `share` of the frame shows the window, the rest is black.
    static void ExpectWindow(const Yuv& frame, double share = 1.0) {
        for (size_t c = 0; c < 3; ++c) {
            EXPECT_NEAR(frame[c], share * ExpectedYuv(kColor)[c] + (1 - share) * ExpectedYuv(0)[c], 2.0) << c;
        }
    }

    test::SolidColorWindow window_{40, 40, 320, 240, kColor};
    Recorder recorder_;
    std::vector<Yuv> frames_;
    bool on_gpu_{false};
};

TEST_F(WindowRecordingTest, FollowsTheWindow) {
    for (ScreenCaptureMethod method : {ScreenCaptureMethod::kAuto, ScreenCaptureMethod::kGdi}) {
        window_.MoveTo(40, 40);
        RecordWindow(method, [&] { window_.MoveTo(500, 300); });
        ExpectWindow(frames_.front());
        ExpectWindow(frames_.back());
    }
}

TEST_F(WindowRecordingTest, IgnoresWindowsThatCoverIt) {
    std::optional<test::SolidColorWindow> cover;
    RecordWindow(ScreenCaptureMethod::kAuto, [&] { cover.emplace(0, 0, 500, 400, 0xFFFFFF); });
    if (!on_gpu_) GTEST_SKIP() << "no GPU to capture the window with";
    for (const Yuv& frame : frames_) ExpectWindow(frame);
}

TEST_F(WindowRecordingTest, FitsAResizedWindowIntoTheVideo) {
    RecordWindow(ScreenCaptureMethod::kAuto, [&] { window_.Resize(160, 120); });
    if (!on_gpu_) GTEST_SKIP() << "no GPU to capture the window with";
    ExpectWindow(frames_.front());
    ExpectWindow(frames_.back(), 0.25);  // At its own size, in the middle

    window_.Resize(320, 240);
    RecordWindow(ScreenCaptureMethod::kAuto, [&] { window_.Resize(960, 480); });
    ExpectWindow(frames_.back(), 2.0 / 3.0);  // Scaled down to 320x160
}

TEST_F(WindowRecordingTest, HoldsTheLastPictureOfAMinimizedWindow) {
    RecordWindow(ScreenCaptureMethod::kAuto, [&] { window_.Minimize(); });
    ExpectWindow(frames_.back());
}

// Pictures drawn during a pause must not show up after it.
TEST_F(WindowRecordingTest, SkipsWhatTheWindowDrewWhilePaused) {
    RecordWindow(ScreenCaptureMethod::kAuto, [&] {
        recorder_.Pause();
        for (const uint32_t rgb : {0xFF0000u, 0x00FF00u, 0x0000FFu, 0xFFFFFFu, kColor}) {
            window_.SetColor(rgb);
            std::this_thread::sleep_for(60ms);
        }
        recorder_.Resume();
    });
    for (const Yuv& frame : frames_) ExpectWindow(frame);
}

// A copy taken while recording is what a crash would leave behind.
TEST(RecorderTest, AnMp4CutOffByACrashStillPlays) {
    const RecordOptions options = RegionRecording(test::ScratchPath("record_crash.mp4"));
    const std::string cut_off = test::ScratchPath("record_crash_copy.mp4");
    Recorder recorder;
    ASSERT_EQ(Record(recorder, options, [&] {
                  std::this_thread::sleep_for(5500ms);
                  std::filesystem::copy_file(options.output_path, cut_off);
              }),
              RecordResult::kSucceeded);
    const StreamSummary partial = Summarize(cut_off, AVMEDIA_TYPE_VIDEO);
    EXPECT_GE(partial.end_seconds, 3.0) << "at most the last 2 s fragment may be missing";

    const StreamSummary complete = Summarize(options.output_path, AVMEDIA_TYPE_VIDEO);
    EXPECT_NEAR(complete.end_seconds, 5.5, 0.5);
    EXPECT_EQ(TopLevelBoxes(options.output_path), "ftyp free mdat moov ") << "finished: a regular MP4";
}

TEST(RecorderTest, StopsWithACompleteFileBeforeTheDiskIsFull) {
    RecordOptions options = RegionRecording(test::ScratchPath("record_disk_full.mp4"));
    const std::string ballast = test::ScratchPath("ballast.bin");
    const auto free_now = [&] {
        return static_cast<int64_t>(std::filesystem::space(std::filesystem::path(ballast).parent_path()).available);
    };
    constexpr int64_t kBallast = 256LL * 1024 * 1024;
    options.min_free_bytes = free_now() - kBallast / 2;
    Recorder recorder;
    // It ends by itself: the script waits for that before Stop() is called.
    EXPECT_EQ(Record(recorder, options, [&] {
                  std::this_thread::sleep_for(500ms);
                  std::ofstream(ballast, std::ios::binary).put(0);
                  std::filesystem::resize_file(ballast, static_cast<uintmax_t>(kBallast));
                  test::WaitUntil([&] { return recorder.State() == RecorderState::kIdle; }, 10s);
                  std::filesystem::remove(ballast);
              }),
              RecordResult::kDiskFull)
        << "the recording ignored the shrinking disk";
    EXPECT_GT(Summarize(options.output_path, AVMEDIA_TYPE_VIDEO).packets, 0);
}

TEST(RecorderTest, ReportsProgressWhileRecording) {
    Recorder recorder;
    RecordingStats stats;
    const RecordOptions options = RegionRecording(test::ScratchPath("record_stats.mp4"));
    ASSERT_EQ(Record(recorder, options, [&] {
                  std::this_thread::sleep_for(1500ms);
                  stats = recorder.Stats();
              }),
              RecordResult::kSucceeded);
    EXPECT_NEAR(stats.elapsed_seconds, 1.5, 0.3);
    EXPECT_GT(stats.frames_captured, 25);
    EXPECT_GT(stats.bytes_written, 0);
    const RecordingStats final_stats = recorder.Stats();
    EXPECT_GE(final_stats.elapsed_seconds, stats.elapsed_seconds);
    EXPECT_LT(final_stats.elapsed_seconds, 2.0) << "the elapsed time freezes at Stop()";
}

// The paused second is cut out: 2 s recorded over 3 s of wall time.
TEST(RecorderTest, PausedTimeIsLeftOut) {
    Recorder recorder;
    const RecordOptions options = RegionRecording(test::ScratchPath("record_pause.mp4"));
    ASSERT_EQ(Record(recorder, options, [&] {
                  std::this_thread::sleep_for(1s);
                  recorder.Pause();
                  EXPECT_EQ(recorder.State(), RecorderState::kPaused);
                  std::this_thread::sleep_for(1s);
                  recorder.Resume();
                  EXPECT_EQ(recorder.State(), RecorderState::kRecording);
                  std::this_thread::sleep_for(1s);
              }),
              RecordResult::kSucceeded);
    ExpectTwoSecondsOfVideo(options.output_path);
}

// Loopback delivers nothing while the system is silent: the mixer must turn
// that into silence covering the whole recording.
TEST(RecorderTest, RecordsSystemAudioEvenWhenSilent) {
    if (CaptureDevices::AudioDevices(AudioDeviceKind::kOutput).empty()) {
        GTEST_SKIP() << "no audio output device";
    }
    RecordOptions options = RegionRecording(test::ScratchPath("record_loopback.mp4"));
    options.system_audio.enabled = true;
    Recorder recorder;
    ASSERT_EQ(Record(recorder, options, [] { std::this_thread::sleep_for(2s); }), RecordResult::kSucceeded);
    ASSERT_TRUE(recorder.Sources().system_audio);

    const SourceInfo info = SourceProbe::Probe(options.output_path);
    ASSERT_EQ(info.audio_streams.size(), 1u);
    EXPECT_EQ(info.audio_streams[0].sample_rate, 48000);
    EXPECT_EQ(info.audio_streams[0].channels, 2);
    EXPECT_NEAR(Summarize(options.output_path, AVMEDIA_TYPE_AUDIO).end_seconds, 2.0, 0.3);
    ExpectTwoSecondsOfVideo(options.output_path);
}

TEST(RecorderTest, MixesTheMicrophoneWithSystemAudio) {
    if (CaptureDevices::AudioDevices(AudioDeviceKind::kInput).empty()) {
        GTEST_SKIP() << "no microphone";
    }
    RecordOptions options = RegionRecording(test::ScratchPath("record_mic.mp4"));
    options.system_audio.enabled = !CaptureDevices::AudioDevices(AudioDeviceKind::kOutput).empty();
    options.microphone.enabled = true;
    options.microphone.volume = 1.5f;
    Recorder recorder;
    ASSERT_EQ(Record(recorder, options, [] { std::this_thread::sleep_for(2s); }), RecordResult::kSucceeded);
    if (!recorder.Sources().microphone) {
        GTEST_SKIP() << "the microphone could not be opened (privacy settings?)";
    }
    ASSERT_EQ(SourceProbe::Probe(options.output_path).audio_streams.size(), 1u);
    EXPECT_NEAR(Summarize(options.output_path, AVMEDIA_TYPE_AUDIO).end_seconds, 2.0, 0.3);
}

TEST(RecorderTest, OverlaysTheCamera) {
    const std::vector<CameraInfo> cameras = CaptureDevices::Cameras();
    if (cameras.empty()) {
        GTEST_SKIP() << "no camera";
    }
    RecordOptions options = RegionRecording(test::ScratchPath("record_camera.mp4"));
    options.camera.enabled = true;
    options.camera.device_id = cameras[0].id;
    options.camera.corner = OverlayCorner::kTopLeft;
    Recorder recorder;
    ASSERT_EQ(Record(recorder, options, [] { std::this_thread::sleep_for(2s); }), RecordResult::kSucceeded);
    if (!recorder.Sources().camera) {
        GTEST_SKIP() << "the camera could not be opened (in use or blocked)";
    }
    ExpectTwoSecondsOfVideo(options.output_path);
}

// Optional sources that cannot be opened are left out; the recording goes on.
TEST(RecorderTest, RecordsWithoutOptionalSourcesThatFailToOpen) {
    RecordOptions options = RegionRecording(test::ScratchPath("record_fallback.mp4"));
    options.microphone.enabled = true;
    options.microphone.device_id = "{no-such-microphone}";
    options.camera.enabled = true;
    options.camera.device_id = "\\\\?\\no-such-camera";
    Recorder recorder;
    ASSERT_EQ(Record(recorder, options, [] { std::this_thread::sleep_for(2s); }), RecordResult::kSucceeded);
    EXPECT_FALSE(recorder.Sources().microphone);
    EXPECT_FALSE(recorder.Sources().camera);
    ExpectTwoSecondsOfVideo(options.output_path);
    EXPECT_TRUE(SourceProbe::Probe(options.output_path).audio_streams.empty());
}

TEST(RecorderTest, ReportsARecordingThatCannotStart) {
    RecordOptions empty_region = RegionRecording(test::ScratchPath("record_not_started.mp4"));
    empty_region.video.region = {100, 100, 0, 0};
    RecordOptions full_disk = RegionRecording(empty_region.output_path);
    full_disk.min_free_bytes = 1LL << 60;
    for (const RecordOptions& options : {empty_region, full_disk}) {
        std::promise<RecordResult> done;
        std::future<RecordResult> result = done.get_future();
        Recorder recorder;
        recorder.SetCompletionCallback([&done](RecordResult r) { done.set_value(r); });
        ASSERT_TRUE(recorder.Prepare(options));  // Reported without waiting for Start()
        ASSERT_EQ(result.wait_for(10s), std::future_status::ready);
        EXPECT_EQ(result.get(), RecordResult::kNotStarted);
        EXPECT_FALSE(std::filesystem::exists(options.output_path));
    }
}

// The countdown: devices are open long before the recording begins. Nothing
// from that time may get into the file, and nothing may be missing.
TEST(RecorderTest, StartsAtOnceWhenPreparedAhead) {
    test::SolidColorWindow window(40, 40, 320, 240, 0xFF0000);
    RecordOptions options = RegionRecording(test::ScratchPath("record_prepared.mp4"));
    options.video.mode = CaptureMode::kWindow;
    options.video.window_id = window.id();
    options.video.capture_cursor = false;
    options.video_encoder.crf = 12;
    options.system_audio.enabled = !CaptureDevices::AudioDevices(AudioDeviceKind::kOutput).empty();
    options.microphone.enabled = !CaptureDevices::AudioDevices(AudioDeviceKind::kInput).empty();
    std::promise<void> ready, recording;
    std::promise<RecordResult> done;
    Recorder recorder;
    recorder.SetStateCallback([&](RecorderState s) { (s == RecorderState::kReady ? ready : recording).set_value(); });
    recorder.SetCompletionCallback([&](RecordResult r) { done.set_value(r); });
    ASSERT_TRUE(recorder.Prepare(options));
    ASSERT_EQ(ready.get_future().wait_for(10s), std::future_status::ready);
    for (const uint32_t rgb : {0x00FF00u, 0x0000FFu, 0xFFFFFFu, 0x4060A0u}) {
        std::this_thread::sleep_for(500ms);
        window.SetColor(rgb);
    }
    std::this_thread::sleep_for(200ms);
    EXPECT_NEAR(recorder.Stats().elapsed_seconds, 0.0, 0.001);

    const auto begin = std::chrono::steady_clock::now();
    recorder.Start();
    ASSERT_EQ(recording.get_future().wait_for(10s), std::future_status::ready);
    EXPECT_LT(std::chrono::steady_clock::now() - begin, 100ms);
    std::this_thread::sleep_for(2s);
    recorder.Stop();
    ASSERT_EQ(done.get_future().get(), RecordResult::kSucceeded);

    const std::vector<Yuv> frames = FramesYuv(options.output_path);
    ASSERT_GT(frames.size(), 40u);
    for (size_t c = 0; c < 3; ++c) EXPECT_NEAR(frames.front()[c], ExpectedYuv(0x4060A0)[c], 2.0) << c;
    EXPECT_NEAR(Summarize(options.output_path, AVMEDIA_TYPE_VIDEO).end_seconds, 2.0, 0.2);
    if (recorder.Sources().system_audio || recorder.Sources().microphone) {
        EXPECT_NEAR(Summarize(options.output_path, AVMEDIA_TYPE_AUDIO).end_seconds, 2.0, 0.2);
    }
}

}  // namespace
}  // namespace mvp
