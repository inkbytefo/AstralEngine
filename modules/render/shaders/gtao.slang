// Horizon-based Ground Truth Ambient Occlusion (GTAO) + depth-aware bilateral denoise (ADR-008).
#include "pbr_common.slang"

struct GtaoPush {
    uint frame_buf_idx;
    uint src_tex;
    uint dst_rw_tex;
    uint width;
    uint height;
    float radius;
    float intensity;
    float _pad;
};
[[vk::push_constant]] GtaoPush pc;

float3 reconstruct_view_pos(GpuFrameData f, float2 uv, float depth) {
    float2 ndc_xy = uv * 2.0 - 1.0;
    float4 clip = float4(ndc_xy, depth, 1.0);
    float4 view = mul(f.inv_proj, clip);
    return view.xyz / max(abs(view.w), 1e-6);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_gtao(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pc.width || tid.y >= pc.height) {
        return;
    }
    GpuFrameData f = load_frame_data(pc.frame_buf_idx);
    float2 inv_res = 1.0 / float2(pc.width, pc.height);
    float2 uv = (float2(tid.xy) + 0.5) * inv_res;
    SamplerState nsamp = g_samplers[NonUniformResourceIndex(f.extra_indices.w)];

    float center_depth = g_textures[NonUniformResourceIndex(f.extra_indices.y)].SampleLevel(nsamp, uv, 0.0).r;
    if (center_depth <= 1e-5) {
        g_rw_textures[NonUniformResourceIndex(pc.dst_rw_tex)][tid.xy] = float4(1.0, 0.0, 0.0, 1.0);
        return;
    }

    float3 vp = reconstruct_view_pos(f, uv, center_depth);
    float3 vn = normalize(g_textures[NonUniformResourceIndex(f.extra_indices.z)].SampleLevel(nsamp, uv, 0.0).xyz * 2.0 - 1.0);
    float3 view_dir = normalize(-vp);

    // Project world radius into screen UV radius based on view-space distance.
    float dist = max(-vp.z, 0.1);
    float screen_radius = clamp((pc.radius * abs(f.proj[1][1]) * 0.5) / dist, 0.004, 0.08);
    float jitter = ign_hash(float2(tid.xy));

    static const int kSlices = 4;
    static const int kSteps = 4;
    float occlusion = 0.0;
    for (int s = 0; s < kSlices; ++s) {
        float angle = (float(s) + jitter) * (kPi / float(kSlices));
        float2 dir_uv = float2(cos(angle), sin(angle));
        float max_h1 = -1.0;
        float max_h2 = -1.0;
        for (int k = 1; k <= kSteps; ++k) {
            float frac_step = (float(k) - 0.35 + 0.35 * jitter) / float(kSteps);
            float2 off = dir_uv * (frac_step * screen_radius);

            float2 uv1 = clamp(uv + off, inv_res, 1.0 - inv_res);
            float d1 = g_textures[NonUniformResourceIndex(f.extra_indices.y)].SampleLevel(nsamp, uv1, 0.0).r;
            if (d1 > 1e-5) {
                float3 diff1 = reconstruct_view_pos(f, uv1, d1) - vp;
                float l1 = length(diff1);
                float falloff1 = saturate(1.0 - (l1 * l1) / max(pc.radius * pc.radius, 1e-4));
                if (l1 > 1e-4) {
                    max_h1 = max(max_h1, lerp(-1.0, dot(diff1 / l1, view_dir), falloff1));
                }
            }

            float2 uv2 = clamp(uv - off, inv_res, 1.0 - inv_res);
            float d2 = g_textures[NonUniformResourceIndex(f.extra_indices.y)].SampleLevel(nsamp, uv2, 0.0).r;
            if (d2 > 1e-5) {
                float3 diff2 = reconstruct_view_pos(f, uv2, d2) - vp;
                float l2 = length(diff2);
                float falloff2 = saturate(1.0 - (l2 * l2) / max(pc.radius * pc.radius, 1e-4));
                if (l2 > 1e-4) {
                    max_h2 = max(max_h2, lerp(-1.0, dot(diff2 / l2, view_dir), falloff2));
                }
            }
        }
        float h1 = acos(clamp(max_h1, -1.0, 1.0));
        float h2 = acos(clamp(max_h2, -1.0, 1.0));
        float slice_ao = 0.25 * (2.0 - cos(2.0 * h1) - cos(2.0 * h2));
        // Modulate lightly by surface normal alignment with view direction.
        float ndotv_w = saturate(dot(vn, view_dir) * 0.5 + 0.5);
        occlusion += saturate(slice_ao) * ndotv_w;
    }

    float visibility = saturate(1.0 - (occlusion / float(kSlices)) * pc.intensity);
    visibility = pow(visibility, 1.15);
    g_rw_textures[NonUniformResourceIndex(pc.dst_rw_tex)][tid.xy] = float4(visibility, center_depth, 0.0, 1.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_gtao_denoise(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pc.width || tid.y >= pc.height) {
        return;
    }
    GpuFrameData f = load_frame_data(pc.frame_buf_idx);
    SamplerState nsamp = g_samplers[NonUniformResourceIndex(f.extra_indices.w)];
    float2 inv_res = 1.0 / float2(pc.width, pc.height);
    float2 uv = (float2(tid.xy) + 0.5) * inv_res;
    Texture2D src = g_textures[NonUniformResourceIndex(pc.src_tex)];

    float2 center = src.SampleLevel(nsamp, uv, 0.0).rg;
    float sum = 0.0;
    float wsum = 0.0;
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            float2 suv = clamp(uv + float2(dx, dy) * inv_res, inv_res * 0.5, 1.0 - inv_res * 0.5);
            float2 s = src.SampleLevel(nsamp, suv, 0.0).rg;
            float spatial = exp(-float(dx * dx + dy * dy) / 4.5);
            float depth_diff = abs(s.y - center.y) * 180.0;
            float edge = exp(-depth_diff * depth_diff);
            float w = spatial * edge;
            sum += s.x * w;
            wsum += w;
        }
    }
    float ao = (wsum > 1e-5) ? (sum / wsum) : center.x;
    g_rw_textures[NonUniformResourceIndex(pc.dst_rw_tex)][tid.xy] = float4(ao, center.y, 0.0, 1.0);
}
