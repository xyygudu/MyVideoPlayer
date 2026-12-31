#include "nodes/encoder_node.h"

#include <cmath>
#include <limits>
#include <utility>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/pixdesc.h>
#include <libavutil/samplefmt.h>
#include <libswscale/swscale.h>
}
#include <spdlog/spdlog.h>

#include "audio/audio_timeline.h"
#include "base/ffmpeg_utils.h"
#include "gpu/gpu_device.h"
#include "gpu/pixel_format_map.h"
#include "graph/media_graph.h"

namespace mvp::graph {

namespace {

// The encoder's list of supported values for `config`; null = anything goes.
template <typename T>
const T* SupportedConfigs(const AVCodec* codec, AVCodecConfig config) {
    const void* configs = nullptr;
    if (avcodec_get_supported_config(nullptr, codec, config, 0, &configs, nullptr) < 0) {
        return nullptr;
    }
    return static_cast<const T*>(configs);
}

AVPixelFormat ChoosePixelFormat(const AVCodec* codec) {
    const auto* fmts = SupportedConfigs<AVPixelFormat>(codec, AV_CODEC_CONFIG_PIX_FORMAT);
    return (fmts && fmts[0] != AV_PIX_FMT_NONE) ? fmts[0] : AV_PIX_FMT_YUV420P;
}

bool TakesPixelFormat(const AVCodec* codec, AVPixelFormat wanted) {
    const auto* fmts = SupportedConfigs<AVPixelFormat>(codec, AV_CODEC_CONFIG_PIX_FORMAT);
    for (const AVPixelFormat* f = fmts; f && *f != AV_PIX_FMT_NONE; ++f) {
        if (*f == wanted) return true;
    }
    return false;
}

bool IsRgbPixelFormat(int av_pix_fmt) {
    const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(av_pix_fmt));
    return desc && (desc->flags & AV_PIX_FMT_FLAG_RGB);
}

// RGB sources (screen capture) become limited-range BT.709 YUV, tagged as
// such, which is what OBS records by default. swscale would otherwise use
// BT.601, and untagged streams leave players guessing.
void TagAsBt709(AVCodecContext* ctx) {
    ctx->colorspace = AVCOL_SPC_BT709;
    ctx->color_primaries = AVCOL_PRI_BT709;
    ctx->color_trc = AVCOL_TRC_BT709;
    ctx->color_range = AVCOL_RANGE_MPEG;
}

bool ConvertRgbAsBt709(SwsContext* sws) {
    const int* bt709 = sws_getCoefficients(SWS_CS_ITU709);
    return sws_setColorspaceDetails(sws, bt709, 1, bt709, 0, 0, 1 << 16, 1 << 16) >= 0;
}

bool EndsWith(const std::string& text, const char* suffix) {
    const std::string tail(suffix);
    return text.size() >= tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0;
}

AVSampleFormat ChooseSampleFormat(const AVCodec* codec) {
    const auto* fmts = SupportedConfigs<AVSampleFormat>(codec, AV_CODEC_CONFIG_SAMPLE_FORMAT);
    return (fmts && fmts[0] != AV_SAMPLE_FMT_NONE) ? fmts[0] : AV_SAMPLE_FMT_FLTP;
}

// The source rate when the encoder takes it; otherwise the nearest higher
// supported rate (no band-limiting), else the highest one. Opus, for one,
// only accepts 48 kHz-family rates, so 44.1 kHz input becomes 48 kHz.
int ChooseSampleRate(const AVCodec* codec, int source_rate) {
    const int wanted = source_rate > 0 ? source_rate : 48000;
    const int* rates = SupportedConfigs<int>(codec, AV_CODEC_CONFIG_SAMPLE_RATE);
    if (!rates) {
        return wanted;
    }
    int above = 0;
    int below = 0;
    for (const int* r = rates; *r != 0; ++r) {
        if (*r == wanted) {
            return wanted;
        }
        if (*r > wanted && (above == 0 || *r < above)) {
            above = *r;
        }
        if (*r < wanted && *r > below) {
            below = *r;
        }
    }
    return above ? above : (below ? below : wanted);
}

// The default layout for the source channel count when supported; otherwise
// the supported layout with the most channels not above it, else the first.
void ChooseChannelLayout(const AVCodec* codec, int channels, AVChannelLayout* out) {
    AVChannelLayout wanted{};
    av_channel_layout_default(&wanted, channels > 0 ? channels : 2);
    const auto* layouts =
        SupportedConfigs<AVChannelLayout>(codec, AV_CODEC_CONFIG_CHANNEL_LAYOUT);
    const AVChannelLayout* pick = nullptr;
    for (const AVChannelLayout* l = layouts; l && l->nb_channels != 0; ++l) {
        if (av_channel_layout_compare(l, &wanted) == 0) {
            pick = l;
            break;
        }
        if (l->nb_channels <= wanted.nb_channels && (!pick || l->nb_channels > pick->nb_channels)) {
            pick = l;
        }
    }
    if (layouts && !pick) {
        pick = &layouts[0];
    }
    av_channel_layout_copy(out, pick ? pick : &wanted);
    av_channel_layout_uninit(&wanted);
}

}  // namespace

EncoderNode::EncoderNode(mvp::EncodeParams params, bool offline)
    : params_(std::move(params)), offline_(offline) {
    input_port_ = std::make_unique<InputPort>(this);
    output_port_ = std::make_unique<OutputPort>(this);
}

EncoderNode::~EncoderNode() {
    Stop();
    CloseCodec();
}

bool EncoderNode::Negotiate() {
    if (!input_port_->IsConnected()) {
        SPDLOG_ERROR("EncoderNode: input port not connected");
        return false;
    }
    const MediaFormat& fmt = input_port_->Format();
    if (!fmt.IsVideo() && !fmt.IsAudio()) {
        SPDLOG_ERROR("EncoderNode: input format is neither video nor audio");
        return false;
    }
    if (!FindEncoder()) {
        return false;
    }
    const MediaType expected =
        (codec_->type == AVMEDIA_TYPE_AUDIO) ? MediaType::kAudio : MediaType::kVideo;
    if (fmt.media_type() != expected) {
        SPDLOG_ERROR("{}: input media type {} does not match encoder", name_,
                     static_cast<int>(fmt.media_type()));
        return false;
    }
    media_type_ = expected;

    Rational frame_rate;
    if (media_type_ == MediaType::kVideo) {
        const Rational fr = fmt.AsVideo().frame_rate;
        if (offline_) {
            const Rational tb = fmt.time_base();
            video_timeline_.emplace(AVRational{tb.num, tb.den}, AVRational{fr.num, fr.den});
            time_base_ = video_timeline_->TimeBase();
            const auto rate = video_timeline_->FrameRate();
            frame_rate = {rate.num, rate.den};
        } else {
            time_base_ = (fr.num > 0) ? AVRational{fr.den, fr.num} : AVRational{1, 25};
        }
    } else {
        // Audio pts count samples, so the time base follows the encoder rate.
        const int source_rate = fmt.AsAudio().sample_rate;
        sample_rate_ = ChooseSampleRate(codec_, source_rate);
        if (sample_rate_ != source_rate) {
            SPDLOG_INFO("{}: resampling audio {} Hz -> {} Hz (encoder constraint)", name_,
                        source_rate, sample_rate_);
        }
        time_base_ = AVRational{1, sample_rate_};
    }

    // Container decides where parameter sets go; read the downstream muxer's
    // requirement now so Prepare() can apply it before avcodec_open2.
    if (output_port_->Peer()) {
        global_header_ = output_port_->Peer()->Caps().RequiredHeaderPlacement() ==
                         HeaderPlacement::kGlobal;
    }

    // Preliminary output format: codec_id and timing only. Real codec
    // parameters (extradata) are only known after avcodec_open2 in
    // Prepare(), see PublishNegotiatedOutputFormat().
    output_port_->SetFormat(MediaFormat::FromStream(
        codec_->id, {time_base_.num, time_base_.den}, frame_rate, nullptr,
        media_type_));
    return true;
}

bool EncoderNode::FindEncoder() {
    if (codec_) {
        return true;  // Already resolved in DeclareCaps(); avoid a second lookup
    }
    codec_ = avcodec_find_encoder_by_name(params_.codec_name.c_str());
    if (!codec_) {
        SPDLOG_ERROR("EncoderNode: encoder '{}' not found", params_.codec_name);
        return false;
    }
    name_ = "EncoderNode(" + params_.codec_name + ")";
    return true;
}

void EncoderNode::DeclareCaps() {
    if (!FindEncoder()) {
        return;  // Negotiate() calls FindEncoder() again and reports the error
    }
    // Media type comes from the resolved encoder itself, not the (not yet
    // negotiated) input format — DeclareCaps runs before any node's Negotiate.
    const MediaType type =
        (codec_->type == AVMEDIA_TYPE_AUDIO) ? MediaType::kAudio : MediaType::kVideo;
    input_port_->SetCaps(type == MediaType::kAudio ? FormatCaps::AudioFrames()
                                                   : FormatCaps::VideoFrames());
    output_port_->SetCaps(FormatCaps::Packets(type, {codec_->id}));
}

bool EncoderNode::Prepare() {
    if (state_ == NodeState::kPrepared || state_ == NodeState::kRunning) {
        return true;  // Already prepared
    }
    if (state_ != NodeState::kConfigured && state_ != NodeState::kIdle) {
        SPDLOG_ERROR("EncoderNode: Prepare called in invalid state {}",
                     static_cast<int>(state_));
        return false;
    }
    if (!codec_) {
        SPDLOG_ERROR("EncoderNode: no encoder resolved from negotiation");
        state_ = NodeState::kError;
        return false;
    }

    if (!OpenCodec()) {
        state_ = NodeState::kError;
        return false;
    }

    if (!PublishNegotiatedOutputFormat()) {
        state_ = NodeState::kError;
        return false;
    }
    state_ = NodeState::kPrepared;
    return true;
}

bool EncoderNode::OpenCodec() {
    if (media_type_ == MediaType::kAudio) {
        if (!OpenContext(AV_PIX_FMT_NONE)) {
            return false;
        }
        audio_ = std::make_unique<AudioTimeline>(
            *codec_ctx_, offline_, running_, [this](AVFrame* frame) { return SendFrameAndDrain(frame); });
        return true;
    }
    const VideoFormat& fmt = input_port_->Format().AsVideo();
    return fmt.hw_sw_format == PixelFormat::kRGB32 ? OpenForGpuFrames(fmt) : OpenContext(ChoosePixelFormat(codec_));
}

bool EncoderNode::OpenForGpuFrames(const VideoFormat& fmt) {
    gpu::GpuDevice* device = graph_ ? graph_->GpuDevice() : nullptr;
    gpu_converter_ = device ? device->CreateBgraConverter(fmt.width, fmt.height) : nullptr;
    if (!gpu_converter_) {
        SPDLOG_ERROR("{}: the GPU cannot convert its frames for encoding", name_);
        return false;
    }
    // Opening fails when the encoder belongs to another GPU than the screen.
    const AVPixelFormat domain = gpu::ToAvPixelFormat(device->Domain());
    encodes_gpu_frames_ = TakesPixelFormat(codec_, domain) && OpenContext(domain);
    SPDLOG_INFO("{}: {}", name_, encodes_gpu_frames_ ? "encoding frames in GPU memory" : "reading frames back as NV12");
    return encodes_gpu_frames_ ||
           OpenContext(TakesPixelFormat(codec_, AV_PIX_FMT_NV12) ? AV_PIX_FMT_NV12 : ChoosePixelFormat(codec_));
}

bool EncoderNode::OpenContext(AVPixelFormat pix_fmt) {
    codec_ctx_ = avcodec_alloc_context3(codec_);
    if (!codec_ctx_) {
        SPDLOG_ERROR("EncoderNode: failed to allocate codec context");
        return false;
    }

    const MediaFormat& fmt = input_port_->Format();
    if (media_type_ == MediaType::kVideo) {
        ConfigureVideoContext(fmt.AsVideo(), pix_fmt);
    } else {
        ConfigureAudioContext(fmt.AsAudio());
    }
    codec_ctx_->time_base = time_base_;
    if (global_header_) {
        codec_ctx_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    AVDictionary* opts = nullptr;
    ApplyRateControl(&opts);
    int ret = avcodec_open2(codec_ctx_, codec_, &opts);
    av_dict_free(&opts);
    if (ret < 0) {
        SPDLOG_ERROR("EncoderNode: failed to open encoder '{}': {}", params_.codec_name,
                     AvErrorString(ret));
        avcodec_free_context(&codec_ctx_);
        return false;
    }
    if (video_timeline_ && av_cmp_q(codec_ctx_->time_base, time_base_) != 0) {
        SPDLOG_ERROR("{}: encoder cannot preserve the requested video time base {}/{}",
                     name_, time_base_.num, time_base_.den);
        avcodec_free_context(&codec_ctx_);
        return false;
    }
    return true;
}

void EncoderNode::ConfigureVideoContext(const VideoFormat& fmt, AVPixelFormat pix_fmt) {
    codec_ctx_->width = fmt.width;
    codec_ctx_->height = fmt.height;
    codec_ctx_->pix_fmt = pix_fmt;
    if (video_timeline_) {
        codec_ctx_->framerate = video_timeline_->FrameRate();
        codec_ctx_->sample_aspect_ratio = {fmt.sample_aspect_ratio.num, fmt.sample_aspect_ratio.den};
        codec_ctx_->flags |= AV_CODEC_FLAG_FRAME_DURATION;
    }
    if (gpu::FromAvPixelFormat(pix_fmt) == fmt.pixel_format && gpu_converter_) {
        codec_ctx_->sw_pix_fmt = AV_PIX_FMT_NV12;
        codec_ctx_->hw_frames_ctx = av_buffer_ref(gpu_converter_->OutputFrames());
    }
    const bool from_rgb = fmt.pixel_format == PixelFormat::kRGB32 || fmt.hw_sw_format == PixelFormat::kRGB32;
    rgb_to_yuv_ = from_rgb && !IsRgbPixelFormat(pix_fmt);
    if (rgb_to_yuv_) {
        TagAsBt709(codec_ctx_);
    }
}

void EncoderNode::ConfigureAudioContext(const AudioFormat& fmt) {
    codec_ctx_->sample_rate = sample_rate_;
    codec_ctx_->sample_fmt = ChooseSampleFormat(codec_);
    ChooseChannelLayout(codec_, fmt.channels, &codec_ctx_->ch_layout);
}

void EncoderNode::ApplyRateControl(AVDictionary** opts) {
    if (media_type_ == MediaType::kAudio) {
        codec_ctx_->bit_rate = params_.bitrate_bps;
        return;
    }
    if (params_.rate_control == mvp::RateControlMode::kCrf) {
        ApplyConstantQuality(opts);
    } else {
        codec_ctx_->bit_rate = params_.bitrate_bps;
    }
    if (!params_.preset.empty()) {
        av_dict_set(opts, "preset", params_.preset.c_str(), 0);
    }
    codec_ctx_->gop_size = params_.gop_size;
    codec_ctx_->max_b_frames = params_.max_b_frames;
}

// "crf" is the libx264/libx265 knob; the hardware wrappers spell constant
// quality their own way (see ffmpeg's documentation of each encoder).
void EncoderNode::ApplyConstantQuality(AVDictionary** opts) {
    const std::string& name = params_.codec_name;
    if (EndsWith(name, "_nvenc")) {
        av_dict_set(opts, "rc", "vbr", 0);
        av_dict_set_int(opts, "cq", params_.crf, 0);
        codec_ctx_->bit_rate = 0;  // The 200 kb/s default would cap the quality
    } else if (EndsWith(name, "_qsv")) {
        codec_ctx_->global_quality = params_.crf;  // ICQ
    } else if (EndsWith(name, "_amf")) {
        av_dict_set(opts, "rc", "cqp", 0);
        for (const char* qp : {"qp_i", "qp_p", "qp_b"}) {
            av_dict_set_int(opts, qp, params_.crf, 0);
        }
    } else {
        av_dict_set_int(opts, "crf", params_.crf, 0);
    }
}

bool EncoderNode::PublishNegotiatedOutputFormat() {
    AVCodecParameters* av_params = avcodec_parameters_alloc();
    if (!av_params || avcodec_parameters_from_context(av_params, codec_ctx_) < 0) {
        avcodec_parameters_free(&av_params);
        SPDLOG_ERROR("{}: could not export encoder parameters", name_);
        return false;
    }
    const auto rate = video_timeline_ ? video_timeline_->FrameRate() : AVRational{0, 1};
    auto format = MediaFormat::FromStream(codec_ctx_->codec_id, {time_base_.num, time_base_.den},
                                          {rate.num, rate.den}, av_params, media_type_);
    avcodec_parameters_free(&av_params);
    if (!format.IsEncoded()) {
        SPDLOG_ERROR("{}: could not copy encoder parameters", name_);
        return false;
    }
    output_port_->SetFormat(std::move(format));
    return true;
}

bool EncoderNode::Start() {
    if (state_ != NodeState::kPrepared) {
        SPDLOG_ERROR("EncoderNode: Start called in invalid state {}",
                     static_cast<int>(state_));
        return false;
    }

    running_ = true;
    failed_ = false;
    encode_thread_ = std::thread(&EncoderNode::EncodeLoop, this);
    state_ = NodeState::kRunning;
    return true;
}

void EncoderNode::Stop() {
    if (state_ != NodeState::kRunning && state_ != NodeState::kPaused) {
        return;
    }

    running_ = false;
    if (encode_thread_.joinable()) {
        encode_thread_.join();
    }

    CloseCodec();
    state_ = NodeState::kIdle;
}

void EncoderNode::Flush() {
    // Transcoder v1 has no seek support, so there is no cross-thread flush
    // to perform here. A future seek-capable facade would need the same
    // serial-based approach as DecoderNode::MaybeFlushOnSerialChange.
}

std::vector<InputPort*> EncoderNode::Inputs() {
    return {input_port_.get()};
}

std::vector<OutputPort*> EncoderNode::Outputs() {
    return {output_port_.get()};
}

void EncoderNode::CloseCodec() {
    if (sws_ctx_) {
        sws_freeContext(sws_ctx_);
        sws_ctx_ = nullptr;
    }
    sws_source_ = {};
    audio_.reset();
    pending_video_.reset();
    video_durations_.clear();
    last_video_pts_ = AV_NOPTS_VALUE;
    if (dropped_video_frames_ > 0) {
        SPDLOG_INFO("{}: {} frame(s) with non-increasing pts were dropped", name_, dropped_video_frames_);
        dropped_video_frames_ = 0;
    }
    if (codec_ctx_) {
        avcodec_free_context(&codec_ctx_);
    }
    gpu_converter_.reset();
    encodes_gpu_frames_ = false;
}

MediaFrame EncoderNode::ConvertGpuFrame(const MediaFrame& src) {
    MediaFrame nv12 = gpu_converter_->Convert(src);
    return encodes_gpu_frames_ || !nv12.IsValid() ? std::move(nv12) : TransferToSoftware(nv12);
}

MediaFrame EncoderNode::ConvertVideoFrame(const MediaFrame& src) {
    const int dst_w = codec_ctx_->width;
    const int dst_h = codec_ctx_->height;
    if (offline_ && (src.width() <= 0 || src.height() <= 0 ||
                     !av_pix_fmt_desc_get(static_cast<AVPixelFormat>(src.format())))) {
        Fail("video conversion: invalid input dimensions or pixel format");
        return {};
    }
    if (!logged_rescale_ && (src.width() != dst_w || src.height() != dst_h)) {
        SPDLOG_WARN("{}: source frame is {}x{}, scaling to the encoder's {}x{}", name_,
                    src.width(), src.height(), dst_w, dst_h);
        logged_rescale_ = true;
    }
    // Rebuilt only when the source size/format changes mid-stream.
    const bool source_changed = src.width() != sws_source_.width || src.height() != sws_source_.height ||
                                src.format() != sws_source_.format;
    sws_ctx_ = sws_getCachedContext(sws_ctx_, src.width(), src.height(),
                                    static_cast<AVPixelFormat>(src.format()), dst_w, dst_h,
                                    codec_ctx_->pix_fmt, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws_ctx_) {
        if (offline_) {
            Fail("video conversion: sws_getCachedContext failed for input format " +
                 std::to_string(src.format()));
            return {};
        }
        SPDLOG_ERROR("{}: no SwsContext for format {} -> {}", name_, src.format(),
                     static_cast<int>(codec_ctx_->pix_fmt));
        return MediaFrame();
    }
    if (source_changed) {
        sws_source_ = {src.width(), src.height(), src.format()};
        if (rgb_to_yuv_ && IsRgbPixelFormat(src.format()) && !ConvertRgbAsBt709(sws_ctx_) && offline_) {
            Fail("video conversion: cannot configure BT.709 color conversion");
            return {};
        }
    }

    MediaFrame dst = video_scratch_pool_.Acquire(dst_w, dst_h, codec_ctx_->pix_fmt);
    if (!dst.IsValid()) {
        if (offline_) {
            Fail("video conversion: failed to allocate a conversion frame");
            return {};
        }
        SPDLOG_ERROR("{}: failed to allocate a conversion frame", name_);
        return MediaFrame();
    }
    const AVFrame* src_frame = src.RawFrame();
    AVFrame* dst_frame = dst.RawFrame();
    const int rows = sws_scale(sws_ctx_, src_frame->data, src_frame->linesize, 0, src.height(),
                               dst_frame->data, dst_frame->linesize);
    if (offline_ && rows != dst_h) {
        Fail("video conversion: sws_scale returned " + std::to_string(rows) +
             " rows, expected " + std::to_string(dst_h));
        return {};
    }
    return dst;
}

void EncoderNode::ProcessAudioFrame(MediaFrame& mf, int64_t pts_ticks) {
    if (!audio_->Push(*mf.RawFrame(), pts_ticks) && !audio_->Error().empty()) {
        Fail(audio_->Error());
    }
}

bool EncoderNode::SendFrameAndDrain(AVFrame* frame) {
    int ret = avcodec_send_frame(codec_ctx_, frame);
    if (ret == AVERROR(EAGAIN)) {
        // The encoder takes no input until its pending packets are drained.
        if (!DrainPackets()) {
            return false;
        }
        ret = avcodec_send_frame(codec_ctx_, frame);
    }
    if (ret < 0 && (ret != AVERROR_EOF || (offline_ && frame))) {
        Fail("avcodec_send_frame failed: " + AvErrorString(ret));
        return false;
    }
    return DrainPackets();
}

void EncoderNode::ProcessFrame(MediaBuffer& buf) {
    if (!buf.IsFrame()) {
        return;
    }
    MediaFrame& mf = buf.AsFrame();
    if (!mf.IsValid()) {
        return;
    }
    if (video_timeline_) {
        ProcessOfflineVideo(mf);
        return;
    }
    // Offline audio uses the decoded frame's integer PTS and time base.
    // A missing timestamp is NaN in seconds and must not be cast to int64.
    int64_t pts_ticks = AV_NOPTS_VALUE;
    if (!offline_) {
        const double ticks = buf.timestamp().pts / av_q2d(time_base_) + 0.5;
        if (!std::isfinite(ticks) || ticks >= static_cast<double>(std::numeric_limits<int64_t>::max()) ||
            ticks <= static_cast<double>(std::numeric_limits<int64_t>::min())) {
            return;
        }
        pts_ticks = static_cast<int64_t>(ticks);
    }

    if (media_type_ == MediaType::kVideo) {
        EncodeVideoFrame(mf, pts_ticks);
    } else if (media_type_ == MediaType::kAudio) {
        ProcessAudioFrame(mf, pts_ticks);
    }
}

void EncoderNode::ProcessOfflineVideo(MediaFrame& mf) {
    VideoTimeline::Stamp previous;
    switch (video_timeline_->Push(*mf.RawFrame(), previous)) {
        case VideoTimeline::Result::kDuplicate:
            DropVideoFrame(mf.RawFrame()->pts);
            return;
        case VideoTimeline::Result::kMissingTiming:
            Fail("video timing: cannot recover missing PTS without duration, adjacent PTS or frame rate");
            return;
        case VideoTimeline::Result::kUnrepresentable:
            Fail("video timing: cannot represent source PTS or duration in encoder time base");
            return;
        case VideoTimeline::Result::kAccepted:
            break;
    }
    if (pending_video_ && !EncodeVideoFrame(*pending_video_, previous.pts, previous.duration)) {
        return;
    }
    pending_video_ = std::move(mf);
}

void EncoderNode::DropVideoFrame(int64_t pts) {
    if (dropped_video_frames_++ == 0) {
        SPDLOG_WARN("{}: dropping frames whose pts does not increase (first at {})", name_, pts);
    }
}

bool EncoderNode::EncodeVideoFrame(MediaFrame& mf, int64_t pts_ticks, int64_t duration) {
    // Only capture timestamps are compared after quantization. Offline
    // duplicates have already been rejected in the native source clock.
    if (!offline_ && last_video_pts_ != AV_NOPTS_VALUE && pts_ticks <= last_video_pts_) {
        DropVideoFrame(pts_ticks);
        return true;
    }
    last_video_pts_ = pts_ticks;
    if (gpu_converter_ && mf.IsHardware()) {
        mf = ConvertGpuFrame(mf);
        if (!mf.IsValid()) {
            Fail("the GPU could not convert a frame");
            return false;
        }
    }
    const bool needs_convert = mf.format() != static_cast<int>(codec_ctx_->pix_fmt) ||
                               mf.width() != codec_ctx_->width ||
                               mf.height() != codec_ctx_->height;
    MediaFrame converted;
    AVFrame* frame = mf.RawFrame();
    if (needs_convert) {
        converted = ConvertVideoFrame(mf);
        if (!converted.IsValid()) {
            return false;
        }
        frame = converted.RawFrame();
    }
    frame->pts = pts_ticks;
    if (offline_) {
        frame->time_base = time_base_;
        frame->duration = duration;
        frame->sample_aspect_ratio = codec_ctx_->sample_aspect_ratio;
        video_durations_.emplace(pts_ticks, duration);
    }
    // Decoded frames still carry the source's picture types; encoders such as
    // libx264 would obey them and override gop_size/max_b_frames (ffmpeg's
    // encoder stage resets them too).
    frame->pict_type = AV_PICTURE_TYPE_NONE;
    frame->flags &= ~AV_FRAME_FLAG_KEY;
    return SendFrameAndDrain(frame);
}

void EncoderNode::HandleEos() {
    if (pending_video_) {
        VideoTimeline::Stamp last;
        if (!video_timeline_->Finish(last)) {
            Fail("video timing: cannot determine final frame duration");
            return;
        }
        if (!EncodeVideoFrame(*pending_video_, last.pts, last.duration)) {
            return;
        }
        pending_video_.reset();
    }
    if (media_type_ == MediaType::kAudio) {
        if (!audio_->Finish() && offline_) {
            if (!audio_->Error().empty()) {
                Fail(audio_->Error());
            }
            return;
        }
    }
    if (failed_ || !SendFrameAndDrain(nullptr)) {
        return;  // A failed or stopping encoder must not report completion.
    }
    if (!video_durations_.empty()) {
        Fail("video encoding: missing output packets after drain");
        return;
    }
    output_port_->Push(MediaBuffer::MakeEos(current_serial_));
}

bool EncoderNode::DrainPackets() {
    while (running_.load(std::memory_order_relaxed)) {
        AVPacketPtr pkt;
        if (!pkt) {
            Fail("av_packet_alloc failed while draining encoder");
            return false;
        }
        int ret = avcodec_receive_packet(codec_ctx_, pkt.get());
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            return true;
        }
        if (ret < 0) {
            Fail("avcodec_receive_packet failed: " + AvErrorString(ret));
            return false;
        }

        if (video_timeline_) {
            // B-frames arrive in decode order. Their durations belong to
            // the corresponding display timestamps, not the adjacent DTS.
            const auto it = video_durations_.find(pkt->pts);
            if (it == video_durations_.end()) {
                Fail("video encoding: output packet has no matching frame PTS");
                return false;
            }
            pkt->duration = it->second;
            video_durations_.erase(it);
        } else if (media_type_ == MediaType::kVideo) {
            pkt->duration = 1;  // Capture uses the nominal frame interval.
        }

        Timestamp ts;
        ts.pts = pkt->pts * av_q2d(time_base_);
        ts.time_base = {time_base_.num, time_base_.den};

        BufferFlags flags = BufferFlags::kNone;
        if (pkt->flags & AV_PKT_FLAG_KEY) {
            flags = flags | BufferFlags::kKeyFrame;
        }
        if (video_timeline_ && !video_timeline_->HasPendingFrame() && video_durations_.empty()) {
            flags = flags | BufferFlags::kLastPacket;
        }
        MediaBuffer buf(std::move(pkt), ts, flags);
        buf.set_serial(current_serial_);
        if (!output_port_->Push(std::move(buf))) {
            return false;  // Link aborted: the graph is stopping.
        }
    }
    return false;
}

void EncoderNode::Fail(const std::string& detail) {
    if (failed_) {
        return;
    }
    SPDLOG_ERROR("{}: {}", name_, detail);
    failed_ = true;
    if (graph_) {
        graph_->Bus().Post({GraphMessageType::kError, this, current_serial_, name_ + ": " + detail});
    }
}

void EncoderNode::EncodeLoop() {
    // A fatal encoder error ends the loop; the facade stops the graph when it
    // receives the posted kError.
    while (running_.load(std::memory_order_relaxed) && !failed_) {
        auto opt_buf = input_port_->Pull();
        if (!opt_buf) {
            break;  // Link aborted
        }
        MediaBuffer& buf = *opt_buf;

        current_serial_ = buf.serial();
        if (HasFlag(buf.flags(), BufferFlags::kEos)) {
            HandleEos();
            continue;
        }
        ProcessFrame(buf);
    }
}

}  // namespace mvp::graph
