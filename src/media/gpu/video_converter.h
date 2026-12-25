#ifndef MVP_GPU_VIDEO_CONVERTER_H_
#define MVP_GPU_VIDEO_CONVERTER_H_

#include "base/media_frame.h"

struct AVBufferRef;

namespace mvp::gpu {

/// Converts BGRA hardware frames (screen capture) to what video encoders
/// take: NV12 hardware frames of the same size, limited-range BT.709 with
/// left-sited chroma. Used on one thread; takes the device context lock.
class VideoConverter {
  public:
    virtual ~VideoConverter() = default;

    /// AVHWFramesContext of the converted frames, which an encoder needs
    /// before the first one arrives.
    virtual AVBufferRef* OutputFrames() const = 0;

    /// An invalid frame on failure; `bgra` is not modified.
    virtual MediaFrame Convert(const MediaFrame& bgra) = 0;
};

}  // namespace mvp::gpu

#endif  // MVP_GPU_VIDEO_CONVERTER_H_