#include "gpu/d3d11_bgra_converter.h"

#include <spdlog/spdlog.h>

// Bytecode generated from gpu/shaders/*.hlsl by fxc at build time.
#include "gpu/shaders/kBgraToNv12ChromaPs.h"
#include "gpu/shaders/kBgraToNv12LumaPs.h"

namespace mvp::gpu {
namespace {

using Microsoft::WRL::ComPtr;

struct ConvertConstants {  // Mirrors cbuffer ConvertConstants (bgra_to_nv12_ps.hlsl)
    float texel[2];
    float padding[2];
};
static_assert(sizeof(ConvertConstants) % 16 == 0, "cbuffer register alignment");

// On an NV12 texture an R8 view is the luma plane, R8G8 the chroma plane.
ComPtr<ID3D11RenderTargetView> PlaneTarget(ID3D11Device* device, const AVFrame* nv12, DXGI_FORMAT format) {
    D3D11_RENDER_TARGET_VIEW_DESC desc{};
    desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    desc.Format = format;
    ComPtr<ID3D11RenderTargetView> view;
    device->CreateRenderTargetView(d3d11::FrameTexture(nv12), &desc, &view);
    return view;
}

}  // namespace

std::unique_ptr<VideoConverter> D3D11BgraConverter::Create(AVBufferRef* device_ref, int width, int height) {
    std::unique_ptr<D3D11BgraConverter> converter(new D3D11BgraConverter(device_ref));
    ID3D11Device* device = converter->hwctx_->device;
    converter->output_frames_ = d3d11::CreateRenderFramePool(device_ref, AV_PIX_FMT_NV12, width, height);
    converter->luma_pass_ = d3d11::FullscreenPass::Create(device, kBgraToNv12LumaPs, sizeof(kBgraToNv12LumaPs),
                                                          sizeof(ConvertConstants));
    converter->chroma_pass_ = d3d11::FullscreenPass::Create(device, kBgraToNv12ChromaPs, sizeof(kBgraToNv12ChromaPs),
                                                            sizeof(ConvertConstants));
    if (!converter->output_frames_ || !converter->luma_pass_ || !converter->chroma_pass_) {
        return nullptr;
    }
    return converter;
}

MediaFrame D3D11BgraConverter::Convert(const MediaFrame& bgra) {
    const AVFrame* in = bgra.RawFrame();
    AVFramePtr out;
    if (!in || in->format != AV_PIX_FMT_D3D11 || av_hwframe_get_buffer(output_frames_.get(), out.get(), 0) < 0 ||
        !Draw(in, out.get())) {
        SPDLOG_ERROR("BgraConverter(D3D11): converting a frame failed");
        return MediaFrame();
    }
    return MediaFrame(out.get());
}

bool D3D11BgraConverter::Draw(const AVFrame* bgra, const AVFrame* nv12) {
    ID3D11Device* device = hwctx_->device;
    ComPtr<ID3D11ShaderResourceView> source;
    device->CreateShaderResourceView(d3d11::FrameTexture(bgra), nullptr, &source);
    const ComPtr<ID3D11RenderTargetView> luma = PlaneTarget(device, nv12, DXGI_FORMAT_R8_UNORM);
    const ComPtr<ID3D11RenderTargetView> chroma = PlaneTarget(device, nv12, DXGI_FORMAT_R8G8_UNORM);
    if (!source || !luma || !chroma) {
        return false;
    }
    const ConvertConstants constants{{1.0f / bgra->width, 1.0f / bgra->height}, {}};
    const UINT width = static_cast<UINT>(nv12->width);
    const UINT height = static_cast<UINT>(nv12->height);
    const d3d11::ContextLock lock(hwctx_);
    luma_pass_->Draw(hwctx_->device_context, luma.Get(), width, height, {source.Get()}, &constants);
    chroma_pass_->Draw(hwctx_->device_context, chroma.Get(), width / 2, height / 2, {source.Get()}, &constants);
    return true;
}

}  // namespace mvp::gpu