#ifndef MVP_RECORDER_CAMERA_PREVIEW_WORKER_H_
#define MVP_RECORDER_CAMERA_PREVIEW_WORKER_H_

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "mvp/camera_preview.h"

namespace mvp {

namespace capture {
class CameraSource;
}  // namespace capture
namespace graph {
class MediaGraph;
}  // namespace graph

/// The implementation of CameraPreview: a thread that owns the preview graph
/// (CameraCaptureNode -> FrameCallbackSinkNode) and brings it in line with
/// the camera the owner wants. One camera is closed before the next one is
/// opened, and one no longer wanted when its turn comes is never opened.
///
/// OBS activates capture devices on the source's own thread for the same
/// reason: the GUI must not wait for a driver.
class CameraPreviewWorker {
  public:
    using SourceFactory = std::function<std::unique_ptr<capture::CameraSource>(const std::string& device_id)>;

    struct Request {
        std::string device_id;
        int max_width{0};
        CameraPreview::FrameCallback on_frame;
        CameraPreview::FailureCallback on_failed;
    };

    explicit CameraPreviewWorker(SourceFactory factory);
    ~CameraPreviewWorker();

    CameraPreviewWorker(const CameraPreviewWorker&) = delete;
    CameraPreviewWorker& operator=(const CameraPreviewWorker&) = delete;

    // See CameraPreview.
    void Start(Request request);
    void Stop(CameraPreview::ReleaseCallback on_released = {});

  private:
    class Session;

    /// Ends the callbacks of the wanted session and wants `next` instead.
    void Replace(std::shared_ptr<Session> next, CameraPreview::ReleaseCallback on_released);
    void Run();
    /// Null, after telling the session, when the camera cannot be opened.
    std::unique_ptr<graph::MediaGraph> OpenGraph(const std::shared_ptr<Session>& session) const;

    const SourceFactory factory_;

    std::mutex mutex_;  // Guards the members below; never held while a camera opens or closes
    std::condition_variable changed_;
    std::shared_ptr<Session> wanted_;
    CameraPreview::ReleaseCallback on_released_;  // To be called; only while no session is wanted
    bool exit_{false};

    std::thread thread_;  // Last: runs on the members above
};

}  // namespace mvp

#endif  // MVP_RECORDER_CAMERA_PREVIEW_WORKER_H_