#ifndef MVP_CAPTURE_WIN_GPU_SCREEN_SOURCE_H_
#define MVP_CAPTURE_WIN_GPU_SCREEN_SOURCE_H_

#include <memory>

#include "capture/screen_source.h"

namespace mvp::capture::win {

/// Screen source whose frames never leave the GPU: the desktop is duplicated
/// as a texture (or, where that is impossible, grabbed with GDI and
/// uploaded), and one shader pass renders it with the cursor into BGRA
/// hardware frames. HDR desktops are converted to SDR exactly as Windows
/// shows SDR content on them.
std::unique_ptr<ScreenSource> CreateGpuScreenSource(const VideoCaptureOptions& options, gpu::GpuDevice* device);

}  // namespace mvp::capture::win

#endif  // MVP_CAPTURE_WIN_GPU_SCREEN_SOURCE_H_