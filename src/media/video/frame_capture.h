#ifndef MVP_VIDEO_FRAME_CAPTURE_H_
#define MVP_VIDEO_FRAME_CAPTURE_H_

#include <cstdint>
#include <vector>

#include "base/media_frame.h"
#include "mvp/captured_frame.h"

namespace mvp {

/// Converts a frame (software or hardware) to tightly packed 8-bit RGBA,
/// using the frame's own YUV matrix and range. False (logged) when the frame
/// cannot be converted.
bool ConvertToRgba(const MediaFrame& frame, std::vector<uint8_t>* rgba);

/// The same, scaled down to at most `max_width` pixels wide. Sets everything
/// in `out` but the pts.
bool ConvertToRgba(const MediaFrame& frame, int max_width, CapturedFrame* out);

}  // namespace mvp

#endif  // MVP_VIDEO_FRAME_CAPTURE_H_
