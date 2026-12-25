#include "mvp/transcoder.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

#include "graph/media_graph.h"
#include "graph/message_bus.h"
#include "mvp/source_info.h"
#include "mvp/source_probe.h"
#include "nodes/decoder_node.h"
#include "nodes/demux_node.h"
#include "nodes/encoder_node.h"
#include "nodes/mux_node.h"
#include "transcoder/transcode_output.h"

namespace mvp {
namespace {
// Transcoding has no A/V sync look-ahead, so this only needs to keep the
// encoder fed. Encoding a frame costs orders of magnitude more than decoding
// one, so a single frame would already prevent starvation; 4 leaves room for
// I-frame decode spikes. Going deeper buys nothing — libx264 already holds
// rc_lookahead (40 by default) frames of its own.
constexpr int kTranscodeFrameDepth = 4;

const char* ResultName(TranscodeResult result) {
    switch (result) {
        case TranscodeResult::kSucceeded:
            return "succeeded";
        case TranscodeResult::kCancelled:
            return "cancelled";
        default:
            return "failed";
    }
}
}  // namespace

/// Threading: the owner thread runs Start/Cancel/destruction; an event thread
/// per run drains the graph bus. Whoever claims the completion first (the
/// event thread on EOS/error, or Cancel) stops the graph and reports, so the
/// graph is stopped and the callback invoked exactly once per run.
class Transcoder::Impl {
  public:
    ~Impl();

    void SetInput(const std::string& url) { input_url_ = url; }
    void SetOutput(const std::string& path, const TranscodeOptions& options) {
        output_path_ = path;
        options_ = options;
    }

    bool Start();
    void Cancel() { Complete(TranscodeResult::kCancelled); }
    void SetProgressCallback(ProgressCallback cb) { progress_cb_ = std::move(cb); }
    void SetCompletionCallback(CompletionCallback cb) { completion_cb_ = std::move(cb); }

  private:
    bool BuildGraph();
    bool WireBranch(graph::OutputPort* demux_output, const EncodeParams& params,
                    graph::InputPort* mux_input);
    void OnProgress(double pts_seconds);
    void StartEventThread();
    void StopEventThread();
    /// Ends the run once: the first caller stops the graph and reports.
    void Complete(TranscodeResult result);
    TranscodeResult FinishOutput(TranscodeResult result);

    std::string input_url_;
    std::string output_path_;
    TranscodeOptions options_;
    SourceInfo info_;

    std::unique_ptr<TranscodeOutput> output_;  // Outlives graph file handles.
    std::unique_ptr<graph::MediaGraph> graph_;
    const graph::MuxNode* mux_{nullptr};
    std::vector<const graph::EncoderNode*> encoders_;
    std::thread event_thread_;
    double last_progress_{-1.0};  // Mux thread only while running.

    std::mutex mutex_;
    bool completed_{true};  // Guarded by mutex_; true while no run is active

    ProgressCallback progress_cb_;
    CompletionCallback completion_cb_;
};

Transcoder::Impl::~Impl() {
    {
        std::lock_guard lock(mutex_);
        completed_ = true;  // Destruction reports nothing (unless already in flight).
    }
    StopEventThread();
    if (graph_) {
        graph_->Stop();  // Before the callbacks the node threads may still call.
    }
}

bool Transcoder::Impl::Start() {
    {
        std::lock_guard lock(mutex_);
        if (!completed_) {
            SPDLOG_ERROR("Transcoder: Start() while a transcode is running, ignored");
            return false;
        }
    }
    StopEventThread();  // The previous run's thread, already done.
    graph_.reset();
    mux_ = nullptr;
    encoders_.clear();
    last_progress_ = -1.0;
    output_ = std::make_unique<TranscodeOutput>();
    {
        std::lock_guard lock(mutex_);
        completed_ = false;
    }
    if (!output_->Check(input_url_, output_path_) || !BuildGraph() || !graph_->Start()) {
        SPDLOG_ERROR("Transcoder: failed to start '{}' -> '{}'", input_url_, output_path_);
        Complete(TranscodeResult::kFailed);
        return false;
    }
    StartEventThread();
    return true;
}

void Transcoder::Impl::StartEventThread() {
    graph::MessageBus* bus = &graph_->Bus();
    // Even a run that already reached EOS must see its joinable thread
    // installed before Complete() can notify a reentrant client.
    std::lock_guard lock(mutex_);
    event_thread_ = std::thread([this, bus] {
        while (auto msg = bus->Wait()) {
            if (msg->type == graph::GraphMessageType::kError) {
                SPDLOG_ERROR("Transcoder: {} reported: {}",
                             msg->source ? msg->source->Name() : std::string("graph"), msg->detail);
                Complete(TranscodeResult::kFailed);
                return;  // *this may be gone: the callback can destroy it.
            }
            if (msg->type == graph::GraphMessageType::kEos && msg->source == mux_) {
                Complete(TranscodeResult::kSucceeded);
                return;
            }
        }
    });
}

void Transcoder::Impl::StopEventThread() {
    if (!event_thread_.joinable()) {
        return;
    }
    if (event_thread_.get_id() == std::this_thread::get_id()) {
        // From inside the completion callback: the thread returns right after
        // it without touching *this again, so it can simply be released.
        event_thread_.detach();
        return;
    }
    if (graph_) {
        graph_->Bus().Shutdown();
    }
    event_thread_.join();
}

void Transcoder::Impl::Complete(TranscodeResult result) {
    {
        std::lock_guard lock(mutex_);
        if (completed_) {
            return;
        }
        completed_ = true;
    }
    // Only the claimer gets here. Stop joins every node thread, including a
    // muxer thread that may be inside the progress callback.
    if (graph_) {
        graph_->Stop();
    }
    result = FinishOutput(result);
    output_.reset();  // Clean up before the client can start the next run.
    SPDLOG_INFO("Transcoder: '{}' -> '{}' {}", input_url_, output_path_, ResultName(result));
    // A local copy: the callback may destroy *this (and completion_cb_).
    CompletionCallback notify = completion_cb_;
    if (result == TranscodeResult::kSucceeded && progress_cb_) {
        progress_cb_(100.0);
    }
    if (notify) {
        notify(result);
    }
}

TranscodeResult Transcoder::Impl::FinishOutput(TranscodeResult result) {
    if (result == TranscodeResult::kFailed) return result;
    // Cancel may have claimed completion before the bus consumed an error.
    // All node threads have now joined, including any best-effort trailer.
    if (mux_->Failed() || std::any_of(encoders_.begin(), encoders_.end(),
                                      [](const auto* node) { return node->Failed(); })) {
        return TranscodeResult::kFailed;
    }
    const bool partial = result == TranscodeResult::kCancelled;
    if (partial && !mux_->HasPackets()) return result;
    return output_->Publish(partial) ? result : TranscodeResult::kFailed;
}

bool Transcoder::Impl::BuildGraph() {
    info_ = SourceProbe::Probe(input_url_);
    if (info_.video_streams.empty() && info_.audio_streams.empty()) {
        SPDLOG_ERROR("Transcoder: source probe found no streams for '{}'", input_url_);
        return false;
    }

    bool want_video = !options_.video.codec_name.empty() && !info_.video_streams.empty();
    bool want_audio = !options_.audio.codec_name.empty() && !info_.audio_streams.empty();
    if (!want_video && !want_audio) {
        SPDLOG_ERROR("Transcoder: no selected streams available in '{}'", input_url_);
        return false;
    }
    if (!output_->Stage()) return false;
    int video_idx = want_video ? info_.video_streams[0].index : -1;
    int audio_idx = want_audio ? info_.audio_streams[0].index : -1;

    graph_ = std::make_unique<graph::MediaGraph>();

    // Like the ffmpeg CLI: fold timestamp jumps so the muxer sees monotonic DTS.
    graph::DemuxOptions demux_options;
    demux_options.correct_ts_discontinuities = true;
    auto* demux = static_cast<graph::DemuxNode*>(graph_->AddNode(std::make_unique<graph::DemuxNode>(
        input_url_, video_idx, audio_idx, demux_options)));
    graph::MuxOptions mux_options;
    mux_options.offline = true;
    auto* mux = static_cast<graph::MuxNode*>(graph_->AddNode(
        std::make_unique<graph::MuxNode>(output_->WritePath(), want_video, want_audio, mux_options)));
    mux->SetProgressHook([this](double pts) { OnProgress(pts); });
    mux_ = mux;

    const auto outputs = demux->Outputs();
    const auto inputs = mux->Inputs();
    if (outputs.size() != inputs.size() || outputs.size() != size_t(want_audio) + size_t(want_video)) {
        SPDLOG_ERROR("Transcoder: inconsistent stream port count");
        return false;
    }
    for (size_t i = 0; i < outputs.size(); ++i) {
        const auto& params = (want_video && i == 0) ? options_.video : options_.audio;
        if (!WireBranch(outputs[i], params, inputs[i])) return false;
    }

    if (!graph_->Open()) {
        SPDLOG_ERROR("Transcoder: graph Open failed");
        return false;
    }
    if (!graph_->Negotiate()) {
        SPDLOG_ERROR("Transcoder: graph Negotiate failed");
        return false;
    }
    if (!graph_->Prepare()) {
        SPDLOG_ERROR("Transcoder: graph Prepare failed");
        return false;
    }
    return true;
}

bool Transcoder::Impl::WireBranch(graph::OutputPort* demux_output,
                                  const EncodeParams& params, graph::InputPort* mux_input) {
    auto* dec = static_cast<graph::DecoderNode*>(
        graph_->AddNode(std::make_unique<graph::DecoderNode>(/*allow_hardware=*/false, /*offline=*/true)));
    auto* enc = static_cast<graph::EncoderNode*>(
        graph_->AddNode(std::make_unique<graph::EncoderNode>(params, /*offline=*/true)));
    encoders_.push_back(enc);
    return graph_->Connect(demux_output, dec->Inputs()[0], graph::LinkCapacity::ForPackets()) &&
           graph_->Connect(dec->Outputs()[0], enc->Inputs()[0],
                           graph::LinkCapacity::ForFrames(kTranscodeFrameDepth)) &&
           graph_->Connect(enc->Outputs()[0], mux_input, graph::LinkCapacity::ForPackets());
}

void Transcoder::Impl::OnProgress(double pts_seconds) {
    if (!progress_cb_ || !(info_.duration > 0.0)) {
        return;
    }
    if (last_progress_ < 0.0) {
        last_progress_ = 0.0;
        progress_cb_(0.0);
    }
    if (!std::isfinite(pts_seconds)) return;
    const double pct = std::clamp((pts_seconds / info_.duration) * 100.0, 0.0, 99.0);
    if (pct > last_progress_) {
        last_progress_ = pct;
        progress_cb_(pct);
    }
}

// --- Transcoder public interface (delegates to Impl) ---

Transcoder::Transcoder() : impl_(std::make_unique<Impl>()) {}
Transcoder::~Transcoder() = default;

void Transcoder::SetInput(const std::string& url) { impl_->SetInput(url); }
void Transcoder::SetOutput(const std::string& path, const TranscodeOptions& options) {
    impl_->SetOutput(path, options);
}
bool Transcoder::Start() { return impl_->Start(); }
void Transcoder::Cancel() { impl_->Cancel(); }
void Transcoder::SetProgressCallback(ProgressCallback cb) {
    impl_->SetProgressCallback(std::move(cb));
}
void Transcoder::SetCompletionCallback(CompletionCallback cb) {
    impl_->SetCompletionCallback(std::move(cb));
}

}  // namespace mvp
