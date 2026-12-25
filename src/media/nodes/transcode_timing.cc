#include "nodes/transcode_timing.h"

#include <algorithm>
#include <limits>

extern "C" {
#include <libavutil/mathematics.h>
}

namespace mvp::graph {
namespace {

bool Positive(AVRational q) {
    return q.num > 0 && q.den > 0;
}

constexpr int64_t kMaxTicks = std::numeric_limits<int64_t>::max();

}  // namespace

double SetOfflineFrameTiming(AVFrame& frame, AVRational time_base) {
    frame.time_base = time_base;
    if (frame.pts == AV_NOPTS_VALUE) {
        frame.pts = frame.best_effort_timestamp;
    }
    return frame.pts != AV_NOPTS_VALUE ? frame.pts * av_q2d(time_base)
                                       : std::numeric_limits<double>::quiet_NaN();
}

VideoTimeline::VideoTimeline(AVRational source_base, AVRational frame_rate)
    : time_base_(source_base), frame_rate_(Positive(frame_rate) ? frame_rate : AVRational{0, 1}) {
    // Keep every source tick. If even a nominal interval would be less
    // than one tick, use a finer clock, not a substitute frame rate.
    if (!Positive(time_base_) ||
        (Positive(frame_rate_) && av_cmp_q(time_base_, av_inv_q(frame_rate_)) > 0)) {
        time_base_ = {1, std::max(90000, frame_rate_.num)};
    }
}

bool VideoTimeline::CompleteDuration() {
    if (pending_.duration > 0) {
        return true;
    }
    if (Positive(frame_rate_)) {
        // Difference of cumulative positions avoids drift on a fractional
        // rate, e.g. 30000/1001 fps with millisecond timestamps.
        const AVRational period = av_inv_q(frame_rate_);
        const int64_t start = av_rescale_q(nominal_steps_, period, time_base_);
        const int64_t end = av_rescale_q(++nominal_steps_, period, time_base_);
        if (start < 0 || end <= start) {
            return false;
        }
        pending_.duration = end - start;
    } else {
        pending_.duration = last_interval_;
    }
    return pending_.duration > 0;
}

VideoTimeline::Result VideoTimeline::Push(const AVFrame& frame, Stamp& previous) {
    const bool has_pts = frame.pts != AV_NOPTS_VALUE;
    if ((has_pts || frame.duration > 0) && !Positive(frame.time_base)) {
        return Result::kUnrepresentable;
    }
    if (has_pts && last_source_pts_ != AV_NOPTS_VALUE &&
        av_compare_ts(frame.pts, frame.time_base, last_source_pts_, last_source_base_) <= 0) {
        return Result::kDuplicate;
    }

    Stamp next;
    if (has_pts) {
        next.pts = av_rescale_q(frame.pts, frame.time_base, time_base_);
        if (next.pts == AV_NOPTS_VALUE) {
            return Result::kUnrepresentable;
        }
    } else if (pending_.pts == AV_NOPTS_VALUE) {
        next.pts = 0;
    } else {
        if (!CompleteDuration()) {
            return Result::kMissingTiming;
        }
        if (pending_.pts > kMaxTicks - pending_.duration) {
            return Result::kUnrepresentable;
        }
        next.pts = pending_.pts + pending_.duration;
    }
    if (frame.duration > 0) {
        next.duration = av_rescale_q(frame.duration, frame.time_base, time_base_);
        if (next.duration <= 0 || next.pts > kMaxTicks - next.duration) {
            return Result::kUnrepresentable;
        }
    }
    if (pending_.pts != AV_NOPTS_VALUE) {
        // Source duplicates were handled above. A collision here means
        // precision loss or a conflict with an inferred timestamp.
        if (next.pts <= pending_.pts || (pending_.pts < 0 && next.pts > kMaxTicks + pending_.pts)) {
            return Result::kUnrepresentable;
        }
        last_interval_ = next.pts - pending_.pts;
        if (pending_.duration == 0) {
            pending_.duration = last_interval_;
        }
    }
    if (has_pts) {
        last_source_pts_ = frame.pts;
        last_source_base_ = frame.time_base;
    }
    if (has_pts || next.duration > 0) {
        nominal_steps_ = 0;
    }
    previous = pending_;
    pending_ = next;
    return Result::kAccepted;
}

bool VideoTimeline::Finish(Stamp& last) {
    if (pending_.pts == AV_NOPTS_VALUE || !CompleteDuration() ||
        pending_.pts > kMaxTicks - pending_.duration) {
        return false;
    }
    last = pending_;
    pending_ = {};
    return true;
}

}  // namespace mvp::graph
