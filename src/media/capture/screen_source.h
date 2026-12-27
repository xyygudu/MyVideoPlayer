#ifndef MVP_CAPTURE_SCREEN_SOURCE_H_
#define MVP_CAPTURE_SCREEN_SOURCE_H_

#include <memory>
#include <string>

#include "base/media_frame.h"
#include "mvp/record_options.h"

namespace mvp::gpu {
class GpuDevice;
}  // namespace mvp::gpu

namespace mvp::capture {

/// Produces images of a desktop area (monitor, region or window), with the
/// mouse cursor when asked. Implementations hide the platform capture API.
///
/// Threading: Open, Grab and Close run on one thread (the capture thread);
/// implementations may keep thread-affine state between them.
class ScreenSource {
  public:
    virtual ~ScreenSource() = default;

    /// Resolves the target and acquires the capture API. On success Width()
    /// and Height() give the (even) frame size.
    virtual bool Open() = 0;
    virtual void Close() = 0;
    virtual int Width() const = 0;
    virtual int Height() const = 0;
    /// Where the BGRA images live: PixelFormat::kRGB32 in system memory, or
    /// the domain of the GPU device.
    virtual PixelFormat Format() const = 0;
    /// Capture method and target, for logs.
    virtual std::string Description() const = 0;
    /// Puts the current image into `frame`, or leaves it invalid when there
    /// is none this time (no image yet, out of memory). Returns false only on
    /// a failure the source cannot recover from.
    virtual bool Grab(MediaFrame* frame) = 0;
    /// Called regularly while no images are wanted, so that the next Grab()
    /// gives the present image and not one that was queued before.
    virtual void Idle() {}
};

/// The platform's implementation for `options`. With a `device` (which must
/// outlive the source) the images stay on that GPU, unless the options ask
/// for ScreenCaptureMethod::kGdi, the most compatible way.
std::unique_ptr<ScreenSource> CreateScreenSource(const VideoCaptureOptions& options, gpu::GpuDevice* device);

}  // namespace mvp::capture

#endif  // MVP_CAPTURE_SCREEN_SOURCE_H_