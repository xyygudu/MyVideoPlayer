#ifndef MVP_NODES_DECODER_NODE_H_
#define MVP_NODES_DECODER_NODE_H_

#include <atomic>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "graph/media_buffer.h"
#include "graph/media_format.h"
#include "graph/node.h"
#include "graph/port.h"

extern "C" {
#include <libavutil/pixfmt.h>
#include <libavutil/rational.h>
}

struct AVCodecContext;
struct AVCodec;
struct AVCodecParameters;
struct AVFrame;
struct AVPacket;

namespace mvp {
namespace gpu {
class GpuDevice;
}  // namespace gpu
}  // namespace mvp

namespace mvp::graph {

class MediaGraph;  // Forward declaration to avoid circular include

/// Transform node: decodes compressed packets (AVPacket) into frames
/// (MediaFrame).
///
/// - NodeType: kTransform (1 input, 1 output)
/// - ThreadingMode: kActive (owns decode thread)
/// - Negotiate: reads codec params from input port format, infers output
///              format (VideoFormat/AudioFormat) without opening codec
/// - Prepare: creates AVCodecContext from upstream codec_id;
///            queries HW device from graph if available
/// - Flush: no codec access from the control thread; the decode thread
///          flushes the codec itself when it sees a new seek epoch
///
/// Lifecycle notes:
/// - codec_ctx_ allocated in Prepare(), freed in Stop()
/// - Worker thread pulls from input Link, sends to output port
/// - Seek catch-up: an exact seek drops the frames before its target, and
///   does not even decode those no other frame refers to; a keyframe seek
///   outputs from the keyframe the demuxer landed on. An exact seek past the
///   last video frame outputs that frame (mpv does, too)
/// - EOF handling: null packet → drain → push EOS downstream
class DecoderNode : public INode {
  public:
    /// `allow_hardware` false forces CPU decoding even when the graph has a
    /// GPU device that supports the codec (debug/compatibility switch).
    /// `offline` preserves native frame timing for the transcode encoders.
    explicit DecoderNode(bool allow_hardware = true, bool offline = false);
    ~DecoderNode() override;

    // --- INode interface ---
    void DeclareCaps() override;
    bool Negotiate() override;
    bool Prepare() override;
    bool Start() override;
    void Stop() override;
    void Flush() override;
    void OnCommand(const Command& cmd) override;

    void Process(MediaBuffer /*input*/, OutputCallback /*emit*/) override {
        // Active node: no-op (uses own thread)
    }

    std::vector<InputPort*> Inputs() override;
    std::vector<OutputPort*> Outputs() override;

    NodeType Type() const override { return NodeType::kTransform; }
    ThreadingMode Threading() const override { return ThreadingMode::kActive; }
    NodeState State() const override { return state_; }
    std::string Name() const override { return name_; }

    // --- DecoderNode-specific ---

    /// Skip decoded frames of the current seek epoch until PTS >= target.
    /// Thread-safe; call after the graph bumped the epoch (OnCommand(kSeek)).
    void SetDropUntilPts(double pts);

    /// Set graph reference for shared resource access (HW device).
    void Attach(MediaGraph* graph) override { graph_ = graph; }

    /// Diagnostics, valid after Prepare(): the opened codec and whether it
    /// decodes on the GPU.
    const std::string& CodecName() const { return codec_name_; }
    bool IsHardwareDecoding() const { return hardware_active_; }

  private:
    void DecodeLoop();
    void DrainFrames();
    void CloseCodec();

    // DrainFrames helpers.
    /// Takes `frame` and returns true while seek catch-up discards frames
    /// before the target PTS.
    bool DropForSeek(AVFramePtr& frame, double frame_pts);
    void PushFrame(const AVFrame* frame, double pts);

    // Prepare helpers (resource allocation)
    bool FindAndOpenCodec(const AVCodecParameters* codecpar);
    bool TryOpenCodec(const AVCodec* codec, const AVCodecParameters* codecpar,
                      bool use_hw);

    // Negotiation helpers (pure format reasoning)
    PixelFormat PickOutputPixelFormat(const AVCodec* codec) const;
    Rational OutputTimeBase() const {
        return offline_ ? Rational{time_base_.num, time_base_.den} : Rational{};
    }

    /// FFmpeg get_format callback: picks the graph device's hardware format
    /// when the codec offers it (building a device-refined surface pool),
    /// else falls back to the first software one.
    static AVPixelFormat GetFormat(AVCodecContext* ctx,
                                   const AVPixelFormat* pix_fmts);

    /// Corrects the output port format once real frames reveal the actual
    /// pixel format/domain (the negotiated value is a placeholder).
    void MaybeAnnounceFormat(const AVFrame* frame);

    // DecodeLoop helpers (per-packet processing)
    void MaybeFlushOnSerialChange(int serial);
    /// The drop target recorded for seek epoch `serial`, if any.
    double DropTargetFor(int serial);
    bool IsBeforeSeekTarget(const AVPacket& pkt) const;
    /// avcodec_send_packet honouring the EAGAIN contract (drain, resend).
    int SendPacket(const AVPacket* pkt);
    void ProcessPacket(MediaBuffer& buf);
    void HandleEos();

    NodeState state_{NodeState::kIdle};
    std::string name_{"DecoderNode"};
    const bool allow_hardware_;
    const bool offline_;
    // Written by Prepare() before the decode thread starts; read-only after.
    std::string codec_name_;
    bool hardware_active_{false};

    // Negotiated parameters (from input port format)
    const AVCodecParameters* negotiated_codecpar_{nullptr};
    MediaGraph* graph_{nullptr};

    // FFmpeg codec state (owned, allocated in Prepare)
    AVCodecContext* codec_ctx_{nullptr};
    MediaType media_type_{MediaType::kUnknown};
    AVRational time_base_{0, 1};
    Rational frame_rate_;
    Rational sample_aspect_ratio_;
    // Graph-owned hardware device; only read on the decode thread after
    // Prepare, and by FFmpeg through GetFormat during codec open.
    gpu::GpuDevice* gpu_device_{nullptr};
    int announced_av_format_{-1};  // Last AVPixelFormat pushed to the port
    const void* announced_frames_ctx_{nullptr};  // Decode thread only

    // Ports
    std::unique_ptr<InputPort> input_port_;
    std::unique_ptr<OutputPort> output_port_;

    // Worker thread
    std::thread decode_thread_;
    std::atomic<bool> running_{false};

    // Seek catch-up target. The control thread records it together with the
    // epoch it belongs to; the decode thread latches it when that epoch's
    // first packet arrives, so a target can never leak into another epoch.
    static constexpr double kNoDropTarget = -std::numeric_limits<double>::infinity();
    struct DropTarget {
        int epoch{-1};
        double pts{kNoDropTarget};
    };
    std::mutex drop_target_mutex_;
    DropTarget drop_target_;  // Guarded by drop_target_mutex_.
    // Decode thread only: the latched target, and the newest video frame
    // dropped on the way there in case it is the last one.
    double seek_target_{kNoDropTarget};
    std::optional<AVFramePtr> last_dropped_;
    double last_dropped_pts_{0.0};

    int last_serial_{0};     // Tracks seek epoch for flush-on-seek detection
    int current_serial_{0};  // Epoch of the packet being decoded; stamps output
};

}  // namespace mvp::graph

#endif  // MVP_NODES_DECODER_NODE_H_
