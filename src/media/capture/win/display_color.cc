#include "capture/win/display_color.h"

#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <dxgi1_6.h>
#include <wrl/client.h>

#include <vector>

#include <spdlog/spdlog.h>

namespace mvp::capture::win {
namespace {

using Microsoft::WRL::ComPtr;

// A new factory every time: an existing one keeps reporting the state at its creation.
bool IsHdrOutput(const std::string& monitor_id) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            ComPtr<IDXGIOutput6> output6;
            DXGI_OUTPUT_DESC1 desc{};
            if (FAILED(output.As(&output6)) || FAILED(output6->GetDesc1(&desc))) continue;
            if (ToUtf8(desc.DeviceName) == monitor_id) {
                return desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            }
        }
    }
    return false;
}

template <typename T>
bool QueryDevice(DISPLAYCONFIG_DEVICE_INFO_TYPE type, const LUID& adapter, UINT32 id, T* info) {
    info->header = {type, sizeof(T), adapter, id};
    return DisplayConfigGetDeviceInfo(&info->header) == ERROR_SUCCESS;
}

// The "SDR content brightness" slider of the Windows HDR settings.
float SdrWhite(const std::string& monitor_id) {
    UINT32 path_count = 0;
    UINT32 mode_count = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS) return 1.0f;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr) !=
        ERROR_SUCCESS) {
        return 1.0f;
    }
    paths.resize(path_count);
    for (const DISPLAYCONFIG_PATH_INFO& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        if (!QueryDevice(DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, path.sourceInfo.adapterId, path.sourceInfo.id,
                         &source) ||
            ToUtf8(source.viewGdiDeviceName) != monitor_id) {
            continue;
        }
        DISPLAYCONFIG_SDR_WHITE_LEVEL level{};
        if (QueryDevice(DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, path.targetInfo.adapterId, path.targetInfo.id,
                        &level) &&
            level.SDRWhiteLevel > 0) {
            return static_cast<float>(level.SDRWhiteLevel) / 1000.0f;  // 1000 = 80 nits
        }
    }
    SPDLOG_WARN("Display color: SDR white level of {} unknown, assuming 80 nits", monitor_id);
    return 1.0f;
}

}  // namespace

DisplayColor QueryDisplayColor(const std::string& monitor_id) {
    DisplayColor color;
    color.hdr = IsHdrOutput(monitor_id);
    if (color.hdr) color.sdr_white = SdrWhite(monitor_id);
    return color;
}

}  // namespace mvp::capture::win
