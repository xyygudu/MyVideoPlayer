#include "probe/truncated_input.h"

#include <algorithm>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/mathematics.h>
}

namespace mvp {

std::optional<int64_t> TruncatedStreamEnd(const AVFormatContext* input, int stream_index) {
    const int64_t file_size = input->pb ? avio_size(input->pb) : -1;
    AVStream* stream = input->streams[stream_index];
    const int last = avformat_index_get_entries_count(stream) - 1;
    if (file_size <= 0 || last < 0) {
        return std::nullopt;
    }
    for (int i = last; i >= 0; --i) {
        const AVIndexEntry* sample = avformat_index_get_entry(stream, i);
        if (sample->pos + sample->size > file_size) {
            continue;
        }
        if (i == last) {
            return std::nullopt;  // Complete
        }
        return av_rescale_q(sample->timestamp, stream->time_base, av_get_time_base_q());
    }
    return std::nullopt;  // Nothing to play at all: left to the demuxer to report
}

std::optional<int64_t> TruncatedEnd(const AVFormatContext* input) {
    std::optional<int64_t> end;
    for (unsigned int i = 0; i < input->nb_streams; ++i) {
        const AVMediaType type = input->streams[i]->codecpar->codec_type;
        if (type != AVMEDIA_TYPE_VIDEO && type != AVMEDIA_TYPE_AUDIO) {
            continue;
        }
        const std::optional<int64_t> stream_end = TruncatedStreamEnd(input, static_cast<int>(i));
        if (!stream_end) {
            return std::nullopt;
        }
        end = std::max(end.value_or(*stream_end), *stream_end);
    }
    return end;
}

}  // namespace mvp
