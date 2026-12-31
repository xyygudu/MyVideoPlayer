// Windows implementation of capture::AudioSource on WASAPI shared mode:
// loopback of an output device, or a capture device (microphone).
#include "capture/audio_source.h"

#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <wrl/client.h>

#include <algorithm>
#include <bitset>
#include <climits>
#include <cstring>
#include <utility>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
}
#include <spdlog/spdlog.h>

#include "base/ffmpeg_utils.h"
#include "capture/win/audio_endpoints.h"
#include "capture/win/wasapi_packet.h"

namespace mvp::capture {
namespace {

template <typename T>
using ComPtr = Microsoft::WRL::ComPtr<T>;

// Shared-mode buffer: the device keeps this much audio if the reader is late.
constexpr REFERENCE_TIME kBufferDuration = 10'000'000;  // 1 s in 100-ns units

class WasapiSource : public AudioSource {
  public:
    WasapiSource(AudioDeviceKind kind, std::string device_id)
        : kind_(kind), device_id_(std::move(device_id)) {}
    ~WasapiSource() override { Close(); }

    bool Open() override;
    void Close() override;
    int SampleRate() const override { return format_.rate; }
    int Channels() const override { return format_.channels; }
    SampleFormat Format() const override;
    std::string Description() const override;
    ReadStatus Read(const FrameSink& sink) override;

  private:
    bool OpenDevice();
    bool OpenDefaultDevice(IMMDeviceEnumerator* enumerator);
    void StopListening();
    bool StartClient();
    bool ReadFormat(const WAVEFORMATEX* format);
    bool Failed(const char* what, HRESULT hr);
    /// How a read ends when the device failed.
    ReadStatus Lost() const { return DefaultChanged() ? ReadStatus::kDefaultChanged : ReadStatus::kLost; }
    bool DefaultChanged() const { return listener_ && listener_->Changed(); }

    const AudioDeviceKind kind_;
    const std::string device_id_;
    std::unique_ptr<win::ScopedCom> com_;
    // Default device only: tells when Windows moves on to another one.
    ComPtr<IMMDeviceEnumerator> enumerator_;
    ComPtr<win::DefaultEndpointListener> listener_;
    ComPtr<IMMDevice> device_;
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioCaptureClient> capture_;
    std::string name_;
    win::WasapiFormat format_;
};

bool WasapiSource::Open() {
    Close();
    com_ = std::make_unique<win::ScopedCom>();
    if (!com_->Ok()) {
        SPDLOG_ERROR("WasapiSource: COM unavailable on the capture thread");
        return false;
    }
    if (!OpenDevice() || !StartClient()) {
        Close();
        return false;
    }
    SPDLOG_INFO("WasapiSource: {}", Description());
    return true;
}

bool WasapiSource::OpenDevice() {
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) return Failed("creating the device enumerator", hr);
    if (device_id_.empty()) {
        if (!OpenDefaultDevice(enumerator.Get())) return false;
    } else {
        hr = enumerator->GetDevice(win::ToWide(device_id_).c_str(), &device_);
        if (FAILED(hr)) return Failed("finding the device", hr);
    }
    name_ = win::EndpointName(device_.Get());
    return true;
}

bool WasapiSource::OpenDefaultDevice(IMMDeviceEnumerator* enumerator) {
    // Listening starts before asking, so no change slips in between.
    auto listener = Microsoft::WRL::Make<win::DefaultEndpointListener>(kind_);
    HRESULT hr = listener ? enumerator->RegisterEndpointNotificationCallback(listener.Get()) : E_OUTOFMEMORY;
    if (SUCCEEDED(hr)) {
        enumerator_ = enumerator;
        listener_ = std::move(listener);
    } else {
        SPDLOG_WARN("WasapiSource: changes of the default device go unnoticed ({})", win::HresultString(hr));
    }
    const EDataFlow flow = kind_ == AudioDeviceKind::kOutput ? eRender : eCapture;
    hr = enumerator->GetDefaultAudioEndpoint(flow, eConsole, &device_);
    return SUCCEEDED(hr) || Failed("finding the default device", hr);
}

void WasapiSource::StopListening() {
    if (listener_) enumerator_->UnregisterEndpointNotificationCallback(listener_.Get());
    listener_.Reset();
    enumerator_.Reset();
}

bool WasapiSource::StartClient() {
    HRESULT hr = device_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                   reinterpret_cast<void**>(client_.GetAddressOf()));
    if (FAILED(hr)) return Failed("activating the audio client", hr);
    WAVEFORMATEX* mix = nullptr;
    hr = client_->GetMixFormat(&mix);
    if (FAILED(hr)) return Failed("reading the mix format", hr);
    const bool supported = ReadFormat(mix);
    // Loopback records what the output device plays ("what you hear").
    const DWORD flags = kind_ == AudioDeviceKind::kOutput ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
    hr = supported ? client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBufferDuration, 0, mix, nullptr)
                   : E_INVALIDARG;
    CoTaskMemFree(mix);
    if (FAILED(hr)) return Failed("initializing the audio client", hr);
    hr = client_->GetService(IID_PPV_ARGS(&capture_));
    if (FAILED(hr)) return Failed("getting the capture client", hr);
    hr = client_->Start();
    return SUCCEEDED(hr) || Failed("starting the stream", hr);
}

bool WasapiSource::ReadFormat(const WAVEFORMATEX* format) {
    format_ = {};
    format_.rate = static_cast<int>(format->nSamplesPerSec);
    format_.channels = format->nChannels;
    format_.block_align = format->nBlockAlign;
    WORD tag = format->wFormatTag;
    if (tag == WAVE_FORMAT_EXTENSIBLE) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format);
        tag = static_cast<WORD>(ext->SubFormat.Data1);  // The sub-format GUID embeds the tag
        format_.channel_mask = ext->dwChannelMask;
    }
    if (tag == WAVE_FORMAT_IEEE_FLOAT && format->wBitsPerSample == 32) {
        format_.samples = AV_SAMPLE_FMT_FLT;
    } else if (tag == WAVE_FORMAT_PCM && format->wBitsPerSample == 16) {
        format_.samples = AV_SAMPLE_FMT_S16;
    } else if (tag == WAVE_FORMAT_PCM && format->wBitsPerSample == 32) {
        format_.samples = AV_SAMPLE_FMT_S32;
    } else {
        SPDLOG_ERROR("WasapiSource: unsupported mix format (tag {}, {} bits)", tag, format->wBitsPerSample);
        return false;
    }
    return true;
}

void WasapiSource::Close() {
    if (client_) client_->Stop();
    capture_.Reset();
    client_.Reset();
    device_.Reset();
    StopListening();
    com_.reset();
}

SampleFormat WasapiSource::Format() const {
    switch (format_.samples) {
        case AV_SAMPLE_FMT_FLT: return SampleFormat::kFloat;
        case AV_SAMPLE_FMT_S16: return SampleFormat::kS16;
        case AV_SAMPLE_FMT_S32: return SampleFormat::kS32;
        default: return SampleFormat::kUnknown;
    }
}

std::string WasapiSource::Description() const {
    const char* role = kind_ == AudioDeviceKind::kOutput ? "loopback of" : "microphone";
    const char* format = av_get_sample_fmt_name(format_.samples);
    return std::string(role) + " '" + name_ + "', " + std::to_string(format_.rate) + " Hz, " +
           std::to_string(format_.channels) + " ch, " + (format ? format : "?");
}

AudioSource::ReadStatus WasapiSource::Read(const FrameSink& sink) {
    for (;;) {
        UINT32 pending = 0;
        HRESULT hr = capture_->GetNextPacketSize(&pending);
        if (FAILED(hr)) {
            Failed("polling the stream", hr);
            return Lost();
        }
        if (pending == 0) return DefaultChanged() ? ReadStatus::kDefaultChanged : ReadStatus::kOk;
        hr = win::ReadWasapiPacket(*capture_.Get(), format_, sink);
        if (hr == AUDCLNT_S_BUFFER_EMPTY) return DefaultChanged() ? ReadStatus::kDefaultChanged : ReadStatus::kOk;
        if (FAILED(hr)) {
            Failed("reading a packet", hr);
            return Lost();
        }
    }
}

int CopyPacket(const win::WasapiFormat& format, const BYTE* data, UINT32 frames, DWORD flags, AVFrame* frame) {
    if (!frame) return AVERROR(ENOMEM);
    if (frames > INT_MAX || (!data && !(flags & AUDCLNT_BUFFERFLAGS_SILENT))) return AVERROR(EINVAL);
    frame->format = format.samples;
    frame->sample_rate = format.rate;
    frame->nb_samples = static_cast<int>(frames);
    const bool mask_matches = std::bitset<64>(format.channel_mask).count() == static_cast<size_t>(format.channels);
    if (!mask_matches || av_channel_layout_from_mask(&frame->ch_layout, format.channel_mask) < 0) {
        av_channel_layout_default(&frame->ch_layout, format.channels);
    }
    const int result = av_frame_get_buffer(frame, 0);
    if (result < 0) return result;
    if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
        return av_samples_set_silence(frame->extended_data, 0, frame->nb_samples, format.channels, format.samples);
    }
    if (format.block_align != format.channels * av_get_bytes_per_sample(format.samples)) return AVERROR(EINVAL);
    std::memcpy(frame->data[0], data, static_cast<size_t>(frames) * format.block_align);
    return 0;
}

bool WasapiSource::Failed(const char* what, HRESULT hr) {
    if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
        SPDLOG_WARN("WasapiSource: '{}' went away while {}", name_, what);
    } else {
        SPDLOG_ERROR("WasapiSource: {} failed ({})", what, win::HresultString(hr));
    }
    return false;
}

}  // namespace

HRESULT win::ReadWasapiPacket(IAudioCaptureClient& device, const WasapiFormat& format,
                              const AudioSource::FrameSink& sink, const std::function<int64_t()>& now) {
    BYTE* data = nullptr;
    UINT32 frames = 0;
    DWORD flags = 0;
    UINT64 position = 0;
    const HRESULT hr = device.GetBuffer(&data, &frames, &flags, nullptr, &position);
    if (hr != S_OK) return hr;  // AUDCLNT_S_BUFFER_EMPTY also has nothing to release.

    // No callbacks or early returns while the device owns the borrowed packet.
    MediaFrame frame;
    const int copied = CopyPacket(format, data, frames, flags, frame.RawFrame());
    const HRESULT released = device.ReleaseBuffer(frames);
    if (FAILED(released)) return released;
    if (copied < 0) {
        SPDLOG_WARN("WasapiSource: dropping {} samples: {}", frames, AvErrorString(copied));
        return S_OK;
    }

    // Age is relative to delivery, so the time spent copying and returning the
    // packet cancels out in Now() - age. Loopback playback may still be ahead.
    const int64_t age = position ? now() - static_cast<int64_t>(position) : 0;
    sink(std::move(frame), std::clamp(age / 1e7, -1.0, 1.0));
    return S_OK;
}

std::unique_ptr<AudioSource> CreateAudioSource(AudioDeviceKind kind, const std::string& device_id) {
    return std::make_unique<WasapiSource>(kind, device_id);
}

}  // namespace mvp::capture
