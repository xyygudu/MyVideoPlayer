#ifndef MVP_PROBE_PACKET_READER_H_
#define MVP_PROBE_PACKET_READER_H_

#include <cstdint>
#include <deque>

#include "base/ffmpeg_utils.h"

struct AVFormatContext;

namespace mvp {

/// Reads the packets of an open file, with seeks that keep a promise demuxers
/// do not: the next video keyframe is shown at or before the target, so every
/// frame from there on can be decoded.
///
/// Demuxers go by decoding time, in which a keyframe may precede frames shown
/// before it (open GOP). Without an index (MPEG-TS, MPEG-PS) they even stop
/// anywhere between two keyframes. SeekTo() reads ahead to see which keyframe
/// comes next, and starts further back when it comes too late.
///
/// Not thread-safe.
class PacketReader {
  public:
    /// `input` must outlive the reader; `video_stream` is -1 when the keyframes
    /// of no stream matter.
    PacketReader(AVFormatContext* input, int video_stream) : input_(input), video_stream_(video_stream) {}

    /// Goes to `target_us`, in AV_TIME_BASE units on the container's timeline.
    /// A target before the first keyframe leads to the beginning of the file;
    /// without any keyframe within reach, reading goes on where the demuxer
    /// went. Returns an AVERROR when the file cannot seek there; reading then
    /// goes on where it was.
    int SeekTo(int64_t target_us);

    /// Like av_read_frame(); `packet` must be blank.
    int Read(AVPacketPtr* packet);

  private:
    int Reposition(int64_t position_us);
    /// Reads ahead until that is decided.
    bool NextKeyframeIsInTime(int64_t target_us);

    AVFormatContext* const input_;
    const int video_stream_;
    std::deque<AVPacketPtr> read_ahead_;  // Returned by Read() before anything else
};

}  // namespace mvp

#endif  // MVP_PROBE_PACKET_READER_H_
