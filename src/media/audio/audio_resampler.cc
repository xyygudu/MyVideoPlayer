#include "audio/audio_resampler.h"

#include <cmath>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}
#include <spdlog/spdlog.h>

#include "base/ffmpeg_utils.h"

namespace mvp {

AudioResampler::AudioResampler(AVSampleFormat out_format, int out_rate,
                               const AVChannelLayout& out_layout, bool adjustable)
    : out_format_(out_format), out_rate_(out_rate), adjustable_(adjustable) {
    if (av_channel_layout_copy(&out_layout_, &out_layout) < 0) {
        SPDLOG_ERROR("AudioResampler: cannot copy output channel layout");
        out_layout_ = {};
    }
}

AudioResampler::~AudioResampler() {
    Reset();
    av_channel_layout_uninit(&out_layout_);
}

void AudioResampler::Reset() {
    swr_free(&swr_);
    av_channel_layout_uninit(&in_layout_);
    has_input_ = false;
}

bool AudioResampler::SameInput(const AVFrame* in) const {
    return has_input_ && in->format == in_format_ && in->sample_rate == in_rate_ &&
           av_channel_layout_compare(&in->ch_layout, &in_layout_) == 0;
}

bool AudioResampler::EnsureConfigured(const AVFrame* in) {
    if (SameInput(in)) {
        return swr_ != nullptr;  // A failed configuration stays failed, logged once.
    }
    const bool reconfigure = has_input_;
    has_input_ = true;
    in_format_ = in->format;
    in_rate_ = in->sample_rate;
    av_channel_layout_uninit(&in_layout_);
    swr_free(&swr_);
    if (out_layout_.nb_channels <= 0 || av_channel_layout_copy(&in_layout_, &in->ch_layout) < 0) {
        SPDLOG_ERROR("AudioResampler: cannot configure channel layouts");
        return false;
    }

    AVChannelLayout layout{};
    const AVChannelLayout* input = &in_layout_;
    if (!av_channel_layout_check(input)) {
        av_channel_layout_default(&layout, in->ch_layout.nb_channels);
        input = &layout;
    }
    int ret = swr_alloc_set_opts2(&swr_, &out_layout_, out_format_, out_rate_, input,
                                  static_cast<AVSampleFormat>(in->format), in->sample_rate,
                                  0, nullptr);
    if (ret >= 0 && adjustable_) {
        ret = av_opt_set_int(swr_, "flags", SWR_FLAG_RESAMPLE, 0);
    }
    if (ret >= 0) {
        ret = swr_init(swr_);
    }
    av_channel_layout_uninit(&layout);
    if (ret < 0) {
        swr_free(&swr_);
        SPDLOG_ERROR("AudioResampler: cannot convert {} Hz, {} ch, format {}: {}", in->sample_rate,
                     in->ch_layout.nb_channels, in->format, AvErrorString(ret));
        return false;
    }
    if (reconfigure) {
        SPDLOG_INFO("AudioResampler: input changed to {} Hz, {} ch, format {}", in->sample_rate,
                    in->ch_layout.nb_channels, in->format);
    }
    return true;
}

bool AudioResampler::Convert(const AVFrame* in, AVFrame* out, int64_t* delay_in_output_samples) {
    if (!out) {
        SPDLOG_ERROR("AudioResampler: missing output frame");
        return false;
    }
    av_frame_unref(out);
    if (in && !EnsureConfigured(in)) {
        return false;
    }
    if (delay_in_output_samples) {
        *delay_in_output_samples = in ? swr_get_delay(swr_, out_rate_) : 0;
    }
    if (!swr_) {
        return true;  // Draining before any input: nothing is buffered.
    }
    const int in_samples = in ? in->nb_samples : 0;
    const int capacity = swr_get_out_samples(swr_, in_samples);
    if (capacity < 0) {
        SPDLOG_ERROR("AudioResampler: swr_get_out_samples failed: {}", AvErrorString(capacity));
        return false;
    }
    if (capacity == 0) {
        return true;
    }
    out->format = out_format_;
    out->sample_rate = out_rate_;
    out->nb_samples = capacity;
    int ret = av_channel_layout_copy(&out->ch_layout, &out_layout_);
    if (ret >= 0) {
        ret = av_frame_get_buffer(out, 0);
    }
    if (ret < 0) {
        SPDLOG_ERROR("AudioResampler: output allocation failed: {}", AvErrorString(ret));
        return false;
    }
    const int converted = swr_convert(swr_, out->extended_data, capacity,
                                      in ? in->extended_data : nullptr, in_samples);
    if (converted < 0) {
        SPDLOG_ERROR("AudioResampler: swr_convert failed: {}", AvErrorString(converted));
        av_frame_unref(out);
        return false;
    }
    out->nb_samples = converted;
    return true;
}

void AudioResampler::Adjust(double ratio, int out_samples) {
    if (!swr_ || !adjustable_) {
        return;
    }
    const int ret = swr_set_compensation(swr_, static_cast<int>(std::lround(ratio * out_samples)), out_samples);
    if (ret < 0) {
        SPDLOG_WARN("AudioResampler: adjusting the rate failed: {}", AvErrorString(ret));
    }
}

}  // namespace mvp
