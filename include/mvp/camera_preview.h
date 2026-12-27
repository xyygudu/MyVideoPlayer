#ifndef MVP_CAMERA_PREVIEW_H_
#define MVP_CAMERA_PREVIEW_H_

#include <functional>
#include <memory>
#include <string>

#include "mvp/captured_frame.h"
#include "mvp/export.h"

namespace mvp {

class CameraPreviewWorker;

/// Live frames from a camera, e.g. to show the user what the recording's
/// camera overlay will capture. A camera usually serves one client at a
/// time: Stop() tells when another one, e.g. a recording, can use it.
///
/// Opening a camera takes up to seconds, closing it a moment; both happen in
/// the background, so Start() and Stop() suit a GUI thread.
///
/// Threading: call the methods from one owner thread. The callbacks run on
/// internal threads and must not call back into this object.
class MVP_CORE_EXPORT CameraPreview {
  public:
    using FrameCallback = std::function<void(const CapturedFrame& frame)>;
    using FailureCallback = std::function<void()>;
    using ReleaseCallback = std::function<void()>;

    CameraPreview();
    ~CameraPreview();

    CameraPreview(const CameraPreview&) = delete;
    CameraPreview& operator=(const CameraPreview&) = delete;

    /// Opens the camera, instead of the previous one if any, and delivers its
    /// frames scaled to at most `max_width` pixels wide; or calls `on_failed`
    /// when it cannot be opened.
    void Start(const std::string& device_id, int max_width, FrameCallback on_frame, FailureCallback on_failed);
    /// No callback of Start() runs any more once this returns. `on_released`
    /// is called once the camera is closed (at once if none is open), unless
    /// Start() is called or this object destroyed first.
    void Stop(ReleaseCallback on_released = {});

  private:
    std::unique_ptr<CameraPreviewWorker> worker_;
};

}  // namespace mvp

#endif  // MVP_CAMERA_PREVIEW_H_
