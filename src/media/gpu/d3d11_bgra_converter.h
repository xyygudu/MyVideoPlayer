#ifndef MVP_GPU_D3D11_BGRA_CONVERTER_H_
#define MVP_GPU_D3D11_BGRA_CONVERTER_H_

#include <memory>

#include "base/ffmpeg_utils.h"
#include "gpu/d3d11_render.h"
#include "gpu/video_converter.h"

namespace mvp::gpu {

class D3D11BgraConverter final : public VideoConverter {
  public:
    /// Null when the device cannot render NV12.
    static std::unique_ptr<VideoConverter> Create(AVBufferRef* device_ref, int width, int height);

    AVBufferRef* OutputFrames() const override { return output_frames_.get(); }
    MediaFrame Convert(const MediaFrame& bgra) override;

  private:
    explicit D3D11BgraConverter(AVBufferRef* device_ref)
        : device_ref_(av_buffer_ref(device_ref)), hwctx_(d3d11::DeviceHwctx(device_ref_.get())) {}

    bool Draw(const AVFrame* bgra, const AVFrame* nv12);

    AVBufferRefPtr device_ref_;  // Declared first: outlives the COM objects below
    AVD3D11VADeviceContext* hwctx_;
    AVBufferRefPtr output_frames_;
    std::unique_ptr<d3d11::FullscreenPass> luma_pass_;
    std::unique_ptr<d3d11::FullscreenPass> chroma_pass_;
};

}  // namespace mvp::gpu

#endif  // MVP_GPU_D3D11_BGRA_CONVERTER_H_