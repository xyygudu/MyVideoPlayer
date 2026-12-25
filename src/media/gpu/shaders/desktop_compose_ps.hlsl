// The recorded picture: the desktop converted to SDR, the click halo and the
// mouse cursor (capture/win/gpu_screen_source.cc).

cbuffer ComposeConstants : register(b0) {
    int2 cursor_origin;  // Top-left of the cursor image
    int2 cursor_size;    // 0: no cursor
    int2 halo_center;
    float halo_radius;
    float halo_alpha;    // 0: no halo
    float3 halo_color;
    float sdr_white;     // Linear value of SDR white on an HDR desktop; 0: the desktop is 8-bit sRGB
};

Texture2D<float4> desktop : register(t0);
Texture2D<float4> cursor_on_black : register(t1);
Texture2D<float4> cursor_on_white : register(t2);

struct VsOutput {
    float4 position : SV_Position;
};

// SDR content keeps its exact code values; HDR highlights clip to white.
float3 HdrToSrgb(float3 scene) {
    float3 c = saturate(scene / sdr_white);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

float4 PSMain(VsOutput input) : SV_Target {
    int2 pixel = int2(input.position.xy);
    float3 color = desktop.Load(int3(pixel, 0)).rgb;
    if (sdr_white > 0.0) {
        color = HdrToSrgb(color);
    }
    if (halo_alpha > 0.0) {
        float coverage = saturate(halo_radius + 0.5 - distance(float2(pixel), float2(halo_center)));
        color = lerp(color, halo_color, halo_alpha * coverage);
    }
    int2 on_cursor = pixel - cursor_origin;
    if (all(on_cursor >= 0) && all(on_cursor < cursor_size)) {
        // Every way GDI draws a cursor (alpha, mask, inversion) is linear in
        // the background, so its results on black and white give all others.
        color = lerp(cursor_on_black.Load(int3(on_cursor, 0)).rgb, cursor_on_white.Load(int3(on_cursor, 0)).rgb,
                     color);
    }
    return float4(color, 1.0);
}