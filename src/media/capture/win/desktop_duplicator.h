#ifndef MVP_CAPTURE_WIN_DESKTOP_DUPLICATOR_H_
#define MVP_CAPTURE_WIN_DESKTOP_DUPLICATOR_H_

#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <d3d11.h>
#include <dxgi1_5.h>
#include <wrl/client.h>

#include <chrono>
#include <functional>
#include <string>

#include "capture/win/display_color.h"

namespace mvp::capture::win {

/// DXGI desktop duplication of one monitor (OBS display capture, ffmpeg
/// ddagrab): the compositor hands out the desktop as a GPU texture whenever
/// the screen changes. Survives desktop switches and mode changes by
/// duplicating again. Used on one thread, which needs per-monitor DPI awareness.
class DesktopDuplicator {
  public:
    /// `device` must be on the adapter driving `monitor_id`. An HDR desktop
    /// comes as linear FP16 when `accepts_hdr`, else it is not supported.
    DesktopDuplicator(ID3D11Device* device, std::string monitor_id, bool accepts_hdr);

    /// False when duplication is unavailable (rotated or unsuitable output,
    /// remote session): use GDI then.
    bool Start();

    using ImageUser = std::function<void(ID3D11Texture2D* desktop, const D3D11_TEXTURE2D_DESC& desc)>;
    /// Hands the newest desktop image to `use`, during the call only, if the
    /// screen changed since the last one; waits a moment for the very first.
    /// False once duplication cannot go on.
    bool Acquire(const ImageUser& use);

    /// Of the images handed out.
    const DisplayColor& Color() const { return color_; }

  private:
    template <typename T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;

    enum class Result { kOk, kRetry, kUnsupported };

    bool FindOutput();
    Result Duplicate();
    HRESULT CreateDuplication();
    /// AcquireNextFrame and what follows from it; `timed_out` when nothing came.
    bool AcquireOne(UINT timeout_ms, const ImageUser& use, bool* timed_out);
    bool UseImage(IDXGIResource* resource, const ImageUser& use);

    ComPtr<ID3D11Device> device_;
    const std::string monitor_id_;
    const bool accepts_hdr_;
    ComPtr<IDXGIOutput1> output_;
    ComPtr<IDXGIOutputDuplication> duplication_;
    DisplayColor color_;
    std::chrono::steady_clock::time_point next_attempt_;
    bool has_image_{false};
    bool logged_lost_{false};
};

}  // namespace mvp::capture::win

#endif  // MVP_CAPTURE_WIN_DESKTOP_DUPLICATOR_H_