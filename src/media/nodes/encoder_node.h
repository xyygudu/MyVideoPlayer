#ifndef MVP_NODES_ENCODER_NODE_H_
#define MVP_NODES_ENCODER_NODE_H_

#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "base/media_frame.h"
#include "graph/media_buffer.h"
#include "graph/media_format.h"
#include "graph/node.h"
#include "graph/port.h"
#include "mvp/transcode_options.h"
#include "nodes/transcode_timing.h"

extern "C" {
#include <libavutil/pixfmt.h>
#include <libavutil/rational.h>
}

struct AVCodec;
struct AVCodecContext;
struct SwsContext;

namespace mvp {
class AudioTimeline;
}  // namespace mvp

namespace mvp::gpu {
class VideoConverter;
}  // namespace mvp::gpu

namespace mvp::graph {

class MediaGraph;

/// Transform node: encodes decoded frames into compressed packets, mirroring
/// DecoderNode in reverse (kTransform, kActive).
/// - DeclareCaps: resolve encoder, declare its codec_id on the output port
///   caps so ValidateCaps() can catch a codec/container mismatch before any
///   resource is allocated (see MuxNode's caps on the other end of the link).
/// - Negotiate: pick encoder-supported parameters (pixel/sample format,
///   sample rate, channel layout) closest to the source and publish a
///   preliminary EncodedFormat (real extradata only known after open).
/// - Prepare: avcodec_open2, then republish format with real codec params.
/// - Conversion: video is scaled/converted to the encoder's size and pixel
///   format, audio resampled to its format; both adapt to mid-stream changes.
/// - BGRA frames in GPU memory (screen capture) are converted there. An
///   encoder on the same GPU takes them directly; for any other, the NV12
///   result is read back, which is less than half the size of the source.
/// - EOF: flush resampler + FIFO, null frame -> drain -> push EOS.
/// - Errors: an encoder failure is posted to the graph bus as kError and
///   stops the node, so a broken output is never reported as complete.
class EncoderNode : public INode {
  public:
    /// Offline transcodes preserve source timing and fail on conversion loss.
    explicit EncoderNode(mvp::EncodeParams params, bool offline = false);
    ~EncoderNode() override;

    // --- INode interface ---
    void DeclareCaps() override;
    bool Negotiate() override;
    bool Prepare() override;
    bool Start() override;
    void Stop() override;
    void Flush() override;

    void Process(MediaBuffer /*input*/, OutputCallback /*emit*/) override {
        // Active node: no-op (uses own thread)
    }

    std::vector<InputPort*> Inputs() override;
    std::vector<OutputPort*> Outputs() override;

    NodeType Type() const override { return NodeType::kTransform; }
    ThreadingMode Threading() const override { return ThreadingMode::kActive; }
    NodeState State() const override { return state_; }
    std::string Name() const override { return name_; }

    /// Set graph reference for error reporting.
    void Attach(MediaGraph* graph) override { graph_ = graph; }

    /// Read only after Stop() has joined the worker, including on cancellation.
    bool Failed() const { return failed_; }

  private:
    void EncodeLoop();
    /// False when encoding must stop (fatal error posted, or graph stopping).
    bool DrainPackets();
    void CloseCodec();
    /// Logs, posts kError to the graph bus and stops the encode loop.
    void Fail(const std::string& detail);

    // Prepare helpers
    bool FindEncoder();
    bool OpenCodec();
    bool OpenForGpuFrames(const VideoFormat& fmt);
    /// Opens the encoder; `pix_fmt` is what it is fed (ignored for audio).
    bool OpenContext(AVPixelFormat pix_fmt);
    void ConfigureVideoContext(const VideoFormat& fmt, AVPixelFormat pix_fmt);
    void ConfigureAudioContext(const AudioFormat& fmt);
    void ApplyRateControl(struct AVDictionary** opts);
    void ApplyConstantQuality(struct AVDictionary** opts);
    bool PublishNegotiatedOutputFormat();

    // EncodeLoop helpers
    void ProcessFrame(MediaBuffer& buf);
    void ProcessOfflineVideo(MediaFrame& mf);
    void DropVideoFrame(int64_t pts);
    bool EncodeVideoFrame(MediaFrame& mf, int64_t pts_ticks, int64_t duration = 0);
    void HandleEos();
    MediaFrame ConvertVideoFrame(const MediaFrame& src);
    /// A BGRA frame in GPU memory as the encoder takes it; invalid on failure.
    MediaFrame ConvertGpuFrame(const MediaFrame& src);
    /// False when encoding must stop (see DrainPackets).
    bool SendFrameAndDrain(AVFrame* frame);

    void ProcessAudioFrame(MediaFrame& mf, int64_t pts_ticks);

    NodeState state_{NodeState::kIdle};
    std::string name_{"EncoderNode"};
    MediaGraph* graph_{nullptr};

    mvp::EncodeParams params_;
    const bool offline_;
    bool global_header_{false};
    const AVCodec* codec_{nullptr};
    MediaType media_type_{MediaType::kUnknown};
    AVRational time_base_{1, 1000};
    int sample_rate_{0};  // Encoder sample rate chosen in Negotiate (audio)

    AVCodecContext* codec_ctx_{nullptr};
    SwsContext* sws_ctx_{nullptr};  // video scale/convert, cached per source format
    // Source sws_ctx_ was built for: a change rebuilds it with default colorimetry.
    struct SwsSource {
        int width{0};
        int height{0};
        int format{-1};
    } sws_source_;
    bool rgb_to_yuv_{false};  // RGB input, YUV encoder: converted and tagged as BT.709
    std::unique_ptr<gpu::VideoConverter> gpu_converter_;  // Input is BGRA in GPU memory
    bool encodes_gpu_frames_{false};                      // Without reading them back
    std::unique_ptr<AudioTimeline> audio_;  // Resampler, timing and encoder frame-size FIFO
    // Encode thread only: last pts handed to the video encoder, which needs
    // them strictly increasing; AV_NOPTS_VALUE before the first frame.
    int64_t last_video_pts_{AV_NOPTS_VALUE};
    int64_t dropped_video_frames_{0};
    std::optional<VideoTimeline> video_timeline_;  // Offline only, fixed during negotiation
    std::optional<MediaFrame> pending_video_;      // One frame of duration lookahead
    std::map<int64_t, int64_t> video_durations_;   // In-flight frames, keyed by display PTS
    MediaFramePool video_scratch_pool_;
    bool logged_rescale_{false};
    int current_serial_{0};  // Epoch of the frame being encoded; stamps output
    bool failed_{false};     // Encode thread only: a fatal error was posted

    std::unique_ptr<InputPort> input_port_;
    std::unique_ptr<OutputPort> output_port_;

    std::thread encode_thread_;
    std::atomic<bool> running_{false};
};

}  // namespace mvp::graph

#endif  // MVP_NODES_ENCODER_NODE_H_
