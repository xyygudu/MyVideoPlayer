#include "probe/packet_reader.h"

#include <algorithm>
#include <utility>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/mathematics.h>
}

namespace mvp {

namespace {

// How far to go back for an earlier keyframe, doubled until there is one.
constexpr int64_t kFirstStepUs = AV_TIME_BASE / 2;
// Keyframes are hardly ever further apart. A stream that marks none costs all
// the steps at every seek, so this cannot be generous.
constexpr int64_t kLastStepUs = 16 * int64_t{AV_TIME_BASE};
// The first frames are decoded before the time the file starts at, by less
// than this.
constexpr int64_t kMaxLeadUs = AV_TIME_BASE;

// More than the last step takes; only reached without usable timestamps.
constexpr size_t kMaxReadAhead = 8192;

}  // namespace

int PacketReader::SeekTo(int64_t target_us) {
    const int ret = Reposition(target_us);
    if (ret < 0 || video_stream_ < 0 || NextKeyframeIsInTime(target_us)) {
        return ret;
    }
    const int64_t start = input_->start_time == AV_NOPTS_VALUE ? 0 : input_->start_time;
    const int64_t earliest = start - kMaxLeadUs;
    for (int64_t step = kFirstStepUs; step <= kLastStepUs; step *= 2) {
        const int64_t from = std::max(earliest, target_us - step);
        if (Reposition(from) < 0) {
            break;
        }
        if (NextKeyframeIsInTime(target_us) || from == earliest) {
            return 0;  // There is nothing before the beginning of the file.
        }
    }
    return Reposition(target_us);
}

int PacketReader::Read(AVPacketPtr* packet) {
    if (read_ahead_.empty()) {
        return av_read_frame(input_, packet->get());
    }
    *packet = std::move(read_ahead_.front());
    read_ahead_.pop_front();
    return 0;
}

int PacketReader::Reposition(int64_t position_us) {
    const int ret = avformat_seek_file(input_, -1, INT64_MIN, position_us, position_us, 0);
    if (ret >= 0) {
        read_ahead_.clear();
    }
    return ret;
}

bool PacketReader::NextKeyframeIsInTime(int64_t target_us) {
    while (read_ahead_.size() < kMaxReadAhead) {
        AVPacketPtr packet;
        if (av_read_frame(input_, packet.get()) < 0) {
            return false;
        }
        const bool is_video = packet->stream_index == video_stream_;
        const bool is_keyframe = is_video && (packet->flags & AV_PKT_FLAG_KEY) != 0;
        // Frames are never shown before they are decoded: once the decoding
        // time has passed the target, any keyframe to come is too late.
        const int64_t time = is_keyframe && packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
        const AVRational time_base = input_->streams[packet->stream_index]->time_base;
        const bool is_late = is_video && time != AV_NOPTS_VALUE &&
                             av_compare_ts(time, time_base, target_us, av_get_time_base_q()) > 0;
        read_ahead_.push_back(std::move(packet));
        if (is_keyframe || is_late) {
            return !is_late;
        }
    }
    return false;
}

}  // namespace mvp
