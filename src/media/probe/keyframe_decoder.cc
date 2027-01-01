#include "probe/keyframe_decoder.h"

#include <utility>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
}
#include <spdlog/spdlog.h>

#include "base/media_frame.h"

namespace mvp {

namespace {

// Longer than any sensible distance between keyframes. Past it the stream
// probably marks none, and decoding everything may still give a picture.
constexpr int kMaxSkippedPackets = 1000;

}  // namespace

void KeyframeDecoder::InputCloser::operator()(AVFormatContext* ctx) const { avformat_close_input(&ctx); }
void KeyframeDecoder::DecoderCloser::operator()(AVCodecContext* ctx) const { avcodec_free_context(&ctx); }

std::unique_ptr<KeyframeDecoder> KeyframeDecoder::Open(const std::string& filepath, Device device) {
    InputPtr input = OpenInput(filepath);
    const int index = input ? av_find_best_stream(input.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0) : -1;
    if (index < 0) {
        SPDLOG_WARN("KeyframeDecoder: no video in '{}'", filepath);
        return nullptr;
    }
    const AVStream* stream = input->streams[index];
    DecoderPtr decoder = OpenDecoder(stream, device);
    if (!decoder) {
        SPDLOG_WARN("KeyframeDecoder: no decoder for '{}'", filepath);
        return nullptr;
    }
    return std::unique_ptr<KeyframeDecoder>(new KeyframeDecoder(std::move(input), std::move(decoder), stream));
}

KeyframeDecoder::KeyframeDecoder(InputPtr input, DecoderPtr decoder, const AVStream* stream)
    : input_(std::move(input)),
      decoder_(std::move(decoder)),
      stream_(stream),
      start_us_(input_->start_time == AV_NOPTS_VALUE ? 0 : input_->start_time) {}

KeyframeDecoder::InputPtr KeyframeDecoder::OpenInput(const std::string& filepath) {
    AVFormatContext* raw = nullptr;
    if (avformat_open_input(&raw, filepath.c_str(), nullptr, nullptr) < 0) {
        return nullptr;
    }
    InputPtr input(raw);
    return avformat_find_stream_info(raw, nullptr) < 0 ? nullptr : std::move(input);
}

KeyframeDecoder::DecoderPtr KeyframeDecoder::OpenDecoder(const AVStream* stream, Device device) {
    const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
    DecoderPtr decoder(codec ? avcodec_alloc_context3(codec) : nullptr);
    if (!decoder || avcodec_parameters_to_context(decoder.get(), stream->codecpar) < 0) {
        return nullptr;
    }
    // Frame threads would decode a whole batch before returning the first picture.
    decoder->thread_type = FF_THREAD_SLICE;
    if (device == Device::kGpu) {
        // Without a device, or for a format it cannot decode, FFmpeg uses the CPU.
        av_hwdevice_ctx_create(&decoder->hw_device_ctx, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0);
    }
    return avcodec_open2(decoder.get(), codec, nullptr) < 0 ? nullptr : std::move(decoder);
}

double KeyframeDecoder::DurationSeconds() const { return input_->duration > 0 ? static_cast<double>(input_->duration) / AV_TIME_BASE : 0.0; }

bool KeyframeDecoder::SeekTo(double seconds) {
    const int64_t target = start_us_ + static_cast<int64_t>(seconds * AV_TIME_BASE);
    if (av_seek_frame(input_.get(), -1, target, AVSEEK_FLAG_BACKWARD) < 0) {
        return false;
    }
    avcodec_flush_buffers(decoder_.get());
    return true;
}

CapturedFrame KeyframeDecoder::ReadPicture(int max_width) {
    AVFramePtr picture;
    if (!DecodeNext(picture.get())) {
        return {};
    }
    MediaFrame frame(picture.get());
    if (frame.IsHardware()) {
        frame = TransferToSoftware(frame);
    }
    CapturedFrame result;
    if (!converter_.Convert(frame, max_width, &result)) {
        return {};
    }
    if (picture->best_effort_timestamp != AV_NOPTS_VALUE) {
        result.pts = picture->best_effort_timestamp * av_q2d(stream_->time_base) - static_cast<double>(start_us_) / AV_TIME_BASE;
    }
    return result;
}

bool KeyframeDecoder::DecodeNext(AVFrame* picture) {
    AVPacketPtr packet;
    int skipped = 0;
    while (av_read_frame(input_.get(), packet.get()) >= 0) {
        const bool is_video = packet->stream_index == stream_->index;
        const bool is_keyframe = (packet->flags & AV_PKT_FLAG_KEY) != 0;
        // Containers without an index seek to between two keyframes, where
        // nothing can be decoded yet.
        const bool skip = !is_video || (!is_keyframe && skipped++ < kMaxSkippedPackets);
        // A keyframe is complete by itself: draining shows it at once instead
        // of after the frames it might have to be reordered with.
        const bool decoded = !skip && (Decode(packet.get(), picture) || (is_keyframe && Drain(picture)));
        packet.unref();
        if (decoded) {
            return true;
        }
    }
    return Drain(picture);
}

bool KeyframeDecoder::Decode(const AVPacket* packet, AVFrame* picture) {
    avcodec_send_packet(decoder_.get(), packet);  // A damaged packet only costs its picture.
    return avcodec_receive_frame(decoder_.get(), picture) >= 0;
}

bool KeyframeDecoder::Drain(AVFrame* picture) {
    const bool decoded = Decode(nullptr, picture);
    avcodec_flush_buffers(decoder_.get());  // Accepts packets again.
    return decoded;
}

}  // namespace mvp
