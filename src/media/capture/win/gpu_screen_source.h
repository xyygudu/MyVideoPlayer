#ifndef MVP_CAPTURE_WIN_GPU_SCREEN_SOURCE_H_
#define MVP_CAPTURE_WIN_GPU_SCREEN_SOURCE_H_

#include <memory>

#include "capture/screen_source.h"

namespace mvp::capture::win {

/// Screen source whose frames never leave the GPU: a PictureSource provides
/// the desktop or the window as a texture, and one shader pass renders it with
/// the cursor into BGRA hardware frames. HDR pictures are converted to SDR
/// exactly as Windows shows SDR content next to them; what is brighter than
/// SDR white is clipped or, on request, compressed. A window that changes size
/// is fitted into the frame, whose size is fixed.
std::unique_ptr<ScreenSource> CreateGpuScreenSource(const VideoCaptureOptions& options, gpu::GpuDevice* device);

}  // namespace mvp::capture::win

#endif  // MVP_CAPTURE_WIN_GPU_SCREEN_SOURCE_H_