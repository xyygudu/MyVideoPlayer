#include "mvp/video_thumbnail.h"

#include <memory>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}
#include <spdlog/spdlog.h>

#include "base/ffmpeg_utils.h"
#include "base/media_frame.h"
#include "video/frame_capture.h"

namespace mvp {

namespace {

struct FormatContextDeleter {
    void operator()(AVFormatContext* ctx) const { avformat_close_input(&ctx); }
};
struct CodecContextDeleter {
    void operator()(AVCodecContext* ctx) const { avcodec_free_context(&ctx); }
};
using FormatContextPtr = std::unique_ptr<AVFormatContext, FormatContextDeleter>;
using CodecContextPtr = std::unique_ptr<AVCodecContext, CodecContextDeleter>;

FormatContextPtr OpenInput(const std::string& filepath) {
    AVFormatContext* raw = nullptr;
    if (avformat_open_input(&raw, filepath.c_str(), nullptr, nullptr) < 0) {
        return nullptr;
    }
    FormatContextPtr input(raw);
    return avformat_find_stream_info(raw, nullptr) < 0 ? nullptr : std::move(input);
}

CodecContextPtr OpenDecoder(const AVStream* stream) {
    const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
    CodecContextPtr decoder(codec ? avcodec_alloc_context3(codec) : nullptr);
    if (!decoder || avcodec_parameters_to_context(decoder.get(), stream->codecpar) < 0) {
        return nullptr;
    }
    // Frame threads would decode a whole batch before returning the first picture.
    decoder->thread_type = FF_THREAD_SLICE;
    return avcodec_open2(decoder.get(), codec, nullptr) < 0 ? nullptr : std::move(decoder);
}

void SeekIntoFile(AVFormatContext* input) {
    if (input->duration == AV_NOPTS_VALUE || input->duration <= 0) {
        return;
    }
    const int64_t start = input->start_time == AV_NOPTS_VALUE ? 0 : input->start_time;
    // Without an index this may fail: reading then goes on from the beginning.
    av_seek_frame(input, -1, start + input->duration / 10, AVSEEK_FLAG_BACKWARD);
}

bool DecodeFirstFrame(AVFormatContext* input, int stream_index, AVCodecContext* decoder, AVFrame* frame) {
    AVPacketPtr packet;
    bool draining = false;
    while (true) {
        const int received = avcodec_receive_frame(decoder, frame);
        if (received >= 0) {
            return true;
        }
        if (received != AVERROR(EAGAIN) || draining) {
            return false;
        }
        if (av_read_frame(input, packet.get()) < 0) {
            draining = true;
            avcodec_send_packet(decoder, nullptr);
            continue;
        }
        if (packet->stream_index == stream_index) {
            avcodec_send_packet(decoder, packet.get());  // A damaged packet only costs its picture
        }
        packet.unref();
    }
}

}  // namespace

CapturedFrame VideoThumbnail::Extract(const std::string& filepath, int max_width) {
    const FormatContextPtr input = OpenInput(filepath);
    const int index = input ? av_find_best_stream(input.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0) : -1;
    if (index < 0) {
        SPDLOG_WARN("VideoThumbnail: no video in '{}'", filepath);
        return {};
    }
    const AVStream* stream = input->streams[index];
    const CodecContextPtr decoder = OpenDecoder(stream);
    if (!decoder) {
        SPDLOG_WARN("VideoThumbnail: no decoder for '{}'", filepath);
        return {};
    }
    SeekIntoFile(input.get());
    AVFramePtr picture;
    CapturedFrame result;
    if (!DecodeFirstFrame(input.get(), index, decoder.get(), picture.get()) ||
        !ConvertToRgba(MediaFrame(picture.get()), max_width, &result)) {
        SPDLOG_WARN("VideoThumbnail: cannot decode '{}'", filepath);
        return {};
    }
    if (picture->best_effort_timestamp != AV_NOPTS_VALUE) {
        result.pts = picture->best_effort_timestamp * av_q2d(stream->time_base);
    }
    return result;
}

}  // namespace mvp
