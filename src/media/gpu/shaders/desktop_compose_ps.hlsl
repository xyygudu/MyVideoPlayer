// The recorded frame: the captured picture (a part of the desktop, or a
// window) placed in it and converted to SDR, the click halo and the mouse
// cursor (capture/win/gpu_screen_source.cc).
// The constants are mirrored by ComposeConstants (capture/win/desktop_compose.h).

cbuffer ComposeConstants : register(b0) {
    int2 cursor_origin;  // Top-left of the cursor image
    int2 cursor_size;    // 0: no cursor
    int2 halo_center;
    float halo_radius;
    float halo_alpha;    // 0: no halo
    float3 halo_color;
    float sdr_white;     // Linear value of SDR white in an HDR picture; 0: the picture is 8-bit sRGB
    float2 picture_origin;  // Where the picture starts in the frame; black around it
    float2 picture_size;    // Pixels of the picture
    float picture_scale;    // Pixels of the picture per pixel of the frame
    float highlight_peak;   // Brightest highlight to tell apart, in units of SDR white; 0: clip at SDR white
    float2 compose_padding;
};

Texture2D<float4> picture : register(t0);
Texture2D<float4> cursor_on_black : register(t1);
Texture2D<float4> cursor_on_white : register(t2);
SamplerState linear_clamp : register(s0);

struct VsOutput {
    float4 position : SV_Position;
};

// Makes room for highlights below white: nothing changes up to the knee, and
// from there an extended Reinhard curve, without a kink, takes highlight_peak
// to 1. It follows the largest component, so colors keep their hue.
float3 CompressHighlights(float3 c) {
    static const float kKnee = 0.6;  // sRGB code 203
    float brightest = max(c.r, max(c.g, c.b));
    if (brightest <= kKnee) {
        return c;
    }
    float x = (brightest - kKnee) / (1.0 - kKnee);
    float peak = (highlight_peak - kKnee) / (1.0 - kKnee);
    float compressed = kKnee + (1.0 - kKnee) * x * (1.0 + x / (peak * peak)) / (1.0 + x);
    return c * (compressed / brightest);
}

// SDR content keeps its exact code values, unless highlights are compressed.
float3 HdrToSrgb(float3 scene) {
    float3 c = scene / sdr_white;
    if (highlight_peak > 0.0) {
        c = CompressHighlights(c);
    }
    c = saturate(c);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

float3 ReadPicture(float2 position) {
    float2 p = (position - picture_origin) * picture_scale;
    if (any(p < 0.0) || any(p >= picture_size)) {
        return 0.0;
    }
    if (picture_scale == 1.0) {
        return picture.Load(int3(int2(p), 0)).rgb;
    }
    // Four bilinear taps cover the pixels one output pixel stands for.
    float2 tap = 0.25 * picture_scale;
    float3 sum = picture.SampleLevel(linear_clamp, (p + tap * float2(-1.0, -1.0)) / picture_size, 0).rgb +
                 picture.SampleLevel(linear_clamp, (p + tap * float2(1.0, -1.0)) / picture_size, 0).rgb +
                 picture.SampleLevel(linear_clamp, (p + tap * float2(-1.0, 1.0)) / picture_size, 0).rgb +
                 picture.SampleLevel(linear_clamp, (p + tap * float2(1.0, 1.0)) / picture_size, 0).rgb;
    return 0.25 * sum;
}

float4 PSMain(VsOutput input) : SV_Target {
    int2 pixel = int2(input.position.xy);
    float3 color = ReadPicture(input.position.xy);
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