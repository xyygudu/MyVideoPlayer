#ifndef MVP_CAPTURE_WIN_AUDIO_ENDPOINTS_H_
#define MVP_CAPTURE_WIN_AUDIO_ENDPOINTS_H_

// MMDevice helpers shared by the WASAPI source and device enumeration.

#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <mmdeviceapi.h>
#include <wrl/implements.h>

#include <atomic>
#include <string>
#include <vector>

#include "mvp/capture_devices.h"

namespace mvp::capture::win {

/// User-visible name ("Speakers (Realtek Audio)"); empty when unavailable.
std::string EndpointName(IMMDevice* device);

/// Stable endpoint id accepted by IMMDeviceEnumerator::GetDevice.
std::string EndpointId(IMMDevice* device);

/// Active endpoints of one direction; the console default is flagged.
/// Needs COM initialized on the calling thread.
std::vector<AudioDeviceInfo> EnumerateAudioEndpoints(AudioDeviceKind kind);

/// Notes when Windows switches the console default device of one direction,
/// e.g. because headphones were plugged in. Windows calls it on a thread of
/// its own; Changed() may be called from any thread.
class DefaultEndpointListener
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IMMNotificationClient> {
  public:
    explicit DefaultEndpointListener(AudioDeviceKind kind) : kind_(kind) {}

    bool Changed() const { return changed_.load(std::memory_order_acquire); }

    STDMETHODIMP OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR device_id) override;
    STDMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    STDMETHODIMP OnDeviceAdded(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

  private:
    const AudioDeviceKind kind_;
    std::atomic<bool> changed_{false};
};

}  // namespace mvp::capture::win

#endif  // MVP_CAPTURE_WIN_AUDIO_ENDPOINTS_H_
