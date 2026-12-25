// End-to-end transcodes of generated clips, checked with libavformat.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

extern "C" {
#include <libavformat/avformat.h>
}

#include "base/ffmpeg_utils.h"
#include "mvp/source_probe.h"
#include "mvp/transcoder.h"
#include "test_support.h"

namespace mvp {
namespace {

using namespace std::chrono_literals;

TranscodeOptions H264Aac() {
    TranscodeOptions options;
    options.video.codec_name = "libx264";
    options.video.preset = "ultrafast";
    options.video.gop_size = 50;
    options.audio.codec_name = "aac";
    options.audio.rate_control = RateControlMode::kBitrate;
    options.audio.bitrate_bps = 128000;
    return options;
}

// Runs one transcode to the end; kFailed if it did not finish in time.
TranscodeResult RunTranscode(const std::string& input, const std::string& output,
                             const TranscodeOptions& options, std::chrono::seconds timeout = 120s) {
    std::promise<TranscodeResult> done;
    std::future<TranscodeResult> result = done.get_future();
    Transcoder transcoder;
    transcoder.SetInput(input);
    transcoder.SetOutput(output, options);
    transcoder.SetCompletionCallback([&done](TranscodeResult r) { done.set_value(r); });
    transcoder.Start();  // A failed start reports kFailed through the callback.
    if (result.wait_for(timeout) != std::future_status::ready) {
        ADD_FAILURE() << "transcode of " << input << " did not finish";
        transcoder.Cancel();
        return TranscodeResult::kFailed;
    }
    return result.get();
}

// What a demuxer sees in one stream of a finished file.
struct StreamTimeline {
    int packets{0};
    bool dts_increasing{true};
    double start_seconds{INFINITY};
    double end_seconds{0.0};  // Largest pts + duration
    double track_duration{0.0};  // B-frame MP4 packets can lack individual durations.
};

StreamTimeline ReadTimeline(const std::string& path, AVMediaType type) {
    StreamTimeline timeline;
    AVFormatContext* ctx = nullptr;
    if (avformat_open_input(&ctx, path.c_str(), nullptr, nullptr) < 0) {
        ADD_FAILURE() << "cannot open " << path;
        return timeline;
    }
    avformat_find_stream_info(ctx, nullptr);
    const int index = av_find_best_stream(ctx, type, -1, -1, nullptr, 0);
    if (index >= 0 && ctx->streams[index]->duration != AV_NOPTS_VALUE) {
        const auto* stream = ctx->streams[index];
        timeline.track_duration = stream->duration * av_q2d(stream->time_base);
    }
    AVPacket* pkt = av_packet_alloc();
    int64_t last_dts = AV_NOPTS_VALUE;
    while (index >= 0 && av_read_frame(ctx, pkt) >= 0) {
        if (pkt->stream_index == index) {
            ++timeline.packets;
            if (last_dts != AV_NOPTS_VALUE && pkt->dts != AV_NOPTS_VALUE && pkt->dts <= last_dts) {
                timeline.dts_increasing = false;
            }
            last_dts = pkt->dts;
            if (pkt->pts != AV_NOPTS_VALUE) {
                const double start = pkt->pts * av_q2d(ctx->streams[index]->time_base);
                timeline.start_seconds = std::min(timeline.start_seconds, start);
                const double end = (pkt->pts + pkt->duration) * av_q2d(ctx->streams[index]->time_base);
                timeline.end_seconds = std::max(timeline.end_seconds, end);
            }
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    avformat_close_input(&ctx);
    return timeline;
}

// Inspect decoded frames in presentation order, including delayed B frames.
// Packet counts alone miss damaged pictures; track container DTS separately.
struct DecodedStream {
    std::vector<double> pts;
    std::vector<float> audio_peaks;
    AVRational sar{};
};

DecodedStream Decode(const std::string& path, AVMediaType type) {
    DecodedStream result;
    AVFormatContext* ctx = nullptr;
    if (avformat_open_input(&ctx, path.c_str(), nullptr, nullptr) < 0) {
        ADD_FAILURE() << "cannot open " << path;
        return result;
    }
    avformat_find_stream_info(ctx, nullptr);
    const AVCodec* codec = nullptr;
    const int index = av_find_best_stream(ctx, type, -1, -1, &codec, 0);
    AVCodecContext* decoder = avcodec_alloc_context3(codec);
    if (index < 0 || !decoder || avcodec_parameters_to_context(decoder, ctx->streams[index]->codecpar) < 0 ||
        avcodec_open2(decoder, codec, nullptr) < 0) {
        ADD_FAILURE() << "cannot decode " << path;
    } else {
        auto* stream = ctx->streams[index];
        AVPacketPtr packet;
        AVFramePtr frame;
        for (bool more = true; more;) {
            packet.unref();
            more = av_read_frame(ctx, packet.get()) >= 0;
            if (more && packet->stream_index != index) continue;
            if (avcodec_send_packet(decoder, more ? packet.get() : nullptr) < 0) {
                ADD_FAILURE() << "decoder rejected a packet in " << path;
                break;
            }
            while (avcodec_receive_frame(decoder, frame.get()) >= 0) {
                EXPECT_NE(frame->pts, AV_NOPTS_VALUE);
                result.pts.push_back(frame->pts * av_q2d(stream->time_base));
                if (type == AVMEDIA_TYPE_VIDEO) {
                    result.sar = av_guess_sample_aspect_ratio(ctx, stream, frame.get());
                } else if (frame->format == AV_SAMPLE_FMT_FLTP) {  // AAC
                    const auto* samples = reinterpret_cast<const float*>(frame->extended_data[0]);
                    float peak = 0;
                    for (int i = 0; i < frame->nb_samples; ++i) peak = std::max(peak, std::abs(samples[i]));
                    result.audio_peaks.push_back(peak);
                }
            }
        }
    }
    avcodec_free_context(&decoder);
    avformat_close_input(&ctx);
    return result;
}

TEST(TranscoderTest, SelectedStreamsAreIndependentOfContainerOrder) {
    for (const auto& input : {"audio_only.m4a", "h264_aac_25fps.mp4", "audio_first.mp4"}) {
        SCOPED_TRACE(input);
        auto options = H264Aac();
        if (std::string(input) == "h264_aac_25fps.mp4") options.video.codec_name.clear();
        const auto output = test::ScratchPath("selected.mp4");
        ASSERT_EQ(RunTranscode(test::MediaPath(input), output, options), TranscodeResult::kSucceeded);
        auto info = SourceProbe::Probe(output);
        EXPECT_EQ(info.video_streams.size(), std::string(input) == "audio_first.mp4" ? 1u : 0u);
        EXPECT_EQ(info.audio_streams.size(), 1u);
        EXPECT_FALSE(Decode(output, AVMEDIA_TYPE_AUDIO).pts.empty());
        EXPECT_NEAR(ReadTimeline(output, AVMEDIA_TYPE_AUDIO).end_seconds, 6.0, 0.1);
    }
    auto video_only = H264Aac();
    video_only.audio.codec_name.clear();
    const auto output = test::ScratchPath("video_only.mp4");
    ASSERT_EQ(RunTranscode(test::MediaPath("audio_first.mp4"), output, video_only), TranscodeResult::kSucceeded);
    EXPECT_TRUE(SourceProbe::Probe(output).audio_streams.empty());
    EXPECT_EQ(Decode(output, AVMEDIA_TYPE_VIDEO).pts.size(), 150u);
}

TEST(TranscoderTest, SparseTracksFinishWithoutWaitingForTheAbsentStream) {
    struct Case {
        const char* file;
        int frames;
        double video_start, video_end, audio_start, audio_end;
    };
    const Case cases[] = {
        {"video_early.mp4", 75, 0, 3, 0, 19}, {"video_late.mp4", 75, 16, 19, 0, 19},
        {"audio_early.mp4", 750, 0, 30, 0, 2}, {"audio_late.mp4", 750, 0, 30, 28, 30},
    };
    for (const auto& clip : cases) {
        SCOPED_TRACE(clip.file);
        const auto output = test::ScratchPath(clip.file);
        ASSERT_EQ(RunTranscode(test::MediaPath(clip.file), output, H264Aac(), 15s), TranscodeResult::kSucceeded);
        const auto video = ReadTimeline(output, AVMEDIA_TYPE_VIDEO);
        const auto audio = ReadTimeline(output, AVMEDIA_TYPE_AUDIO);
        EXPECT_TRUE(video.dts_increasing);
        EXPECT_TRUE(audio.dts_increasing);
        EXPECT_EQ(video.packets, clip.frames);
        EXPECT_NEAR(video.start_seconds, clip.video_start, 0.1);
        EXPECT_NEAR(video.end_seconds, clip.video_end, 0.1);
        EXPECT_NEAR(audio.start_seconds, clip.audio_start, 0.1);
        EXPECT_NEAR(audio.end_seconds, clip.audio_end, 0.1);
    }
}

TEST(TranscoderTest, PreservesVariableRatePicturesTimingAndAspectRatio) {
    const auto input = test::MediaPath("variable_rate.mp4");
    const auto output = test::ScratchPath("vfr.mp4");
    ASSERT_EQ(RunTranscode(input, output, H264Aac()), TranscodeResult::kSucceeded);
    const auto before = Decode(input, AVMEDIA_TYPE_VIDEO);
    const auto after = Decode(output, AVMEDIA_TYPE_VIDEO);
    ASSERT_EQ(before.pts.size(), 150u);
    ASSERT_EQ(after.pts.size(), before.pts.size());
    for (size_t i = 0; i < before.pts.size(); ++i) {
        EXPECT_NEAR(after.pts[i], before.pts[i], 0.001) << "frame " << i;
    }
    EXPECT_EQ(av_cmp_q(after.sar, AVRational{4, 3}), 0);
    const auto info = SourceProbe::Probe(output);
    ASSERT_EQ(info.video_streams.size(), 1u);
    EXPECT_EQ(info.video_streams[0].width, 160);
    EXPECT_EQ(info.video_streams[0].height, 90);
    const auto video = ReadTimeline(output, AVMEDIA_TYPE_VIDEO);
    EXPECT_TRUE(video.dts_increasing);
    EXPECT_NEAR(video.track_duration, ReadTimeline(input, AVMEDIA_TYPE_VIDEO).track_duration, 0.001);
}

TEST(TranscoderTest, RecoversRawH264FrameTimes) {
    const auto output = test::ScratchPath("raw_h264.mp4");
    ASSERT_EQ(RunTranscode(test::MediaPath("untimed.h264"), output, H264Aac()), TranscodeResult::kSucceeded);
    const auto frames = Decode(output, AVMEDIA_TYPE_VIDEO);
    ASSERT_EQ(frames.pts.size(), 240u);
    // The raw stream advertises an unreliable average rate; each decoded
    // frame actually carries a duration of 20000 ticks at 1/1200000 s.
    for (size_t i = 0; i < frames.pts.size(); ++i) {
        EXPECT_NEAR(frames.pts[i], i / 60.0, 0.001);
    }
    const auto video = ReadTimeline(output, AVMEDIA_TYPE_VIDEO);
    EXPECT_TRUE(video.dts_increasing);
    EXPECT_NEAR(video.track_duration, 4.0, 0.001);
}

TEST(TranscoderTest, InsideTrackGapIsSilenceNotAnEarlierSoundtrack) {
    const auto output = test::ScratchPath("gap.mp4");
    ASSERT_EQ(RunTranscode(test::MediaPath("audio_gap.mp4"), output, H264Aac()), TranscodeResult::kSucceeded);
    const auto audio = Decode(output, AVMEDIA_TYPE_AUDIO);
    ASSERT_EQ(audio.audio_peaks.size(), audio.pts.size());
    int silent = 0, resumed = 0;
    for (size_t i = 0; i < audio.pts.size(); ++i) {
        if (audio.pts[i] > 1.1 && audio.pts[i] < 1.9 && audio.audio_peaks[i] < 0.001f) ++silent;
        if (audio.pts[i] > 2.1 && audio.pts[i] < 2.9 && audio.audio_peaks[i] > 0.05f) ++resumed;
    }
    EXPECT_GT(silent, 35);
    EXPECT_GT(resumed, 35);
    EXPECT_NEAR(ReadTimeline(output, AVMEDIA_TYPE_AUDIO).end_seconds, 5.0, 0.1);
    EXPECT_NEAR(ReadTimeline(output, AVMEDIA_TYPE_VIDEO).end_seconds, 5.0, 0.1);
}

TEST(TranscoderTest, LongSilenceCanBeCancelledWhileFilling) {
    std::atomic<bool> filling{false};
    std::atomic<int> reports{0};
    Transcoder transcoder;
    transcoder.SetInput(test::MediaPath("large_audio_gap.mkv"));
    transcoder.SetOutput(test::ScratchPath("huge_gap.mp4"), H264Aac());
    transcoder.SetProgressCallback([&](double pct) {
        if (pct > 0.01 && pct < 99.0) filling = true;
    });
    transcoder.SetCompletionCallback([&](TranscodeResult r) {
        EXPECT_EQ(r, TranscodeResult::kCancelled);
        ++reports;
    });
    ASSERT_TRUE(transcoder.Start());
    ASSERT_TRUE(test::WaitUntil([&] { return filling.load(); }, 5s));
    const auto start = std::chrono::steady_clock::now();
    transcoder.Cancel();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
    EXPECT_EQ(reports.load(), 1);
}

TEST(TranscoderTest, ProducesACompleteFile) {
    const std::string output = test::ScratchPath("basic.mp4");
    ASSERT_EQ(RunTranscode(test::MediaPath("h264_aac_25fps.mp4"), output, H264Aac()),
              TranscodeResult::kSucceeded);

    const SourceInfo info = SourceProbe::Probe(output);
    ASSERT_EQ(info.video_streams.size(), 1u);
    ASSERT_EQ(info.audio_streams.size(), 1u);
    EXPECT_EQ(info.video_streams[0].width, 640);
    EXPECT_EQ(info.video_streams[0].height, 360);
    const StreamTimeline video = ReadTimeline(output, AVMEDIA_TYPE_VIDEO);
    EXPECT_EQ(video.packets, 150);  // 6 s at 25 fps: none lost, none duplicated
    EXPECT_NEAR(video.end_seconds, 6.0, 0.1);
}

// Opus only runs at 48 kHz: 44.1 kHz input must be resampled, not rejected.
TEST(TranscoderTest, ResamplesFor48kOnlyEncoders) {
    TranscodeOptions options = H264Aac();
    options.audio.codec_name = "libopus";
    options.audio.bitrate_bps = 96000;
    const std::string output = test::ScratchPath("opus.mkv");
    ASSERT_EQ(RunTranscode(test::MediaPath("h264_aac_25fps.mp4"), output, options),
              TranscodeResult::kSucceeded);

    const SourceInfo info = SourceProbe::Probe(output);
    ASSERT_EQ(info.audio_streams.size(), 1u);
    EXPECT_EQ(info.audio_streams[0].codec_name, "opus");
    EXPECT_EQ(info.audio_streams[0].sample_rate, 48000);
    EXPECT_NEAR(ReadTimeline(output, AVMEDIA_TYPE_AUDIO).end_seconds, 6.0, 0.15);
}

// Two TS segments that both start at the same timestamps, concatenated: the
// backward jump is folded so the output plays both, one after the other.
TEST(TranscoderTest, FoldsTransportStreamDiscontinuities) {
    const std::string output = test::ScratchPath("discont.mp4");
    ASSERT_EQ(RunTranscode(test::MediaPath("ts_discont.ts"), output, H264Aac()),
              TranscodeResult::kSucceeded);

    const StreamTimeline video = ReadTimeline(output, AVMEDIA_TYPE_VIDEO);
    EXPECT_TRUE(video.dts_increasing);
    EXPECT_GE(video.packets, 145);  // 2 x 3 s at 25 fps
    EXPECT_NEAR(video.end_seconds, 6.0, 0.2);
    const StreamTimeline audio = ReadTimeline(output, AVMEDIA_TYPE_AUDIO);
    EXPECT_TRUE(audio.dts_increasing);
    EXPECT_NEAR(audio.end_seconds, 6.0, 0.25);
}

// Resolution, sample rate and channel count change half-way: the encoders
// keep their negotiated format and the converters follow the input.
TEST(TranscoderTest, AdaptsToMidStreamFormatChanges) {
    const std::string output = test::ScratchPath("format_change.mp4");
    ASSERT_EQ(RunTranscode(test::MediaPath("ts_format_change.ts"), output, H264Aac()),
              TranscodeResult::kSucceeded);

    const SourceInfo info = SourceProbe::Probe(output);
    ASSERT_EQ(info.video_streams.size(), 1u);
    ASSERT_EQ(info.audio_streams.size(), 1u);
    EXPECT_EQ(info.video_streams[0].width, 640);
    EXPECT_EQ(info.video_streams[0].height, 360);
    EXPECT_EQ(info.audio_streams[0].sample_rate, 44100);
    EXPECT_EQ(info.audio_streams[0].channels, 2);
    const StreamTimeline video = ReadTimeline(output, AVMEDIA_TYPE_VIDEO);
    EXPECT_TRUE(video.dts_increasing);
    EXPECT_GE(video.packets, 148) << "at most the frames repeated at the splice may go";
    EXPECT_NEAR(video.end_seconds, 6.0, 0.2);
    EXPECT_NEAR(ReadTimeline(output, AVMEDIA_TYPE_AUDIO).end_seconds, 6.0, 0.25);
}

TEST(TranscoderTest, CancelReportsCancelledAndFinalizesTheFile) {
    TranscodeOptions options = H264Aac();
    options.video.preset = "medium";  // Slow enough to still be running.
    const std::string output = test::ScratchPath("cancelled.mp4");
    Transcoder transcoder;
    std::atomic<int> reports{0};
    std::atomic<TranscodeResult> last{TranscodeResult::kSucceeded};
    transcoder.SetInput(test::MediaPath("long_30s.mp4"));
    transcoder.SetOutput(output, options);
    transcoder.SetCompletionCallback([&](TranscodeResult r) {
        last = r;
        ++reports;
    });
    ASSERT_TRUE(transcoder.Start());
    EXPECT_FALSE(transcoder.Start()) << "a second run must not start while one is active";
    std::this_thread::sleep_for(500ms);
    transcoder.Cancel();

    EXPECT_EQ(reports.load(), 1);
    EXPECT_EQ(last.load(), TranscodeResult::kCancelled);
    const SourceInfo info = SourceProbe::Probe(output);  // Readable: the trailer was written.
    EXPECT_EQ(info.video_streams.size(), 1u);
    const StreamTimeline video = ReadTimeline(output, AVMEDIA_TYPE_VIDEO);
    EXPECT_GT(video.packets, 0);
    EXPECT_LT(video.end_seconds, 29.0);
}

TEST(TranscoderTest, MissingInputFailsThroughTheCallback) {
    Transcoder transcoder;
    std::atomic<int> reports{0};
    std::atomic<TranscodeResult> last{TranscodeResult::kSucceeded};
    transcoder.SetInput(test::MediaPath("does_not_exist.mp4"));
    transcoder.SetOutput(test::ScratchPath("never.mp4"), H264Aac());
    transcoder.SetCompletionCallback([&](TranscodeResult r) {
        last = r;
        ++reports;
    });
    EXPECT_FALSE(transcoder.Start());
    EXPECT_EQ(reports.load(), 1);
    EXPECT_EQ(last.load(), TranscodeResult::kFailed);
}

}  // namespace
}  // namespace mvp
