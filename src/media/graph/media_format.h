#ifndef MVP_GRAPH_MEDIA_FORMAT_H_
#define MVP_GRAPH_MEDIA_FORMAT_H_

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <variant>
#include <vector>

extern "C" {
#include <libavcodec/codec_par.h>
}

#include "base/media_frame.h"
#include "graph/media_buffer.h"

namespace mvp::graph {

/// Compressed stream format (Demux -> Decoder or Encoder -> Mux).
/// The video codec parameters include the effective sample aspect ratio.
struct EncodedFormat {
    int codec_id{0};
    Rational frame_rate;  // Nominal video fps, independent of the packet time base
    std::shared_ptr<AVCodecParameters> codec_params;  // Deep copy, shared
};

/// Decoded video frame format (Decoder -> Sink/Filter link).
struct VideoFormat {
    int width{0};
    int height{0};
    PixelFormat pixel_format{};
    /// Software pixel format underneath a hardware-domain frame (e.g. kNV12
    /// or 10-bit), used by consumers that need the real layout. kUnknown for
    /// software frames and until the first hardware frame arrives.
    PixelFormat hw_sw_format{PixelFormat::kUnknown};
    Rational frame_rate;           // Nominal fps; 0/1 if unknown
    Rational sample_aspect_ratio;  // Pixel width / height; 0/1 if unspecified
};

/// Decoded audio frame format (Decoder -> Sink/Filter link).
struct AudioFormat {
    int sample_rate{0};
    int channels{0};
    SampleFormat sample_format{};
};

/// Describes the negotiated format on a port connection.
///
/// Common fields (media_type, time_base) live outside; type-specific payload
/// is a closed-set variant. Encoded vs decoded are distinct alternatives, so
/// codec_params only exists on EncodedFormat (no fat-struct null slots).
class MediaFormat {
  public:
    MediaFormat() = default;

    // --- Factories ---
    /// Offline decoded frames retain integer PTS and duration in the source
    /// time base on AVFrame. MediaBuffer timestamps remain in seconds.
    static MediaFormat Video(int width, int height, PixelFormat fmt,
                             Rational frame_rate = {},
                             PixelFormat hw_sw_format = PixelFormat::kUnknown,
                             Rational time_base = {}, Rational sample_aspect_ratio = {});
    static MediaFormat Audio(int sample_rate, int channels, SampleFormat fmt,
                             Rational time_base = {});
    /// Deep-copies codecpar; returns an empty format if the copy fails.
    static MediaFormat FromStream(int codec_id, Rational time_base,
                                  Rational frame_rate,
                                  const AVCodecParameters* codecpar,
                                  MediaType type);

    // --- Common fields ---
    MediaType media_type() const { return media_type_; }
    Rational time_base() const { return time_base_; }

    // --- Type-safe variant access ---
    bool IsEncoded() const {
        return std::holds_alternative<EncodedFormat>(payload_);
    }
    bool IsVideo() const {
        return std::holds_alternative<VideoFormat>(payload_);
    }
    bool IsAudio() const {
        return std::holds_alternative<AudioFormat>(payload_);
    }

    const EncodedFormat& AsEncoded() const {
        return std::get<EncodedFormat>(payload_);
    }
    const VideoFormat& AsVideo() const {
        return std::get<VideoFormat>(payload_);
    }
    const AudioFormat& AsAudio() const {
        return std::get<AudioFormat>(payload_);
    }

  private:
    MediaType media_type_{};
    Rational time_base_;
    std::variant<std::monostate, EncodedFormat, VideoFormat, AudioFormat>
        payload_;
};

/// Where a codec must put its parameter sets, as required by the downstream
/// container. kAny = no constraint.
enum class HeaderPlacement { kAny = 0, kGlobal, kInBand };

/// Describes the range of formats a port can accept or produce.
/// Used during Connect() for compatibility checking.
struct FormatCaps {
    MediaType media_type{};

    // Video capabilities (empty = any)
    std::vector<PixelFormat> pixel_formats;
    int min_width{0};
    int max_width{0};
    int min_height{0};
    int max_height{0};

    // Audio capabilities (empty = any)
    std::vector<SampleFormat> sample_formats;
    std::vector<int> sample_rates;       // Empty = any
    std::vector<int> channel_counts;     // Empty = any

    // Packet capabilities
    std::vector<int> codec_ids;          // Empty = any
    HeaderPlacement header_placement{HeaderPlacement::kAny};

    /// Check if a specific MediaFormat is compatible with these caps.
    bool Accepts(const MediaFormat& format) const;

    /// Whether two ports' caps can coexist. Undeclared caps accept anything;
    /// a dimension conflicts only when both sides constrain it disjointly.
    static bool Compatible(const FormatCaps& a, const FormatCaps& b);

    /// Compute intersection of two FormatCaps. Returns empty caps if
    /// no overlap.
    static FormatCaps Intersect(const FormatCaps& a, const FormatCaps& b);

    bool IsEmpty() const;
};

}  // namespace mvp::graph

#endif  // MVP_GRAPH_MEDIA_FORMAT_H_
