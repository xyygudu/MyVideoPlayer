#include "capture/win/desktop_duplicator.h"

#include <utility>

#include <spdlog/spdlog.h>

namespace mvp::capture::win {
namespace {

constexpr auto kFirstImageTimeout = std::chrono::milliseconds(200);
// While the secure desktop (UAC, lock screen) is up, every attempt fails.
constexpr auto kRetryInterval = std::chrono::milliseconds(100);

}  // namespace

DesktopDuplicator::DesktopDuplicator(ID3D11Device* device, std::string monitor_id, bool accepts_hdr)
    : device_(device), monitor_id_(std::move(monitor_id)), accepts_hdr_(accepts_hdr) {}

bool DesktopDuplicator::Start() { return FindOutput() && Duplicate() == Result::kOk; }

bool DesktopDuplicator::FindOutput() {
    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(device_.As(&dxgi_device)) || FAILED(dxgi_device->GetAdapter(&adapter))) return false;
    ComPtr<IDXGIOutput> output;
    for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
        DXGI_OUTPUT_DESC desc{};
        if (SUCCEEDED(output->GetDesc(&desc)) && ToUtf8(desc.DeviceName) == monitor_id_) {
            return SUCCEEDED(output.As(&output_));
        }
    }
    SPDLOG_WARN("DesktopDuplicator: the device does not drive monitor {}", monitor_id_);
    return false;
}

DesktopDuplicator::Result DesktopDuplicator::Duplicate() {
    duplication_.Reset();
    color_ = QueryDisplayColor(monitor_id_);
    if (color_.hdr && !accepts_hdr_) {
        SPDLOG_INFO("DesktopDuplicator: {} is in HDR mode", monitor_id_);
        return Result::kUnsupported;
    }
    const HRESULT hr = CreateDuplication();
    if (FAILED(hr)) {
        // Access denied while the secure desktop is up: retry later.
        const bool transient = hr == E_ACCESSDENIED || hr == DXGI_ERROR_SESSION_DISCONNECTED;
        if (!transient) SPDLOG_WARN("DesktopDuplicator: DuplicateOutput failed ({})", HresultString(hr));
        next_attempt_ = std::chrono::steady_clock::now() + kRetryInterval;
        return transient ? Result::kRetry : Result::kUnsupported;
    }
    DXGI_OUTDUPL_DESC desc{};
    duplication_->GetDesc(&desc);
    // A rotated desktop arrives unrotated: GDI handles it. (ModeDesc.Format is
    // the scan-out format; the images themselves are checked when acquired.)
    if (desc.Rotation != DXGI_MODE_ROTATION_IDENTITY && desc.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED) {
        SPDLOG_INFO("DesktopDuplicator: output {} is rotated ({})", monitor_id_, static_cast<int>(desc.Rotation));
        duplication_.Reset();
        return Result::kUnsupported;
    }
    return Result::kOk;
}

HRESULT DesktopDuplicator::CreateDuplication() {
    if (!color_.hdr) {
        return output_->DuplicateOutput(device_.Get(), &duplication_);
    }
    // DuplicateOutput() would clip the HDR desktop to 8 bits.
    ComPtr<IDXGIOutput5> output5;
    const HRESULT hr = output_.As(&output5);
    if (FAILED(hr)) return hr;
    const DXGI_FORMAT format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    return output5->DuplicateOutput1(device_.Get(), 0, 1, &format, &duplication_);
}

bool DesktopDuplicator::Acquire(const ImageUser& use) {
    if (!duplication_) {
        if (std::chrono::steady_clock::now() < next_attempt_) return true;
        const Result result = Duplicate();
        if (result != Result::kOk) return result == Result::kRetry;
    }
    if (has_image_) {
        bool timed_out = false;
        return AcquireOne(0, use, &timed_out);
    }
    const auto deadline = std::chrono::steady_clock::now() + kFirstImageTimeout;
    for (bool timed_out = false; duplication_ && !has_image_ && !timed_out;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline -
                                                                                std::chrono::steady_clock::now());
        if (left.count() <= 0) break;
        if (!AcquireOne(static_cast<UINT>(left.count()), use, &timed_out)) return false;
    }
    return true;
}

bool DesktopDuplicator::AcquireOne(UINT timeout_ms, const ImageUser& use, bool* timed_out) {
    DXGI_OUTDUPL_FRAME_INFO info{};
    ComPtr<IDXGIResource> resource;
    const HRESULT hr = duplication_->AcquireNextFrame(timeout_ms, &info, &resource);
    *timed_out = hr == DXGI_ERROR_WAIT_TIMEOUT;
    if (*timed_out) return true;
    if (FAILED(hr)) {
        // Desktop switch or mode change (DXGI_ERROR_ACCESS_LOST): duplicate again.
        if (!logged_lost_) SPDLOG_INFO("DesktopDuplicator: duplication lost ({}), recreating", HresultString(hr));
        logged_lost_ = true;
        duplication_.Reset();
        return true;
    }
    logged_lost_ = false;
    // Without a present time only the mouse moved. Such a frame comes first
    // after every DuplicateOutput(), and its image is black.
    const bool usable = info.LastPresentTime.QuadPart == 0 || UseImage(resource.Get(), use);
    duplication_->ReleaseFrame();
    return usable;
}

bool DesktopDuplicator::UseImage(IDXGIResource* resource, const ImageUser& use) {
    ComPtr<ID3D11Texture2D> desktop;
    if (FAILED(resource->QueryInterface(IID_PPV_ARGS(&desktop)))) return true;
    D3D11_TEXTURE2D_DESC desc{};
    desktop->GetDesc(&desc);
    if (desc.Format != (color_.hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM)) {
        SPDLOG_INFO("DesktopDuplicator: unexpected desktop image format {}", static_cast<int>(desc.Format));
        return false;
    }
    use(desktop.Get(), desc);
    has_image_ = true;
    return true;
}

}  // namespace mvp::capture::win