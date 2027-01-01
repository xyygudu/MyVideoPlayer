#include "mvp/video_thumbnail.h"

#include <spdlog/spdlog.h>

#include "probe/keyframe_decoder.h"

namespace mvp {

CapturedFrame VideoThumbnail::Extract(const std::string& filepath, int max_width) {
    // For one picture, creating a GPU device takes longer than decoding on the CPU.
    const auto decoder = KeyframeDecoder::Open(filepath, KeyframeDecoder::Device::kCpu);
    if (!decoder) {
        return {};
    }
    if (const double duration = decoder->DurationSeconds(); duration > 0.0) {
        // Without an index this may fail: the first picture of the file will do.
        decoder->SeekTo(duration / 10);
    }
    CapturedFrame picture = decoder->ReadPicture(max_width);
    if (picture.width == 0) {
        SPDLOG_WARN("VideoThumbnail: cannot decode '{}'", filepath);
    }
    return picture;
}

}  // namespace mvp
