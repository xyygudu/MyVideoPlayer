#include "nodes/mux_node.h"

#include <algorithm>
#include <utility>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avstring.h>
#include <libavutil/common.h>
#include <libavutil/dict.h>
#include <libavutil/mathematics.h>
}
#include <spdlog/spdlog.h>

#include "base/ffmpeg_utils.h"
#include "mvp/container_probe.h"

namespace mvp::graph {
namespace {

// Compare before rescaling to the container clock. The buffer's seconds
// field is presentation time and can go backwards with B frames.
bool Earlier(const MediaBuffer& a, const MediaBuffer& b) {
    if (!a.IsPacket() || !b.IsPacket()) return false;
    const auto& left = a.AsPacket();
    const auto& right = b.AsPacket();
    const int64_t left_ts = left->dts != AV_NOPTS_VALUE ? left->dts : left->pts;
    const int64_t right_ts = right->dts != AV_NOPTS_VALUE ? right->dts : right->pts;
    if (left_ts == AV_NOPTS_VALUE || right_ts == AV_NOPTS_VALUE) return false;
    const auto left_tb = a.timestamp().time_base;
    const auto right_tb = b.timestamp().time_base;
    return av_compare_ts(left_ts, {left_tb.num, left_tb.den}, right_ts,
                         {right_tb.num, right_tb.den}) < 0;
}

}  // namespace

MuxNode::MuxNode(std::string output_path, bool has_video, bool has_audio, MuxOptions options)
    : output_path_(std::move(output_path)), options_(options) {
    if (has_video) {
        StreamSlot slot;
        slot.port = std::make_unique<InputPort>(this);
        slot.media_type = MediaType::kVideo;
        slot.primary = true;
        slots_.push_back(std::move(slot));
    }
    if (has_audio) {
        StreamSlot slot;
        slot.port = std::make_unique<InputPort>(this);
        slot.media_type = MediaType::kAudio;
        slot.primary = !has_video;  // audio is primary only when there is no video
        slots_.push_back(std::move(slot));
    }
}

void MuxNode::ResolveOutputRequirements() {
    const AVOutputFormat* fmt =
        av_guess_format(nullptr, output_path_.c_str(), nullptr);
    if (!fmt) {
        SPDLOG_WARN("MuxNode: cannot guess output format for '{}'",
                    output_path_);
        needs_global_header_ = false;
        return;
    }
    needs_global_header_ = (fmt->flags & AVFMT_GLOBALHEADER) != 0;
    SPDLOG_INFO("MuxNode: output format '{}' needs_global_header={}", fmt->name,
                needs_global_header_);
}

void MuxNode::DeclareCaps() {
    ResolveOutputRequirements();
    mvp::ContainerCodecCaps codec_caps = mvp::ContainerProbe::Query(output_path_);
    const HeaderPlacement placement =
        needs_global_header_ ? HeaderPlacement::kGlobal : HeaderPlacement::kInBand;
    for (auto& slot : slots_) {
        const std::vector<std::string>& names = (slot.media_type == MediaType::kVideo)
                                                     ? codec_caps.video_codecs
                                                     : codec_caps.audio_codecs;
        std::vector<int> codec_ids;
        for (const std::string& name : names) {
            const AVCodec* codec = avcodec_find_encoder_by_name(name.c_str());
            if (codec) codec_ids.push_back(codec->id);
        }
        SPDLOG_DEBUG("MuxNode: container declares {} supported codec(s) for {} port",
                     codec_ids.size(),
                     slot.media_type == MediaType::kVideo ? "video" : "audio");
        slot.port->SetCaps(FormatCaps::Packets(slot.media_type, std::move(codec_ids), placement));
    }
}

MuxNode::~MuxNode() {
    Stop();
}

bool MuxNode::HasPackets() const {
    return std::any_of(slots_.begin(), slots_.end(),
                       [](const StreamSlot& slot) { return slot.packets != 0; });
}

bool MuxNode::Negotiate() {
    for (auto& slot : slots_) {
        if (!slot.port->IsConnected()) {
            SPDLOG_ERROR("MuxNode: input port not connected");
            return false;
        }
        const MediaFormat& fmt = slot.port->Format();
        if (!fmt.IsEncoded() || fmt.media_type() != slot.media_type) {
            SPDLOG_ERROR("MuxNode: {} input is not an encoded {} stream", slot.Name(), slot.Name());
            return false;
        }
    }
    return true;
}

bool MuxNode::Prepare() {
    if (state_ == NodeState::kPrepared || state_ == NodeState::kRunning) {
        return true;  // Already prepared
    }
    if (state_ != NodeState::kConfigured && state_ != NodeState::kIdle) {
        SPDLOG_ERROR("MuxNode: Prepare called in invalid state {}",
                     static_cast<int>(state_));
        return false;
    }

    error_.clear();
    ready_ = std::make_shared<LinkReadySignal>();
    for (auto& slot : slots_) {
        slot.packets = 0;
        slot.eos = false;
        if (!slot.port->BindReadySignal(ready_)) {
            RecordFailure(std::string("no input link for ") + slot.Name());
            state_ = NodeState::kError;
            return false;
        }
    }
    if (!OpenOutput()) {
        error_ = "preparing output failed";  // OpenOutput logged the specific stage.
        CloseOutput();
        state_ = NodeState::kError;
        return false;
    }

    state_ = NodeState::kPrepared;
    return true;
}

bool MuxNode::OpenOutput() {
    int ret = avformat_alloc_output_context2(&format_ctx_, nullptr, nullptr,
                                             output_path_.c_str());
    if (ret < 0 || !format_ctx_) {
        SPDLOG_ERROR("MuxNode: failed to infer output format for '{}'", output_path_);
        return false;
    }
    // Keep FFmpeg's finite 10 s interleave window even when a track is
    // silent. Zero would buffer indefinitely until every stream had data.
    format_ctx_->max_interleave_delta = 10 * AV_TIME_BASE;
    if (!CreateStreams()) {
        return false;
    }
    if (!(format_ctx_->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&format_ctx_->pb, output_path_.c_str(), AVIO_FLAG_WRITE) < 0) {
            SPDLOG_ERROR("MuxNode: failed to open output file '{}'", output_path_);
            return false;
        }
    }
    return WriteHeader();
}

bool MuxNode::WriteHeader() {
    AVDictionary* format_options = nullptr;
    if (options_.crash_safe) {
        format_ctx_->flags |= AVFMT_FLAG_FLUSH_PACKETS;  // Nothing lingers in this process's buffers
    }
    if (options_.crash_safe && av_match_name(format_ctx_->oformat->name, "mp4,mov")) {
        // One fragment per GOP, so a crash costs at most the last one. The
        // trailer rewrites the file as a regular MP4 (OBS's "hybrid MP4").
        av_dict_set(&format_options, "movflags", "+hybrid_fragmented+frag_keyframe", 0);
    }
    const int wh_ret = avformat_write_header(format_ctx_, &format_options);
    av_dict_free(&format_options);
    if (wh_ret < 0) {
        char errbuf[AV_ERROR_MAX_STRING_SIZE] = {0};
        av_strerror(wh_ret, errbuf, sizeof(errbuf));
        SPDLOG_ERROR("MuxNode: avformat_write_header failed for '{}' (err {}: {})",
                     output_path_, wh_ret, errbuf);
        for (auto& slot : slots_) {
            if (slot.av_stream) {
                auto* cp = slot.av_stream->codecpar;
                SPDLOG_ERROR("  stream[{}] codec_id={} type={} extradata_size={} "
                             "w={} h={} sr={} ch={}",
                             slot.av_stream->index,
                             static_cast<int>(cp->codec_id),
                             static_cast<int>(cp->codec_type),
                             cp->extradata_size, cp->width, cp->height,
                             cp->sample_rate, cp->ch_layout.nb_channels);
            }
        }
        return false;
    }
    return true;
}

bool MuxNode::CreateStreams() {
    for (auto& slot : slots_) {
        AVStream* stream = avformat_new_stream(format_ctx_, nullptr);
        if (!stream) {
            SPDLOG_ERROR("MuxNode: avformat_new_stream failed");
            return false;
        }
        const MediaFormat& fmt = slot.port->Format();
        if (!fmt.IsEncoded() || !fmt.AsEncoded().codec_params) {
            SPDLOG_ERROR("MuxNode: upstream port has no encoded format/params");
            return false;
        }
        const int ret =
            avcodec_parameters_copy(stream->codecpar, fmt.AsEncoded().codec_params.get());
        if (ret < 0) {
            SPDLOG_ERROR("MuxNode: copying {} parameters failed: {}", slot.Name(),
                         AvErrorString(ret));
            return false;
        }
        const auto sar = stream->codecpar->sample_aspect_ratio;
        if (slot.media_type == MediaType::kVideo && sar.num > 0 && sar.den > 0) {
            stream->sample_aspect_ratio = sar;
        }
        stream->time_base = {fmt.time_base().num, fmt.time_base().den};
        slot.av_stream = stream;
    }
    return true;
}

bool MuxNode::Start() {
    if (state_ != NodeState::kPrepared) {
        SPDLOG_ERROR("MuxNode: Start called in invalid state {}",
                     static_cast<int>(state_));
        return false;
    }

    mux_thread_ = std::thread(&MuxNode::MuxLoop, this);
    state_ = NodeState::kRunning;
    return true;
}

void MuxNode::Stop() {
    if (state_ != NodeState::kRunning && state_ != NodeState::kPaused &&
        state_ != NodeState::kPrepared) {
        return;
    }

    ready_->Abort();  // Also wake a standalone node stopped without a graph-wide abort.
    if (mux_thread_.joinable()) {
        mux_thread_.join();
    }
    ready_.reset();
    CloseOutput();  // A prepared but never started node still owns the file.
    state_ = NodeState::kIdle;
}

void MuxNode::Flush() {
    // Transcoder v1 has no seek support; nothing to flush.
}

std::vector<InputPort*> MuxNode::Inputs() {
    std::vector<InputPort*> result;
    result.reserve(slots_.size());
    for (auto& slot : slots_) {
        result.push_back(slot.port.get());
    }
    return result;
}

void MuxNode::WaitForInput(uint64_t generation) {
    ready_->Wait(generation);
}

int MuxNode::WriteFrame(AVPacket* packet) {
    return av_interleaved_write_frame(format_ctx_, packet);
}

int MuxNode::WriteTrailer() {
    return av_write_trailer(format_ctx_);
}

int MuxNode::CloseFile() {
    return avio_closep(&format_ctx_->pb);
}

void MuxNode::RecordFailure(std::string error) {
    SPDLOG_ERROR("MuxNode: {} ('{}')", error, output_path_);
    if (error_.empty()) error_ = std::move(error);
}

void MuxNode::CloseOutput() {
    if (!format_ctx_) return;
    if (format_ctx_->pb && !(format_ctx_->oformat->flags & AVFMT_NOFILE)) {
        const int buffered_error = format_ctx_->pb->error;
        const int ret = CloseFile();
        if (ret < 0 || (options_.offline && buffered_error < 0)) {
            RecordFailure("closing output failed: " + AvErrorString(ret < 0 ? ret : buffered_error));
        }
    }
    avformat_free_context(format_ctx_);
    format_ctx_ = nullptr;
    for (auto& slot : slots_) slot.av_stream = nullptr;
}

bool MuxNode::AllSlotsAtEos() const {
    for (const auto& slot : slots_) {
        if (!slot.eos) {
            return false;
        }
    }
    return true;
}

void MuxNode::FillPendingSlots(PendingSlots& pending) {
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (pending[i] || slots_[i].eos) {
            continue;
        }
        auto opt = slots_[i].port->TryPull();
        if (!opt) continue;  // Temporarily empty, never an implicit EOS.
        if (HasFlag(opt->flags(), BufferFlags::kEos)) {
            slots_[i].eos = true;
            continue;
        }
        pending[i] = std::move(opt);
    }
}

int MuxNode::PickNextSlot(const PendingSlots& pending, size_t first) const {
    int best = -1;
    // Rotating the start index breaks ties and gives undated streams a turn.
    for (size_t offset = 0; offset < pending.size(); ++offset) {
        const size_t i = (first + offset) % pending.size();
        if (pending[i] && (best < 0 || Earlier(*pending[i], *pending[best]))) {
            best = static_cast<int>(i);
        }
    }
    return best;
}

void MuxNode::StreamSlot::UpdateMovDuration(AVPacket& packet, bool last) {
    if (packet.pts == AV_NOPTS_VALUE || packet.dts == AV_NOPTS_VALUE) return;
    if (!packets) {
        decode_delay = av_sat_sub64(packet.pts, packet.dts);
        presentation_end = AV_NOPTS_VALUE;
    }
    presentation_end = std::max(presentation_end, av_sat_add64(packet.pts, packet.duration));
    if (!last || !decode_delay) return;

    // MOV builds stts from DTS differences plus the final sample duration.
    // With VFR, the reorder delay at the tail need not match the initial
    // delay. Close the decode timeline at the intended presentation length.
    const int64_t end = av_sat_sub64(presentation_end, decode_delay);
    const int64_t duration = av_sat_sub64(end, packet.dts);
    if (duration > 0) packet.duration = duration;
}

bool MuxNode::WriteSlotPacket(StreamSlot& slot, MediaBuffer& buf) {
    if (!buf.IsPacket() || !slot.av_stream) {
        if (options_.offline) {
            RecordFailure(std::string("invalid mux input for ") + slot.Name());
            return false;
        }
        return true;
    }
    AVPacketPtr& pkt = buf.AsPacket();
    pkt->stream_index = slot.av_stream->index;
    const bool has_media = pkt->data && pkt->size > 0;  // WriteFrame takes ownership.

    Timestamp ts = buf.timestamp();
    AVRational src_tb{ts.time_base.num, ts.time_base.den};
    av_packet_rescale_ts(pkt.get(), src_tb, slot.av_stream->time_base);
    if (options_.offline && slot.media_type == MediaType::kVideo &&
        av_match_name(format_ctx_->oformat->name, "mp4,mov")) {
        slot.UpdateMovDuration(*pkt.get(), HasFlag(buf.flags(), BufferFlags::kLastPacket));
    }

    const int ret = WriteFrame(pkt.get());
    const int io_error = format_ctx_->pb ? format_ctx_->pb->error : 0;
    if (ret < 0 || (options_.offline && io_error < 0)) {
        const auto reason = AvErrorString(ret < 0 ? ret : io_error);
        if (options_.offline || io_error < 0) {
            RecordFailure(std::string("av_interleaved_write_frame failed for ") + slot.Name() +
                          ": " + reason);
            return false;
        }
        SPDLOG_ERROR("MuxNode: rejected {} packet dropped: {}", slot.Name(), reason);
        return true;
    }

    if (!has_media) return true;
    ++slot.packets;
    if (slot.primary && progress_hook_) {
        progress_hook_(ts.pts);
    }
    return true;
}

void MuxNode::DrainPending(PendingSlots& pending) {
    for (int i = PickNextSlot(pending, 0); i >= 0; i = PickNextSlot(pending, 0)) {
        WriteSlotPacket(slots_[i], *pending[i]);
        pending[i].reset();
    }
}

void MuxNode::FinishOutput(MuxOutcome outcome, PendingSlots& pending) {
    if (outcome == MuxOutcome::kAborted) {
        DrainPending(pending);  // Only the packets already pulled; don't drain the links.
    } else if (outcome == MuxOutcome::kEos && options_.offline) {
        for (const auto& slot : slots_) {
            if (!slot.packets) {
                RecordFailure(std::string("no media packets for ") + slot.Name() + " stream");
            }
        }
    }
    if (outcome != MuxOutcome::kFailed) {
        const int ret = WriteTrailer();
        if (ret < 0) RecordFailure("av_write_trailer failed: " + AvErrorString(ret));
    }
    CloseOutput();
    if (outcome == MuxOutcome::kAborted || !graph_) return;
    const auto type = Failed() ? GraphMessageType::kError : GraphMessageType::kEos;
    graph_->Bus().Post({type, this, graph_->SeekEpoch(), error_});
}

MuxNode::MuxOutcome MuxNode::RunInterleave(PendingSlots& pending) {
    size_t first = 0;
    for (;;) {
        const auto before = ready_->Snapshot();
        if (before.aborted) return MuxOutcome::kAborted;
        FillPendingSlots(pending);
        if (ready_->Snapshot().aborted) return MuxOutcome::kAborted;
        if (AllSlotsAtEos()) {
            return MuxOutcome::kEos;  // A slot with a pending packet is never at EOS.
        }
        const int best = PickNextSlot(pending, first);
        if (best < 0) {
            WaitForInput(before.generation);
            continue;
        }
        if (!WriteSlotPacket(slots_[best], *pending[best])) {
            return MuxOutcome::kFailed;
        }
        pending[best].reset();
        first = (best + 1) % slots_.size();
    }
}

void MuxNode::MuxLoop() {
    PendingSlots pending(slots_.size());
    const MuxOutcome outcome = RunInterleave(pending);
    FinishOutput(outcome, pending);
}

}  // namespace mvp::graph
