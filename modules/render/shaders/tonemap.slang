// Fullscreen HDR Tonemap & Grade Pass: Exposure + Bloom + AgX / ACES / Khronos PBR Neutral + sRGB + Dither.
#include "pbr_common.slang"

struct TonemapPush {
    uint hdr_tex;
    uint bloom_tex;
    uint linear_clamp_samp;
    uint tonemap_mode;       // 0 = AgX, 1 = ACES, 2 = Khronos PBR Neutral
    float exposure_scale;
    float bloom_intensity;
    uint apply_srgb_oetf;
    uint _pad;
};
[[vk::push_constant]] TonemapPush pc;

struct VsOut {
    float4 clip_pos : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VsOut vs_fullscreen(uint vid : SV_VertexID) {
    float2 pos = float2((vid == 1u) ? 3.0 : -1.0, (vid == 2u) ? 3.0 : -1.0);
    VsOut o;
    o.clip_pos = float4(pos, 0.0, 1.0);
    o.uv = pos * 0.5 + 0.5;
    return o;
}

// Troy Sobotka / Filament AgX sigmoid tonemapper (natural highlight desaturation).
float3 agx_default_contrast_approx(float3 x) {
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return +15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 +
           0.1191 * x - 0.00232;
}

float3 tonemap_agx(float3 val) {
    static const float3x3 kAgxInset = float3x3(
        0.842479062253094, 0.0784335999999992, 0.0792237451477643,
        0.0423282422610123, 0.878468636469772, 0.0791661274605434,
        0.0423756549057051, 0.0784336, 0.879142973793104);
    static const float3x3 kAgxOutset = float3x3(
        1.19687900512017, -0.0980208811401368, -0.0990297440797205,
        -0.0528968517574562, 1.15190312990417, -0.0989611768448433,
        -0.0529716355144438, -0.0980434501171241, 1.15107367264116);
    float3 v = mul(kAgxInset, max(val, 1e-6));
    v = clamp(log2(v), -12.47393, 4.026069);
    v = (v - (-12.47393)) / (4.026069 - (-12.47393));
    v = agx_default_contrast_approx(v);
    v = mul(kAgxOutset, v);
    return pow(saturate(v), 2.2);
}

float3 tonemap_aces(float3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

// Khronos PBR Neutral tone mapper (exact 1:1 hue/albedo fidelity in midtones).
float3 tonemap_pbr_neutral(float3 color) {
    const float start_compression = 0.8 - 0.04;
    const float desaturation = 0.15;
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    color -= offset;
    float peak = max(color.r, max(color.g, color.b));
    if (peak < start_compression) {
        return saturate(color);
    }
    const float d = 1.0 - start_compression;
    float new_peak = 1.0 - d * d / (peak + d - start_compression);
    color *= new_peak / max(peak, 1e-6);
    float g = 1.0 - 1.0 / (desaturation * (peak - new_peak) + 1.0);
    return saturate(lerp(color, float3(new_peak, new_peak, new_peak), g));
}

float3 linear_to_srgb(float3 c) {
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055;
    return select(c <= 0.0031308, lo, hi);
}

[shader("fragment")]
float4 fs_tonemap(VsOut input) : SV_Target {
    SamplerState samp = g_samplers[NonUniformResourceIndex(pc.linear_clamp_samp)];
    float3 hdr = g_textures[NonUniformResourceIndex(pc.hdr_tex)].SampleLevel(samp, input.uv, 0.0).rgb;
    if (pc.bloom_tex != kInvalidIdx && pc.bloom_intensity > 0.0) {
        float3 bloom = g_textures[NonUniformResourceIndex(pc.bloom_tex)].SampleLevel(samp, input.uv, 0.0).rgb;
        hdr += bloom * pc.bloom_intensity;
    }
    hdr = max(hdr * pc.exposure_scale, 0.0);

    float3 ldr;
    if (pc.tonemap_mode == 1u) {
        ldr = tonemap_aces(hdr);
    } else if (pc.tonemap_mode == 2u) {
        ldr = tonemap_pbr_neutral(hdr);
    } else {
        ldr = tonemap_agx(hdr);
    }

    if (pc.apply_srgb_oetf != 0u) {
        ldr = linear_to_srgb(ldr);
    }
    // Triangular IGN dither to eliminate 8-bit gradient banding.
    float dither = (ign_hash(input.clip_pos.xy) - 0.5) / 255.0;
    return float4(saturate(ldr + dither), 1.0);
}
