#ifndef MVP_VIDEO_THUMBNAIL_H_
#define MVP_VIDEO_THUMBNAIL_H_

#include <string>

#include "mvp/captured_frame.h"
#include "mvp/export.h"

namespace mvp {

/// Reads one representative picture of a video file, for file lists.
///
/// Like SourceProbe, independent of any Graph or Node: opens the file,
/// decodes a single frame in software and closes it again. That takes tens of
/// milliseconds, so GUI code should call it on another thread.
class MVP_CORE_EXPORT VideoThumbnail {
  public:
    /// The last key frame within the first tenth of the file, scaled down to
    /// at most `max_width` pixels wide. width == 0 (logged) when the file has
    /// no readable video.
    static CapturedFrame Extract(const std::string& filepath, int max_width);
};

}  // namespace mvp

#endif  // MVP_VIDEO_THUMBNAIL_H_
