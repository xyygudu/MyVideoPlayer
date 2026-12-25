#ifndef MVP_NODES_TRANSCODE_TIMING_H_
#define MVP_NODES_TRANSCODE_TIMING_H_

#include <cstdint>

extern "C" {
#include <libavutil/frame.h>
}

namespace mvp::graph {

/// The decoder's packet time base applies to both PTS and duration. Select
/// the display timestamp once for both offline audio and video consumers.
/// Returns seconds, or NaN when neither timestamp was present.
double SetOfflineFrameTiming(AVFrame& frame, AVRational time_base);

/// Resolves display times before reordering by the video encoder. One frame
/// of lookahead lets a following PTS supply a missing VFR duration.
class VideoTimeline {
  public:
    struct Stamp {
        int64_t pts{AV_NOPTS_VALUE};
        int64_t duration{0};
    };
    enum class Result { kAccepted, kDuplicate, kMissingTiming, kUnrepresentable };

    VideoTimeline(AVRational source_base, AVRational frame_rate);
    AVRational TimeBase() const { return time_base_; }
    AVRational FrameRate() const { return frame_rate_; }
    bool HasPendingFrame() const { return pending_.pts != AV_NOPTS_VALUE; }

    /// On acceptance, returns the preceding frame's timing in encoder ticks
    /// (AV_NOPTS_VALUE for the first frame). Duplicates leave state intact.
    Result Push(const AVFrame& frame, Stamp& previous);
    /// Resolve the last frame without lookahead.
    bool Finish(Stamp& last);

  private:
    bool CompleteDuration();

    AVRational time_base_;
    AVRational frame_rate_;
    int64_t last_source_pts_{AV_NOPTS_VALUE};
    AVRational last_source_base_{0, 1};
    Stamp pending_;
    int64_t last_interval_{0};
    int64_t nominal_steps_{0};
};

}  // namespace mvp::graph

#endif  // MVP_NODES_TRANSCODE_TIMING_H_
