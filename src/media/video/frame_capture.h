#ifndef MVP_VIDEO_FRAME_CAPTURE_H_
#define MVP_VIDEO_FRAME_CAPTURE_H_

#include <cstdint>
#include <functional>
#include <vector>

#include "base/media_frame.h"
#include "mvp/captured_frame.h"

struct SwsContext;

namespace mvp {

/// Converts a frame (software or hardware) to tightly packed 8-bit RGBA,
/// using the frame's own YUV matrix and range. False (logged) when the frame
/// cannot be converted.
bool ConvertToRgba(const MediaFrame& frame, std::vector<uint8_t>* rgba);

/// The same, scaled down to at most `max_width` pixels wide. Sets everything
/// in `out` but the pts.
bool ConvertToRgba(const MediaFrame& frame, int max_width, CapturedFrame* out);

/// Output sizing and interpolation used by RGBA conversion.
enum class RgbaScalePolicy {
    kSnapshot,  // Round to nearest, min 1x1; bicubic; apply source YUV matrix/range.
    kPreview,   // Floor to even, min 2x2; bilinear; software frames only.
};

/// Converts software frames to tightly packed 8-bit RGBA.
/// Owns the scaler context. Not thread-safe: one owner thread.
class RgbaConverter {
  public:
    /// Returns the number of RGBA rows written, or a negative conversion error.
    /// When unset, Convert uses sws_scale.
    using ScaleHook = std::function<int(const MediaFrame& source, CapturedFrame* destination)>;

    explicit RgbaConverter(RgbaScalePolicy policy = RgbaScalePolicy::kSnapshot, ScaleHook scale_hook = {});
    ~RgbaConverter();

    RgbaConverter(RgbaConverter&& other) noexcept;
    RgbaConverter& operator=(RgbaConverter&& other) noexcept;
    RgbaConverter(const RgbaConverter&) = delete;
    RgbaConverter& operator=(const RgbaConverter&) = delete;

    /// Converts a software frame into `out`, scaled down to at most `max_width`.
    /// Leaves `out->pts` unchanged. False when the frame cannot be converted or
    /// the scaler does not write every output row. Drops the cached context after
    /// a short or failed write.
    bool Convert(const MediaFrame& frame, int max_width, CapturedFrame* out);

    /// Writes `source` into an already sized `destination` with the current scaler.
    /// Convert prepares that state before invoking a ScaleHook.
    int WriteRows(const MediaFrame& source, CapturedFrame* destination);

    /// Releases the cached scaler. Safe to call when already empty.
    void Reset();

  private:
    bool PrepareContext(const MediaFrame& source, int width, int height);

    RgbaScalePolicy policy_;
    ScaleHook scale_hook_;
    SwsContext* sws_{nullptr};
};

}  // namespace mvp

#endif  // MVP_VIDEO_FRAME_CAPTURE_H_
