#include "audio/audio_timeline.h"

#include <algorithm>
#include <utility>

extern "C" {
#include <libavutil/common.h>
#include <libavutil/mathematics.h>
}
#include <spdlog/spdlog.h>

namespace mvp {

AudioTimeline::AudioTimeline(const AVCodecContext& encoder, bool offline,
                             const std::atomic<bool>& running, SendFrame send, AudioFifoIo io)
    : encoder_(encoder), offline_(offline), running_(running), send_(std::move(send)), io_(io),
      resampler_(encoder.sample_fmt, encoder.sample_rate, encoder.ch_layout) {}

AudioTimeline::~AudioTimeline() {
    if (fifo_) {
        av_audio_fifo_free(fifo_);
    }
}

bool AudioTimeline::Fail(const std::string& detail) {
    if (!offline_) {
        SPDLOG_ERROR("EncoderNode: audio {}", detail);
    } else if (error_.empty()) {
        error_ = "audio " + detail;
    }
    return false;
}

bool AudioTimeline::Push(const AVFrame& frame, int64_t live_pts) {
    if (!running_ || !error_.empty()) {
        return false;
    }
    if (offline_) {
        if (!Place(frame)) {
            return false;
        }
    } else if (next_pts_ == AV_NOPTS_VALUE) {
        next_pts_ = live_pts;
    }
    return Convert(&frame);
}

bool AudioTimeline::Place(const AVFrame& frame) {
    const int rate = encoder_.sample_rate;
    if (rate <= 0 || frame.sample_rate <= 0 || frame.nb_samples <= 0) {
        return Fail("timeline: invalid sample rate or sample count");
    }
    const bool first = input_rate_ == 0;
    int64_t start = expected_;
    if (frame.pts != AV_NOPTS_VALUE) {
        const AVRational tb = frame.time_base;
        if (tb.num <= 0 || tb.den <= 0) {
            return Fail("timeline: invalid source time base");
        }
        const int64_t pts = av_rescale_q(frame.pts, tb, {1, rate});
        if (pts == AV_NOPTS_VALUE) {
            return Fail("timeline: PTS conversion overflow");
        }
        const int64_t tick = av_rescale_q_rnd(1, tb, {1, rate}, AV_ROUND_UP);
        const int64_t tolerance = std::max<int64_t>(tick, (rate + 999LL) / 1000);
        const int64_t delta = av_sat_sub64(pts, expected_);
        if (first || delta < -tolerance || delta > tolerance) {
            start = pts;
        }
    }
    const bool jump = start != expected_;
    if (first || jump) {
        remainder_ = 0;
    } else if (frame.sample_rate != input_rate_) {
        remainder_ = av_rescale(remainder_, frame.sample_rate, input_rate_);
    }

    // Carry the fractional part instead of rounding every converted frame.
    // The product of two positive int sample counts/rates fits in int64_t.
    input_rate_ = frame.sample_rate;
    const int64_t duration = int64_t{frame.nb_samples} * rate + remainder_;
    const int64_t advance = (duration + input_rate_ / 2) / input_rate_;
    if (start > INT64_MAX - advance) {
        return Fail("timeline: input sample position overflow");
    }
    expected_ = start + advance;
    remainder_ = duration - advance * input_rate_;

    if (first) {
        next_pts_ = start;  // Preserve a late start; never fill back to zero.
        return true;
    }
    if (!jump && resampler_.SameInput(&frame)) {
        return true;
    }
    // Drain into the existing FIFO without padding at a splice. The old
    // filter's last samples count toward the overlap, even if not yet sent.
    if (!Drain()) {
        return false;
    }
    resampler_.Reset();
    const int queued = fifo_ ? av_audio_fifo_size(fifo_) : 0;
    const int64_t delta = av_sat_sub64(start, next_pts_ + queued);
    if (delta == INT64_MIN || delta == INT64_MAX) {
        return Fail("timeline: discontinuity overflow");
    }
    trim_ = delta < 0 ? -delta : 0;
    return delta <= 0 || WriteSilence(delta, "gap");
}

bool AudioTimeline::Convert(const AVFrame* frame) {
    if (!converted_) {
        return Fail("resampler: frame allocation failed");
    }
    if (frame && (!frame->extended_data || !frame->extended_data[0])) {
        return Fail("resampler: missing input samples");
    }
    if (!resampler_.Convert(frame, converted_.get())) {
        return Fail(frame ? "resampler: conversion failed" : "resampler: drain failed");
    }
    const int skip = static_cast<int>(std::min<int64_t>(trim_, converted_->nb_samples));
    trim_ -= skip;
    const int count = converted_->nb_samples - skip;
    if (count == 0) {
        return true;
    }
    if (skip > 0) {
        const int ret = av_samples_copy(converted_->extended_data, converted_->extended_data, 0,
                                        skip, count, encoder_.ch_layout.nb_channels, encoder_.sample_fmt);
        if (ret < 0) {
            return Fail("overlap trim failed: " + AvErrorString(ret));
        }
    }
    return Write(*converted_.get(), count, frame ? "conversion" : "drain");
}

bool AudioTimeline::Drain() {
    do {
        if (!running_ || !Convert(nullptr)) {
            return false;
        }
    } while (offline_ && converted_->nb_samples > 0);
    return true;
}

bool AudioTimeline::Allocate(AVFramePtr& frame, int samples, const char* stage) {
    if (!frame) {
        return Fail(std::string(stage) + ": frame allocation failed");
    }
    frame->format = encoder_.sample_fmt;
    frame->sample_rate = encoder_.sample_rate;
    frame->nb_samples = samples;
    int ret = av_channel_layout_copy(&frame->ch_layout, &encoder_.ch_layout);
    if (ret >= 0) {
        ret = av_frame_get_buffer(frame.get(), 0);
    }
    return ret >= 0 || Fail(std::string(stage) + ": buffer allocation failed: " + AvErrorString(ret));
}

bool AudioTimeline::WriteSilence(int64_t samples, const char* stage) {
    constexpr int kBlockSamples = 4096;
    const int block = static_cast<int>(std::min<int64_t>(samples, kBlockSamples));
    AVFramePtr silence;
    if (!Allocate(silence, block, stage)) {
        return false;
    }
    const int ret = av_samples_set_silence(silence->extended_data, 0, block,
                                           encoder_.ch_layout.nb_channels, encoder_.sample_fmt);
    if (ret < 0) {
        return Fail(std::string(stage) + ": silence generation failed: " + AvErrorString(ret));
    }
    while (samples > 0) {
        const int count = static_cast<int>(std::min<int64_t>(samples, block));
        if (!running_ || !Write(*silence.get(), count, stage)) {
            return false;
        }
        samples -= count;
    }
    return true;
}

bool AudioTimeline::Write(AVFrame& frame, int samples, const char* stage) {
    if (!offline_ && encoder_.frame_size <= 0) {
        return true;  // The recorder only sends fixed-size encoder frames.
    }
    if (!fifo_) {
        fifo_ = av_audio_fifo_alloc(encoder_.sample_fmt, encoder_.ch_layout.nb_channels,
                                    std::max(samples, encoder_.frame_size));
        if (!fifo_) {
            return Fail("FIFO allocation failed");
        }
    }
    const int queued = av_audio_fifo_size(fifo_);
    if (queued > INT_MAX - samples || next_pts_ > INT64_MAX - queued - samples) {
        return Fail("FIFO sample position overflow");
    }
    const int written = io_.write(fifo_, reinterpret_cast<void**>(frame.extended_data), samples);
    if (written != samples) {
        Fail(std::string(stage) + ": FIFO write returned " + std::to_string(written) +
             " of " + std::to_string(samples) + " samples");
        if (offline_) {
            return false;
        }
    }
    return SendBuffered();
}

bool AudioTimeline::SendBuffered() {
    // A variable-frame encoder (e.g. PCM) can consume all queued samples.
    const int size = encoder_.frame_size > 0 ? encoder_.frame_size : av_audio_fifo_size(fifo_);
    while (size > 0 && av_audio_fifo_size(fifo_) >= size) {
        AVFramePtr frame;
        if (!running_ || !Allocate(frame, size, "encoder frame")) {
            return false;
        }
        const int read = io_.read(fifo_, reinterpret_cast<void**>(frame->extended_data), size);
        if (read != size) {
            return Fail("FIFO read returned " + std::to_string(read) + " of " +
                        std::to_string(size) + " samples");
        }
        frame->pts = next_pts_;
        next_pts_ += size;
        if (!send_(frame.get())) {
            return false;
        }
    }
    return true;
}

bool AudioTimeline::Finish() {
    if (!error_.empty() || !running_) {
        return false;
    }
    // A live resampler failure must not prevent flushing earlier mix samples.
    if (!Drain() && offline_) {
        return false;
    }
    const int remaining = fifo_ ? av_audio_fifo_size(fifo_) : 0;
    if (remaining == 0) {
        return true;
    }
    if (remaining >= encoder_.frame_size) {
        return SendBuffered();
    }
    return WriteSilence(encoder_.frame_size - remaining, "tail padding");
}

}  // namespace mvp
