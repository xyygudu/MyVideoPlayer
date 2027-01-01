#ifndef MVP_KEYFRAME_READER_H_
#define MVP_KEYFRAME_READER_H_

#include <memory>
#include <string>

#include "mvp/captured_frame.h"
#include "mvp/export.h"

namespace mvp {

class KeyframeDecoder;

/// Small pictures from anywhere in a video file, e.g. while the mouse hovers
/// over the progress bar.
///
/// Independent of MediaPlayer, so reading never disturbs playback. The file
/// and the decoder stay open and only keyframes are decoded: after opening,
/// which can take a few hundred milliseconds, a picture takes some ten.
/// Every call blocks; GUI code should make them on one other thread.
class MVP_CORE_EXPORT KeyframeReader {
  public:
    struct Options {
        int max_width{320};          // Pictures are scaled down to this, never up
        bool hardware_decode{true};  // GPU decoding when supported; off = CPU
    };

    /// nullptr (logged) when the file has no video that can be decoded.
    static std::unique_ptr<KeyframeReader> Open(const std::string& filepath, const Options& options);
    ~KeyframeReader();

    KeyframeReader(const KeyframeReader&) = delete;
    KeyframeReader& operator=(const KeyframeReader&) = delete;

    /// The last keyframe up to this position of the player's timeline; its pts
    /// tells where it is. Containers without an index (MPEG-TS) may give the
    /// next one instead. width == 0 when there is none.
    CapturedFrame ReadAt(double position_seconds);

  private:
    KeyframeReader(std::unique_ptr<KeyframeDecoder> decoder, int max_width);

    std::unique_ptr<KeyframeDecoder> decoder_;
    const int max_width_;
};

}  // namespace mvp

#endif  // MVP_KEYFRAME_READER_H_
