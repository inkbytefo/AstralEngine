// Compute IBL prefiltering: BRDF split-sum LUT, octahedral diffuse irradiance, and GGX specular mip chain.
#include "pbr_common.slang"

struct IblPush {
    uint dst_rw_tex;
    uint hdri_tex;
    uint linear_clamp_samp;
    uint width;
    uint height;
    float roughness;
    float intensity;
    float rotation_rad;
    float4 sky_zenith;
    float4 sky_horizon;
    float4 ground_color;
};
[[vk::push_constant]] IblPush pc;

float radical_inverse_vdc(uint bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10;
}

float2 hammersley(uint i, uint n) {
    return float2(float(i) / float(n), radical_inverse_vdc(i));
}

float3 importance_sample_ggx(float2 xi, float3 n, float roughness) {
    float a = roughness * roughness;
    float phi = 2.0 * kPi * xi.x;
    float cos_theta = sqrt((1.0 - xi.y) / (1.0 + (a * a - 1.0) * xi.y));
    float sin_theta = sqrt(max(1.0 - cos_theta * cos_theta, 0.0));
    float3 h = float3(cos(phi) * sin_theta, sin(phi) * sin_theta, cos_theta);
    float3 up = abs(n.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    float3 tangent = normalize(cross(up, n));
    float3 bitangent = cross(n, tangent);
    return normalize(tangent * h.x + bitangent * h.y + n * h.z);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_brdf_lut(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pc.width || tid.y >= pc.height) {
        return;
    }
    float ndotv = max((float(tid.x) + 0.5) / float(pc.width), 1e-4);
    float roughness = max((float(tid.y) + 0.5) / float(pc.height), 1e-4);
    float3 v = float3(sqrt(max(1.0 - ndotv * ndotv, 0.0)), 0.0, ndotv);
    float3 n = float3(0.0, 0.0, 1.0);
    float a = roughness * roughness;
    float a2 = a * a;

    float scale = 0.0;
    float bias = 0.0;
    static const uint kSamples = 128u;
    for (uint i = 0u; i < kSamples; ++i) {
        float2 xi = hammersley(i, kSamples);
        float3 h = importance_sample_ggx(xi, n, roughness);
        float3 l = normalize(2.0 * dot(v, h) * h - v);
        float ndotl = max(l.z, 0.0);
        float ndoth = max(h.z, 0.0);
        float vdoth = max(dot(v, h), 0.0);
        if (ndotl > 0.0) {
            float vis = v_smith_ggx_correlated(ndotv, ndotl, a2);
            float g_vis = (4.0 * vis * vdoth * ndotl) / max(ndoth, 1e-5);
            float fc = pow(1.0 - vdoth, 5.0);
            scale += (1.0 - fc) * g_vis;
            bias += fc * g_vis;
        }
    }
    scale /= float(kSamples);
    bias /= float(kSamples);
    g_rw_textures[NonUniformResourceIndex(pc.dst_rw_tex)][tid.xy] = float4(scale, bias, 0.0, 1.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_ibl_irradiance(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pc.width || tid.y >= pc.height) {
        return;
    }
    float2 uv = (float2(tid.xy) + 0.5) / float2(pc.width, pc.height);
    float3 n = oct_uv_to_dir(uv);
    float3 up = abs(n.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 right = normalize(cross(up, n));
    up = cross(n, right);

    float3 sum = float3(0.0, 0.0, 0.0);
    static const uint kSamples = 128u;
    for (uint i = 0u; i < kSamples; ++i) {
        float2 xi = hammersley(i, kSamples);
        float phi = 2.0 * kPi * xi.x;
        float cos_theta = sqrt(1.0 - xi.y);
        float sin_theta = sqrt(xi.y);
        float3 l = normalize(right * (cos(phi) * sin_theta) + up * (sin(phi) * sin_theta) + n * cos_theta);
        sum += sample_env_radiance(l, pc.hdri_tex, pc.linear_clamp_samp, pc.sky_zenith.rgb,
                                   pc.sky_horizon.rgb, pc.ground_color.rgb, pc.intensity, pc.rotation_rad);
    }
    float3 irradiance = sum / float(kSamples);
    g_rw_textures[NonUniformResourceIndex(pc.dst_rw_tex)][tid.xy] = float4(irradiance, 1.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_ibl_specular(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pc.width || tid.y >= pc.height) {
        return;
    }
    float2 uv = (float2(tid.xy) + 0.5) / float2(pc.width, pc.height);
    float3 n = oct_uv_to_dir(uv);
    float3 v = n;
    float r_clamped = max(pc.roughness, 0.02);

    float3 prefiltered = float3(0.0, 0.0, 0.0);
    float total_weight = 0.0;
    static const uint kSamples = 64u;
    for (uint i = 0u; i < kSamples; ++i) {
        float2 xi = hammersley(i, kSamples);
        float3 h = importance_sample_ggx(xi, n, r_clamped);
        float3 l = normalize(2.0 * dot(v, h) * h - v);
        float ndotl = max(dot(n, l), 0.0);
        if (ndotl > 0.0) {
            float3 rad = sample_env_radiance(l, pc.hdri_tex, pc.linear_clamp_samp, pc.sky_zenith.rgb,
                                             pc.sky_horizon.rgb, pc.ground_color.rgb, pc.intensity,
                                             pc.rotation_rad);
            prefiltered += rad * ndotl;
            total_weight += ndotl;
        }
    }
    prefiltered = prefiltered / max(total_weight, 1e-4);
    g_rw_textures[NonUniformResourceIndex(pc.dst_rw_tex)][tid.xy] = float4(prefiltered, 1.0);
}
