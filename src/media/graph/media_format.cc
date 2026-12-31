#include "graph/media_format.h"

#include <algorithm>

namespace mvp::graph {

namespace {

/// Empty input means "any"; two disjoint nonempty inputs have no solution.
template <typename T>
bool IntersectVectors(const std::vector<T>& a, const std::vector<T>& b, std::vector<T>& result) {
    if (a.empty() || b.empty()) {
        result = a.empty() ? b : a;
        return true;
    }
    result.clear();
    for (const auto& x : a) {
        if (std::find(b.begin(), b.end(), x) != b.end()) result.push_back(x);
    }
    return !result.empty();
}

/// A zero max means "unbounded above".
int TighterUpperBound(int a, int b) {
    if (a == 0) return b;
    return b == 0 ? a : std::min(a, b);
}

template <typename T>
bool ContainsOrWildcard(const std::vector<T>& allowed, const T& value) {
    return allowed.empty() || std::find(allowed.begin(), allowed.end(), value) != allowed.end();
}

std::optional<FormatCaps> IntersectVideoCaps(const FormatCaps::VideoConstraints& a,
                                             const FormatCaps::VideoConstraints& b) {
    const int min_w = std::max(a.min_width, b.min_width);
    const int max_w = TighterUpperBound(a.max_width, b.max_width);
    const int min_h = std::max(a.min_height, b.min_height);
    const int max_h = TighterUpperBound(a.max_height, b.max_height);
    if ((max_w > 0 && max_w < min_w) || (max_h > 0 && max_h < min_h)) {
        return std::nullopt;
    }
    std::vector<PixelFormat> formats;
    if (!IntersectVectors(a.pixel_formats, b.pixel_formats, formats)) {
        return std::nullopt;
    }
    return FormatCaps::VideoFrames(std::move(formats), min_w, max_w, min_h, max_h);
}

std::optional<FormatCaps> IntersectAudioCaps(const FormatCaps::AudioConstraints& a,
                                             const FormatCaps::AudioConstraints& b) {
    std::vector<SampleFormat> formats;
    std::vector<int> rates;
    std::vector<int> channels;
    if (!IntersectVectors(a.sample_formats, b.sample_formats, formats) ||
        !IntersectVectors(a.sample_rates, b.sample_rates, rates) ||
        !IntersectVectors(a.channel_counts, b.channel_counts, channels)) {
        return std::nullopt;
    }
    return FormatCaps::AudioFrames(std::move(formats), std::move(rates), std::move(channels));
}

std::optional<FormatCaps> IntersectPacketCaps(MediaType type,
                                              const FormatCaps::PacketConstraints& a,
                                              const FormatCaps::PacketConstraints& b) {
    if (a.header_placement != HeaderPlacement::kAny && b.header_placement != HeaderPlacement::kAny &&
        a.header_placement != b.header_placement) {
        return std::nullopt;
    }
    std::vector<int> codecs;
    if (!IntersectVectors(a.codec_ids, b.codec_ids, codecs)) {
        return std::nullopt;
    }
    const HeaderPlacement placement =
        a.header_placement == HeaderPlacement::kAny ? b.header_placement : a.header_placement;
    return FormatCaps::Packets(type, std::move(codecs), placement);
}

}  // namespace

// --- MediaFormat factory methods ---

MediaFormat MediaFormat::Video(int width, int height, PixelFormat fmt,
                              Rational frame_rate, PixelFormat hw_sw_format,
                              Rational time_base, Rational sample_aspect_ratio) {
    MediaFormat f;
    f.media_type_ = MediaType::kVideo;
    f.time_base_ = time_base;
    if (sample_aspect_ratio.num <= 0 || sample_aspect_ratio.den <= 0) {
        sample_aspect_ratio = {};
    }
    f.payload_ = VideoFormat{width, height, fmt, hw_sw_format, frame_rate, sample_aspect_ratio};
    return f;
}

MediaFormat MediaFormat::Audio(int sample_rate, int channels,
                              SampleFormat fmt, Rational time_base) {
    MediaFormat f;
    f.media_type_ = MediaType::kAudio;
    f.time_base_ = time_base;
    f.payload_ = AudioFormat{sample_rate, channels, fmt};
    return f;
}

MediaFormat MediaFormat::FromStream(int codec_id, Rational time_base,
                                    Rational frame_rate,
                                    const AVCodecParameters* codecpar,
                                    MediaType type) {
    MediaFormat f;
    f.media_type_ = type;
    f.time_base_ = time_base;

    EncodedFormat enc;
    enc.codec_id = codec_id;
    enc.frame_rate = frame_rate;
    if (codecpar) {
        // Deep copy codec parameters with custom deleter
        AVCodecParameters* p = avcodec_parameters_alloc();
        if (!p || avcodec_parameters_copy(p, codecpar) < 0) {
            avcodec_parameters_free(&p);
            return {};
        }
        enc.codec_params = std::shared_ptr<AVCodecParameters>(
            p, [](AVCodecParameters* x) { avcodec_parameters_free(&x); });
    }
    f.payload_ = std::move(enc);
    return f;
}

// --- FormatCaps ---

FormatCaps FormatCaps::Frames() {
    FormatCaps caps;
    caps.payload_ = AnyFrame{};
    return caps;
}

FormatCaps FormatCaps::VideoFrames(std::vector<PixelFormat> pixel_formats,
                                   int min_width, int max_width,
                                   int min_height, int max_height) {
    FormatCaps caps;
    caps.media_type_ = MediaType::kVideo;
    caps.payload_ = VideoConstraints{std::move(pixel_formats), min_width, max_width, min_height, max_height};
    return caps;
}

FormatCaps FormatCaps::AudioFrames(std::vector<SampleFormat> sample_formats,
                                   std::vector<int> sample_rates,
                                   std::vector<int> channel_counts) {
    FormatCaps caps;
    caps.media_type_ = MediaType::kAudio;
    caps.payload_ =
        AudioConstraints{std::move(sample_formats), std::move(sample_rates), std::move(channel_counts)};
    return caps;
}

FormatCaps FormatCaps::Packets(MediaType media_type, std::vector<int> codec_ids,
                               HeaderPlacement header_placement) {
    FormatCaps caps;
    caps.media_type_ = media_type;
    caps.payload_ = PacketConstraints{std::move(codec_ids), header_placement};
    return caps;
}

bool FormatCaps::AllowsPixelFormat(PixelFormat fmt) const {
    if (IsEmpty() || std::holds_alternative<AnyFrame>(payload_)) return true;
    if (!IsVideoFrame()) return false;
    return ContainsOrWildcard(AsVideo().pixel_formats, fmt);
}

HeaderPlacement FormatCaps::RequiredHeaderPlacement() const {
    return IsPacket() ? AsPacket().header_placement : HeaderPlacement::kAny;
}

bool FormatCaps::Accepts(const MediaFormat& format) const {
    if (!format.IsEncoded() && !format.IsVideo() && !format.IsAudio()) {
        return false;
    }
    if (IsEmpty()) return true;
    if (IsPacket() != format.IsEncoded()) return false;
    if (media_type_ != MediaType::kUnknown && format.media_type() != media_type_) {
        return false;
    }
    if (IsVideoFrame()) {
        const auto& c = AsVideo();
        const auto& v = format.AsVideo();
        return ContainsOrWildcard(c.pixel_formats, v.pixel_format) &&
               v.width >= c.min_width && (c.max_width == 0 || v.width <= c.max_width) &&
               v.height >= c.min_height && (c.max_height == 0 || v.height <= c.max_height);
    }
    if (IsAudioFrame()) {
        const auto& c = AsAudio();
        const auto& a = format.AsAudio();
        return ContainsOrWildcard(c.sample_formats, a.sample_format) &&
               ContainsOrWildcard(c.sample_rates, a.sample_rate) &&
               ContainsOrWildcard(c.channel_counts, a.channels);
    }
    if (IsPacket()) {
        return ContainsOrWildcard(AsPacket().codec_ids, format.AsEncoded().codec_id);
    }
    return true;
}

bool FormatCaps::Compatible(const FormatCaps& a, const FormatCaps& b) {
    return Intersect(a, b).has_value();
}

std::optional<FormatCaps> FormatCaps::Intersect(const FormatCaps& a, const FormatCaps& b) {
    if (a.IsEmpty()) return b;
    if (b.IsEmpty()) return a;
    if (a.IsPacket() != b.IsPacket()) return std::nullopt;
    if (a.media_type_ != MediaType::kUnknown && b.media_type_ != MediaType::kUnknown &&
        a.media_type_ != b.media_type_) {
        return std::nullopt;
    }

    const MediaType type = a.media_type_ != MediaType::kUnknown ? a.media_type_ : b.media_type_;
    if (a.IsPacket()) {
        return IntersectPacketCaps(type, a.AsPacket(), b.AsPacket());
    }
    if (std::holds_alternative<AnyFrame>(a.payload_)) return b;
    if (std::holds_alternative<AnyFrame>(b.payload_)) return a;
    if (a.IsVideoFrame()) {
        return IntersectVideoCaps(a.AsVideo(), b.AsVideo());
    }
    return IntersectAudioCaps(a.AsAudio(), b.AsAudio());
}

}  // namespace mvp::graph
