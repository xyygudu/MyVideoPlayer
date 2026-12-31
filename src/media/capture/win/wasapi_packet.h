#ifndef MVP_CAPTURE_WIN_WASAPI_PACKET_H_
#define MVP_CAPTURE_WIN_WASAPI_PACKET_H_

#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <audioclient.h>

#include <cstdint>
#include <functional>

extern "C" {
#include <libavutil/samplefmt.h>
}

#include "capture/audio_source.h"

namespace mvp::capture::win {

struct WasapiFormat {
    int rate{0};
    int channels{0};
    int block_align{0};
    AVSampleFormat samples{AV_SAMPLE_FMT_NONE};
    uint64_t channel_mask{0};
};

/// Borrows one interleaved packet on the capture thread, returns it before
/// calling sink, and reports AUDCLNT_S_BUFFER_EMPTY if nothing was borrowed.
/// The callback owns the copied frame. Age uses the first sample's
/// QPC timestamp and the delivery clock, both in 100 ns units.
HRESULT ReadWasapiPacket(IAudioCaptureClient& device, const WasapiFormat& format,
                         const AudioSource::FrameSink& sink, const std::function<int64_t()>& now = QpcNow100ns);

}  // namespace mvp::capture::win

#endif  // MVP_CAPTURE_WIN_WASAPI_PACKET_H_
