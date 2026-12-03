// Energy-conserving dual-filter Kawase Bloom downsample/upsample pyramid (ADR-008).
#include "pbr_common.slang"

struct BloomPush {
    uint src_tex;
    uint dst_rw_tex;
    uint linear_clamp_samp;
    uint dst_width;
    uint dst_height;
    float threshold;
    float blend_weight;
    uint is_first_pass;
    uint add_tex;
};
[[vk::push_constant]] BloomPush pc;

float3 soft_threshold(float3 c, float thresh) {
    float br = max(c.r, max(c.g, c.b));
    float knee = max(thresh * 0.5, 0.05);
    float soft = clamp(br - thresh + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 1e-5);
    float contrib = max(soft, br - thresh) / max(br, 1e-5);
    return c * max(contrib, 0.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_bloom_downsample(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pc.dst_width || tid.y >= pc.dst_height) {
        return;
    }
    Texture2D src = g_textures[NonUniformResourceIndex(pc.src_tex)];
    SamplerState samp = g_samplers[NonUniformResourceIndex(pc.linear_clamp_samp)];
    float2 inv_dst = 1.0 / float2(pc.dst_width, pc.dst_height);
    float2 uv = (float2(tid.xy) + 0.5) * inv_dst;
    float2 d = inv_dst * 0.5;

    float3 c = src.SampleLevel(samp, uv, 0.0).rgb * 4.0;
    c += src.SampleLevel(samp, uv + float2(-d.x, -d.y), 0.0).rgb;
    c += src.SampleLevel(samp, uv + float2(d.x, -d.y), 0.0).rgb;
    c += src.SampleLevel(samp, uv + float2(-d.x, d.y), 0.0).rgb;
    c += src.SampleLevel(samp, uv + float2(d.x, d.y), 0.0).rgb;
    c *= 0.125;

    if (pc.is_first_pass != 0u) {
        c = soft_threshold(c, pc.threshold);
    }
    g_rw_textures[NonUniformResourceIndex(pc.dst_rw_tex)][tid.xy] = float4(max(c, 0.0), 1.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_bloom_upsample(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pc.dst_width || tid.y >= pc.dst_height) {
        return;
    }
    Texture2D src = g_textures[NonUniformResourceIndex(pc.src_tex)];
    Texture2D base_tex = g_textures[NonUniformResourceIndex(pc.add_tex)];
    SamplerState samp = g_samplers[NonUniformResourceIndex(pc.linear_clamp_samp)];
    float2 inv_dst = 1.0 / float2(pc.dst_width, pc.dst_height);
    float2 uv = (float2(tid.xy) + 0.5) * inv_dst;
    float2 d = inv_dst;

    // 9-tap tent filter upsample.
    float3 up = src.SampleLevel(samp, uv, 0.0).rgb * 4.0;
    up += (src.SampleLevel(samp, uv + float2(-d.x, 0.0), 0.0).rgb +
           src.SampleLevel(samp, uv + float2(d.x, 0.0), 0.0).rgb +
           src.SampleLevel(samp, uv + float2(0.0, -d.y), 0.0).rgb +
           src.SampleLevel(samp, uv + float2(0.0, d.y), 0.0).rgb) * 2.0;
    up += src.SampleLevel(samp, uv + float2(-d.x, -d.y), 0.0).rgb;
    up += src.SampleLevel(samp, uv + float2(d.x, -d.y), 0.0).rgb;
    up += src.SampleLevel(samp, uv + float2(-d.x, d.y), 0.0).rgb;
    up += src.SampleLevel(samp, uv + float2(d.x, d.y), 0.0).rgb;
    up *= (1.0 / 16.0);

    float3 base_c = base_tex.SampleLevel(samp, uv, 0.0).rgb;
    g_rw_textures[NonUniformResourceIndex(pc.dst_rw_tex)][tid.xy] =
        float4(base_c + up * pc.blend_weight, 1.0);
}
