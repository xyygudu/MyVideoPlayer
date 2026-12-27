#ifndef MVP_CAPTURE_WIN_PICTURE_SOURCE_H_
#define MVP_CAPTURE_WIN_PICTURE_SOURCE_H_

#include "capture/win/win_util.h"  // First: configures <windows.h>

#include <d3d11.h>
#include <wrl/client.h>

#include <memory>
#include <string>

#include "capture/win/capture_target.h"
#include "capture/win/display_color.h"
#include "gpu/d3d11_util.h"

namespace mvp::capture::win {

/// A texture that copies fill and shaders read.
class SourceTexture {
  public:
    /// Makes it width x height of `format`, with undefined content unless it
    /// already was; false when out of memory.
    bool Prepare(ID3D11Device* device, int width, int height, DXGI_FORMAT format);
    bool CreateFrom(ID3D11Device* device, int width, int height, DXGI_FORMAT format,
                    const D3D11_SUBRESOURCE_DATA* pixels);

    ID3D11Texture2D* texture() const { return texture_.Get(); }
    ID3D11ShaderResourceView* view() const { return view_.Get(); }
    int width() const { return width_; }
    int height() const { return height_; }

  private:
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view_;
    int width_{0};
    int height_{0};
    DXGI_FORMAT format_{DXGI_FORMAT_UNKNOWN};
};

/// The latest picture of a capture target.
struct Picture {
    SourceTexture image;
    bool valid{false};      // False until the first one arrives
    float sdr_white{0.0f};  // Linear value of SDR white; 0: the image is 8-bit sRGB
    float peak{0.0f};       // DisplayColor::peak; only with sdr_white

    /// Describes the image as one of a display with `color`.
    void SetColor(const DisplayColor& color) {
        sdr_white = color.hdr ? color.sdr_white : 0.0f;
        peak = color.hdr ? color.peak : 0.0f;
    }
};

/// One way to get pictures of a capture target into GPU memory. Used on the
/// capture thread, which needs per-monitor DPI awareness.
class PictureSource {
  public:
    virtual ~PictureSource() = default;

    /// Brings Latest() up to date. False when this way cannot go on: use GDI.
    virtual bool Update(const CaptureTarget& target) = 0;
    /// Instead of Update() while no pictures are wanted: for ways that queue
    /// pictures. (Desktop duplication merges them, GDI reads the screen.)
    virtual void Idle(const CaptureTarget& /*target*/) {}
    /// Whether the pictures show a window by itself, whatever covers it, and
    /// change size with it; otherwise they show the target's area of the screen.
    virtual bool ShowsWindowOnly() const { return false; }
    virtual std::string Name() const = 0;

    const Picture& Latest() const { return picture_; }

  protected:
    explicit PictureSource(AVD3D11VADeviceContext* hwctx) : hwctx_(hwctx) {}

    AVD3D11VADeviceContext* const hwctx_;
    Picture picture_;
};

/// DXGI desktop duplication of the monitor holding `target`; null when that
/// is not possible.
std::unique_ptr<PictureSource> CreateDuplicationSource(AVD3D11VADeviceContext* hwctx, const CaptureTarget& target);

/// Windows.Graphics.Capture of the window `target` stands for (Windows 10
/// 2004 or later); null when that is not possible.
std::unique_ptr<PictureSource> CreateWindowSource(AVD3D11VADeviceContext* hwctx, const CaptureTarget& target);

/// GDI copies from the screen, uploaded: works for any target.
std::unique_ptr<PictureSource> CreateGdiSource(AVD3D11VADeviceContext* hwctx);

}  // namespace mvp::capture::win

#endif  // MVP_CAPTURE_WIN_PICTURE_SOURCE_H_