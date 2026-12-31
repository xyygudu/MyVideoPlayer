#ifndef MVP_BASE_MEDIA_FRAME_H_
#define MVP_BASE_MEDIA_FRAME_H_

#include <cstdint>

#include "base/ffmpeg_utils.h"

struct AVFrame;
struct AVBufferPool;

namespace mvp {

/// Media type tag for distinguishing stream types in the pipeline.
enum class MediaType {
    kUnknown = 0,
    kAudio,
    kVideo,
    kSubtitle,  // Reserved for future use
};

/// Pixel format tag for decoded video frames.
enum class PixelFormat {
    kUnknown = 0,
    // Software formats: pixel data in system memory.
    kYUV420P,
    kYUV422P,
    kYUV444P,
    kNV12,
    kRGB32,
    // Hardware frame domains: pixel data in GPU memory, mirroring FFmpeg's
    // hardware AVPixelFormat variants. The negotiated domain names the owning
    // device; nodes treat all of these uniformly as "hardware".
    kD3D11,  // D3D11VA, data[0] is an ID3D11Texture2D*
    kCuda,
    kQsv,
    kVAAPI,
    kVideoToolbox,
};

/// Sample format tag for decoded audio frames.
enum class SampleFormat {
    kUnknown = 0,
    kS16,
    kS32,
    kFloat,
    kS16Planar,
    kFloatPlanar,
};

/// Internal frame payload for pipeline transport: owns an AVFrame and exposes
/// its pixel/sample planes. Move-only.
///
/// MediaBuffer carries the presentation time; the port describes the media
/// type. Only codec boundaries use native timestamps on the underlying frame.
class MediaFrame {
  public:
    MediaFrame();
    /// Acquires its own reference to the borrowed frame. Invalid on failure.
    explicit MediaFrame(const AVFrame* src);
    ~MediaFrame();

    MediaFrame(MediaFrame&& other) noexcept;
    MediaFrame& operator=(MediaFrame&& other) noexcept;

    MediaFrame(const MediaFrame&) = delete;
    MediaFrame& operator=(const MediaFrame&) = delete;

    bool IsValid() const;

    /// Sum of referenced buffer sizes, not plane sizes or GPU texture storage.
    int64_t ByteSize() const;

    /// True when pixel data lives in GPU memory (a hardware-domain frame).
    bool IsHardware() const;

    /// The software pixel format underneath a hardware frame (e.g. NV12,
    /// P010), or -1 when not a hardware frame.
    int HwSwFormat() const;

    int width() const;
    int height() const;
    int format() const;
    const uint8_t* PlaneData(int plane) const;
    uint8_t* PlaneData(int plane);
    int PlaneLinesize(int plane) const;

    // Transfers a writable frame without copying; otherwise makes an independent
    // copy. Both overloads return an invalid frame on failure and leave *this intact.
    [[nodiscard]] MediaFrame MakeWritable() &&;
    // Leaves *this unchanged. Always returns an independent deep copy,
    // since the caller keeps using the original frame afterward.
    [[nodiscard]] MediaFrame MakeWritable() const&;

    /// Borrows the descriptor; neither overload grants exclusive access to
    /// shared pixels or samples. Use MakeWritable() before editing shared data.
    AVFrame* RawFrame();
    const AVFrame* RawFrame() const;

  private:
    friend class MediaFramePool;  // Acquire() assembles a MediaFrame's AVFrame directly

    AVFramePtr frame_;
};

/// GPU→CPU domain conversion: copies a hardware frame into system memory.
/// Returns an invalid frame on failure. The explicit conversion point for
/// software-only nodes (CPU effects) at their input boundary.
MediaFrame TransferToSoftware(const MediaFrame& hw_frame);

/// Reusable allocator for same-size/format output frames.
/// Wraps an AVBufferPool so repeated calls with the same width/height/format
/// (the common case for a node that re-processes the same video stream)
/// reuse already-allocated buffers instead of hitting the system allocator
/// every frame. Move-only, mirrors AVFramePtr's RAII style.
/// NOT thread-safe: intended for use by a single kPassive/kActive node that
/// calls Acquire() from one thread only (matches how effect nodes run today).
class MediaFramePool {
  public:
    MediaFramePool() = default;
    ~MediaFramePool();

    MediaFramePool(MediaFramePool&& other) noexcept;
    MediaFramePool& operator=(MediaFramePool&& other) noexcept;

    MediaFramePool(const MediaFramePool&) = delete;
    MediaFramePool& operator=(const MediaFramePool&) = delete;

    /// Returns a frame of the given size/format. Rebuilds the internal pool
    /// only when width/height/format differ from the last call.
    MediaFrame Acquire(int width, int height, int format);

  private:
    AVBufferPool* pool_{nullptr};
    int width_{0};
    int height_{0};
    int format_{-1};
};

}  // namespace mvp

#endif  // MVP_BASE_MEDIA_FRAME_H_
