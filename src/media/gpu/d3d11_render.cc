#include "gpu/d3d11_render.h"

#include <dxgi1_2.h>

#include <spdlog/spdlog.h>

// Bytecode generated from gpu/shaders/*.hlsl by fxc at build time.
#include "gpu/shaders/kFullscreenVs.h"

namespace mvp::gpu::d3d11 {
namespace {

using Microsoft::WRL::ComPtr;

std::wstring Widen(const std::string& ascii) { return {ascii.begin(), ascii.end()}; }

ComPtr<IDXGIAdapter1> AdapterOf(const std::string& display) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;
    const std::wstring name = Widen(display);
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(output->GetDesc(&desc)) && name == desc.DeviceName) return adapter;
        }
    }
    return nullptr;
}

}  // namespace

ComPtr<ID3D11Device> CreateDeviceForDisplay(const std::string& display) {
    const ComPtr<IDXGIAdapter1> adapter = AdapterOf(display);
    if (!adapter) {
        SPDLOG_WARN("D3D11: no adapter drives display '{}'", display);
        return nullptr;
    }
    ComPtr<ID3D11Device> device;
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    HRESULT hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, nullptr, 0,
                                   D3D11_SDK_VERSION, &device, nullptr, nullptr);
    if (FAILED(hr)) {  // No video support: still good for reading the desktop
        hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr);
    }
    if (FAILED(hr)) {
        SPDLOG_WARN("D3D11: creating a device for '{}' failed ({:#010x})", display, static_cast<unsigned long>(hr));
        return nullptr;
    }
    return device;
}

AVBufferRefPtr CreateRenderFramePool(AVBufferRef* device_ref, AVPixelFormat sw_format, int width, int height) {
    AVBufferRefPtr pool(av_hwframe_ctx_alloc(device_ref));
    if (!pool) {
        return nullptr;
    }
    auto* frames = reinterpret_cast<AVHWFramesContext*>(pool->data);
    frames->format = AV_PIX_FMT_D3D11;
    frames->sw_format = sw_format;
    frames->width = width;
    frames->height = height;
    frames->initial_pool_size = 0;  // Individual textures, recycled by reference count
    static_cast<AVD3D11VAFramesContext*>(frames->hwctx)->BindFlags =
        D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (av_hwframe_ctx_init(pool.get()) < 0) {
        SPDLOG_ERROR("D3D11: frame pool {}x{} init failed", width, height);
        return nullptr;
    }
    return pool;
}

std::unique_ptr<FullscreenPass> FullscreenPass::Create(ID3D11Device* device, const void* pixel_shader,
                                                       size_t pixel_shader_size, size_t constants_size) {
    std::unique_ptr<FullscreenPass> pass(new FullscreenPass());
    D3D11_BUFFER_DESC constants{};
    constants.Usage = D3D11_USAGE_DEFAULT;
    constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    constants.ByteWidth = static_cast<UINT>(constants_size);

    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;

    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;

    if (FAILED(device->CreateVertexShader(kFullscreenVs, sizeof(kFullscreenVs), nullptr, &pass->vertex_shader_)) ||
        FAILED(device->CreatePixelShader(pixel_shader, pixel_shader_size, nullptr, &pass->pixel_shader_)) ||
        FAILED(device->CreateBuffer(&constants, nullptr, &pass->constants_)) ||
        FAILED(device->CreateSamplerState(&sampler, &pass->sampler_)) ||
        FAILED(device->CreateRasterizerState(&raster, &pass->rasterizer_))) {
        SPDLOG_ERROR("D3D11: creating a render pass failed");
        return nullptr;
    }
    return pass;
}

void FullscreenPass::Draw(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, UINT width, UINT height,
                          std::initializer_list<ID3D11ShaderResourceView*> sources, const void* constants) {
    const D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
    context->UpdateSubresource(constants_.Get(), 0, nullptr, constants, 0, 0);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vertex_shader_.Get(), nullptr, 0);
    context->PSSetShader(pixel_shader_.Get(), nullptr, 0);
    context->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    context->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    context->RSSetState(rasterizer_.Get());
    context->RSSetViewports(1, &viewport);
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    context->OMSetDepthStencilState(nullptr, 0);
    context->OMSetRenderTargets(1, &target, nullptr);
    context->PSSetShaderResources(0, static_cast<UINT>(sources.size()), sources.begin());
    context->Draw(3, 0);

    // A frame is the target of one pass and the source of the next: never both.
    ID3D11ShaderResourceView* none[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
    context->PSSetShaderResources(0, static_cast<UINT>(sources.size()), none);
    context->OMSetRenderTargets(0, nullptr, nullptr);
}

}  // namespace mvp::gpu::d3d11