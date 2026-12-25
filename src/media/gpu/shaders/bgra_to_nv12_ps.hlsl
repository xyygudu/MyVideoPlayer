// Gamma-encoded full-range BGRA to limited-range BT.709 NV12, one entry point
// per output plane (gpu/d3d11_bgra_converter.cc).

cbuffer ConvertConstants : register(b0) {
    float2 texel;  // 1 / source size
    float2 convert_padding;
};

Texture2D<float4> bgra : register(t0);
SamplerState linear_clamp : register(s0);

struct VsOutput {
    float4 position : SV_Position;
};

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

float PSLuma(VsOutput input) : SV_Target {
    float3 rgb = bgra.Load(int3(input.position.xy, 0)).rgb;
    return (16.0 + 219.0 * dot(rgb, kLuma)) / 255.0;
}

// H.264's default chroma siting: level with the left luma column, halfway
// between two rows. Two bilinear taps on texel edges weigh the columns
// 1:2:1 and average the rows.
float2 PSChroma(VsOutput input) : SV_Target {
    float2 corner = floor(input.position.xy) * 2.0;
    float3 rgb = 0.5 * (bgra.SampleLevel(linear_clamp, (corner + float2(0.0, 1.0)) * texel, 0).rgb +
                        bgra.SampleLevel(linear_clamp, (corner + float2(1.0, 1.0)) * texel, 0).rgb);
    float y = dot(rgb, kLuma);
    float2 chroma = float2((rgb.b - y) / 1.8556, (rgb.r - y) / 1.5748);
    return (128.0 + 224.0 * chroma) / 255.0;
}