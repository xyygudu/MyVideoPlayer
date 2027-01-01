#include "mvp/keyframe_reader.h"

#include <utility>

#include "probe/keyframe_decoder.h"

namespace mvp {

std::unique_ptr<KeyframeReader> KeyframeReader::Open(const std::string& filepath, const Options& options) {
    const auto device = options.hardware_decode ? KeyframeDecoder::Device::kGpu : KeyframeDecoder::Device::kCpu;
    auto decoder = KeyframeDecoder::Open(filepath, device);
    if (!decoder) {
        return nullptr;
    }
    return std::unique_ptr<KeyframeReader>(new KeyframeReader(std::move(decoder), options.max_width));
}

KeyframeReader::KeyframeReader(std::unique_ptr<KeyframeDecoder> decoder, int max_width) : decoder_(std::move(decoder)), max_width_(max_width) {}

KeyframeReader::~KeyframeReader() = default;

CapturedFrame KeyframeReader::ReadAt(double position_seconds) {
    return decoder_->SeekTo(position_seconds) ? decoder_->ReadPicture(max_width_) : CapturedFrame{};
}

}  // namespace mvp
