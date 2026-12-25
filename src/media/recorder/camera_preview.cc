#include "mvp/camera_preview.h"

#include <utility>

#include "capture/camera_source.h"
#include "recorder/camera_preview_worker.h"

namespace mvp {

CameraPreview::CameraPreview() : worker_(std::make_unique<CameraPreviewWorker>(capture::CreateCameraSource)) {}
CameraPreview::~CameraPreview() = default;

void CameraPreview::Start(const std::string& device_id, int max_width, FrameCallback on_frame,
                          FailureCallback on_failed) {
    worker_->Start({device_id, max_width, std::move(on_frame), std::move(on_failed)});
}
void CameraPreview::Stop() { worker_->Stop(); }
void CameraPreview::Release() { worker_->Release(); }

}  // namespace mvp