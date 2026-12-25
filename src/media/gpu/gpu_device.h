#ifndef MVP_GPU_GPU_DEVICE_H_
#define MVP_GPU_GPU_DEVICE_H_

#include <memory>
#include <string>

#include "base/media_frame.h"
#include "gpu/frame_presenter.h"
#include "gpu/video_converter.h"
#include "gpu/video_pass.h"

struct AVBufferRef;
struct AVCodec;
struct AVHWFramesContext;

namespace mvp::gpu {

/// GPU device of a graph (GStreamer-context style): the renderer's, shared
/// with it for playback, or one of its own for screen recording. Decode,
/// effects, presentation, capture and encoding derive their resources from it
/// through the factory methods below; the platform code lives only in the
/// backend implementations.
class GpuDevice {
  public:
    virtual ~GpuDevice() = default;

    /// Hardware frame domain this device produces/consumes.
    virtual PixelFormat Domain() const = 0;

    /// FFmpeg device context reference (share with codec contexts via
    /// av_buffer_ref).
    virtual AVBufferRef* DeviceRef() const = 0;

    /// Whether the codec advertises hardware decoding on this device.
    virtual bool SupportsDecoder(const AVCodec* codec) const = 0;

    /// Adjusts a decoder frame pool before av_hwframe_ctx_init so its
    /// surfaces can also feed GPU passes (mpv hwframes_refine).
    virtual void RefineDecoderFrames(AVHWFramesContext* frames) const = 0;

    /// The device command-context lock. Recursive, and the same lock FFmpeg
    /// takes internally around decode submission and transfers. Hold it for
    /// a single GPU operation only (one pass, one presentation copy + draw).
    virtual void LockContext() = 0;
    virtual void UnlockContext() = 0;

    /// nullptr when the device cannot render into video surfaces.
    virtual std::unique_ptr<VideoPass> CreateVideoPass(VideoKernel kernel) = 0;

    virtual std::unique_ptr<FramePresenter> CreatePresenter() = 0;

    /// For width x height frames (even); nullptr when unsupported. Not for a
    /// device shared with a renderer: it changes the pipeline state.
    virtual std::unique_ptr<VideoConverter> CreateBgraConverter(int width, int height) = 0;

    /// Copies `image`, a BGRA frame in system memory, into the BGRA hardware
    /// frame `target` with its top-left corner at (x, y); clipped to it.
    virtual void WritePixels(const MediaFrame& image, int x, int y, MediaFrame* target) = 0;

    /// Wrap an externally owned native device (e.g. the ID3D11Device behind
    /// an SDL3 renderer) so decode, effects and presentation share one device.
    /// Returns nullptr when the platform has no usable backend.
    static std::shared_ptr<GpuDevice> WrapExternal(void* native_device);

    /// A new device on the GPU driving `display` (MonitorInfo::id), the only
    /// one that can capture it, able to convert for encoders. Returns nullptr
    /// when there is none: work in system memory then.
    static std::shared_ptr<GpuDevice> CreateForDisplay(const std::string& display);
};

/// Holds the device context lock for a scope; no-op without a device.
class ScopedContextLock {
  public:
    explicit ScopedContextLock(GpuDevice* device) : device_(device) {
        if (device_) device_->LockContext();
    }
    ~ScopedContextLock() {
        if (device_) device_->UnlockContext();
    }

    ScopedContextLock(const ScopedContextLock&) = delete;
    ScopedContextLock& operator=(const ScopedContextLock&) = delete;

  private:
    GpuDevice* device_;
};

}  // namespace mvp::gpu

#endif  // MVP_GPU_GPU_DEVICE_H_
