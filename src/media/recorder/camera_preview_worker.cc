#include "recorder/camera_preview_worker.h"

#include <utility>

#include <spdlog/spdlog.h>

#include "capture/camera_source.h"
#include "graph/media_graph.h"
#include "nodes/camera_capture_node.h"
#include "nodes/frame_callback_sink_node.h"

namespace mvp {
namespace {

// The newest frame matters, not every frame: a short queue keeps it fresh.
constexpr int kPreviewDepth = 2;

}  // namespace

/// One Start(): passes the callbacks on until the owner ends it, which may
/// be long before its camera has finished opening or closing.
class CameraPreviewWorker::Session {
  public:
    explicit Session(Request request) : request_(std::move(request)) {}

    const std::string& DeviceId() const { return request_.device_id; }
    int MaxWidth() const { return request_.max_width; }

    void Deliver(const CapturedFrame& frame) {
        std::lock_guard lock(mutex_);
        if (!ended_) {
            request_.on_frame(frame);
        }
    }
    void Fail() {
        std::lock_guard lock(mutex_);
        if (!ended_) {
            request_.on_failed();
        }
    }
    /// Waits for a callback in progress; none runs afterwards.
    void End() {
        std::lock_guard lock(mutex_);
        ended_ = true;
    }

  private:
    const Request request_;
    std::mutex mutex_;
    bool ended_{false};
};

CameraPreviewWorker::CameraPreviewWorker(SourceFactory factory)
    : factory_(std::move(factory)), thread_(&CameraPreviewWorker::Run, this) {}

CameraPreviewWorker::~CameraPreviewWorker() {
    Stop();
    {
        std::lock_guard lock(mutex_);
        exit_ = true;
    }
    changed_.notify_all();
    thread_.join();
}

void CameraPreviewWorker::Start(Request request) { Replace(std::make_shared<Session>(std::move(request)), {}); }

void CameraPreviewWorker::Stop(CameraPreview::ReleaseCallback on_released) {
    Replace(nullptr, std::move(on_released));
}

void CameraPreviewWorker::Replace(std::shared_ptr<Session> next, CameraPreview::ReleaseCallback on_released) {
    {
        std::lock_guard lock(mutex_);
        if (wanted_) {
            wanted_->End();
        }
        wanted_ = std::move(next);
        on_released_ = std::move(on_released);
    }
    changed_.notify_all();
}

void CameraPreviewWorker::Run() {
    std::unique_ptr<graph::MediaGraph> graph;
    std::shared_ptr<Session> current;  // The one `graph` was opened for
    std::unique_lock lock(mutex_);
    while (true) {
        changed_.wait(lock, [&] { return exit_ || wanted_ != current || on_released_; });
        lock.unlock();
        graph.reset();  // Closes the previous camera
        lock.lock();
        if (exit_) {
            return;
        }
        current = wanted_;
        const CameraPreview::ReleaseCallback released = std::exchange(on_released_, {});
        lock.unlock();
        if (current) {
            graph = OpenGraph(current);
        } else if (released) {
            released();
        }
        lock.lock();
    }
}

std::unique_ptr<graph::MediaGraph> CameraPreviewWorker::OpenGraph(const std::shared_ptr<Session>& session) const {
    auto graph = std::make_unique<graph::MediaGraph>();
    graph::INode* camera =
        graph->AddNode(std::make_unique<graph::CameraCaptureNode>(factory_(session->DeviceId())));
    graph::INode* sink = graph->AddNode(std::make_unique<graph::FrameCallbackSinkNode>(
        session->MaxWidth(), [session](const CapturedFrame& frame) { session->Deliver(frame); }));
    graph->Connect(camera->Outputs()[0], sink->Inputs()[0], graph::LinkCapacity::ForFrames(kPreviewDepth));
    if (!graph->Open() || !graph->Negotiate() || !graph->Prepare() || !graph->Start()) {
        SPDLOG_WARN("CameraPreview: cannot preview camera '{}'", session->DeviceId());
        session->Fail();
        return nullptr;
    }
    return graph;
}

}  // namespace mvp