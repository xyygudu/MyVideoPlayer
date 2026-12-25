#ifndef MVP_GPU_D3D11_RENDER_H_
#define MVP_GPU_D3D11_RENDER_H_

// Building blocks of the D3D11 code that renders video frames.

#include <cstddef>
#include <initializer_list>
#include <memory>
#include <string>

#include <wrl/client.h>

#include "base/ffmpeg_utils.h"
#include "gpu/d3d11_util.h"

namespace mvp::gpu::d3d11 {

/// A device on the adapter that drives `display` ("\\.\DISPLAY1"): only that
/// one can duplicate the display's desktop. Null when there is none.
Microsoft::WRL::ComPtr<ID3D11Device> CreateDeviceForDisplay(const std::string& display);

/// A frame pool of individual textures, recycled by reference count, that
/// shaders can both render into and read. Null when the device cannot.
AVBufferRefPtr CreateRenderFramePool(AVBufferRef* device_ref, AVPixelFormat sw_format, int width, int height);

/// A pixel shader drawn over a whole render target, with one constant buffer
/// (b0), textures (t0..) and a linear clamping sampler (s0).
///
/// Leaves its state bound to the context, so only use it on a device that
/// nobody else renders with (D3D11VideoPass shares SDL's and restores it).
/// Hold the device context lock around Draw().
class FullscreenPass {
  public:
    /// Null when the device rejects the shader. `constants_size` is a multiple of 16.
    static std::unique_ptr<FullscreenPass> Create(ID3D11Device* device, const void* pixel_shader,
                                                  size_t pixel_shader_size, size_t constants_size);

    void Draw(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, UINT width, UINT height,
              std::initializer_list<ID3D11ShaderResourceView*> sources, const void* constants);

  private:
    template <typename T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;

    FullscreenPass() = default;

    ComPtr<ID3D11VertexShader> vertex_shader_;
    ComPtr<ID3D11PixelShader> pixel_shader_;
    ComPtr<ID3D11Buffer> constants_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11RasterizerState> rasterizer_;
};

}  // namespace mvp::gpu::d3d11

#endif  // MVP_GPU_D3D11_RENDER_H_