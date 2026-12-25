#ifndef MVP_NODES_MUX_NODE_H_
#define MVP_NODES_MUX_NODE_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "graph/media_buffer.h"
#include "graph/media_graph.h"
#include "graph/node.h"
#include "graph/port.h"

struct AVFormatContext;
struct AVPacket;
struct AVStream;

namespace mvp::graph {

/// How MuxNode writes its file.
struct MuxOptions {
    /// Keep the file playable if the process dies or the disk fills up, for
    /// recordings that cannot be repeated. MP4/MOV are written as fragments
    /// and turned into a regular file at the end; Matroska already survives.
    bool crash_safe{false};

    /// Transcoding requires every selected stream to produce media at EOS
    /// and treats even a muxer rejection with healthy IO as a hard error.
    bool offline{false};
};

/// Sink node: multiplexes encoded packets into a file (kSink, kActive).
/// One writer scans the available inputs in decode time order, retaining at
/// most one packet per stream. It sleeps only when no input is ready.
/// Container and global-header requirements come from the output extension.
///
/// - All inputs at EOS: write trailer and close before posting kEos. Any
///   failure, including an empty offline track, posts kError instead.
/// - Fatal write error: close and post kError. Recordings may still drop
///   individual rejected packets when the output remains writable.
/// - Link abort or Stop: finish pending packets and the trailer without a
///   bus verdict. The owner checks Failed() after Stop before publishing.
class MuxNode : public INode {
  public:
    explicit MuxNode(std::string output_path, bool has_video, bool has_audio, MuxOptions options = {});
    ~MuxNode() override;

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
    std::vector<OutputPort*> Outputs() override { return {}; }

    NodeType Type() const override { return NodeType::kSink; }
    ThreadingMode Threading() const override { return ThreadingMode::kActive; }
    NodeState State() const override { return state_; }
    std::string Name() const override { return "MuxNode"; }

    /// Set graph reference for EOS/error reporting.
    void Attach(MediaGraph* graph) override { graph_ = graph; }

    /// Invoked after each successful write of the primary stream's packet
    /// (video if present, else audio) with that packet's PTS in seconds.
    void SetProgressHook(std::function<void(double)> hook) {
        progress_hook_ = std::move(hook);
    }

    /// Read only after Stop has joined the writer. HasPackets means at least
    /// one stream wrote media, not that the file was successfully finalized.
    bool HasPackets() const;
    bool Failed() const { return !error_.empty(); }

  protected:
    // The only blocking input operation; the caller has scanned all links.
    virtual void WaitForInput(uint64_t generation);

    // FFmpeg ownership boundaries. Tests can reject an otherwise valid
    // packet or force a failure after the real trailer/close operation.
    virtual int WriteFrame(AVPacket* packet);
    virtual int WriteTrailer();
    virtual int CloseFile();

  private:
    struct StreamSlot {
        std::unique_ptr<InputPort> port;
        AVStream* av_stream{nullptr};
        MediaType media_type{};
        bool eos{false};
        bool primary{false};  // video if present, else audio
        uint64_t packets{0};
        int64_t decode_delay{0};
        int64_t presentation_end{AV_NOPTS_VALUE};

        const char* Name() const { return media_type == MediaType::kVideo ? "video" : "audio"; }
        void UpdateMovDuration(AVPacket& packet, bool last);
    };
    using PendingSlots = std::vector<std::optional<MediaBuffer>>;
    enum class MuxOutcome { kEos, kAborted, kFailed };

    void MuxLoop();
    void CloseOutput();
    void RecordFailure(std::string error);

    // Prepare helpers
    bool OpenOutput();
    bool CreateStreams();
    bool WriteHeader();

    // Container probe (av_guess_format, no allocation).
    void ResolveOutputRequirements();
    // MuxLoop helpers
    MuxOutcome RunInterleave(PendingSlots& pending);
    void FillPendingSlots(PendingSlots& pending);
    int PickNextSlot(const PendingSlots& pending, size_t first) const;
    /// False on a fatal write error, also recorded for the abort path.
    bool WriteSlotPacket(StreamSlot& slot, MediaBuffer& buf);
    void DrainPending(PendingSlots& pending);
    void FinishOutput(MuxOutcome outcome, PendingSlots& pending);
    bool AllSlotsAtEos() const;

    NodeState state_{NodeState::kIdle};
    std::string output_path_;
    const MuxOptions options_;
    bool needs_global_header_{false};

    AVFormatContext* format_ctx_{nullptr};
    std::vector<StreamSlot> slots_;
    std::string error_;  // First failure, retained across Stop.

    MediaGraph* graph_{nullptr};
    std::function<void(double)> progress_hook_;

    std::thread mux_thread_;
    std::shared_ptr<LinkReadySignal> ready_;
};

}  // namespace mvp::graph

#endif  // MVP_NODES_MUX_NODE_H_
