// Reverse-Z (depth == 0.0) fullscreen skybox pass.
#include "pbr_common.slang"

struct SkyPush {
    uint frame_buf_idx;
};
[[vk::push_constant]] SkyPush pc;

struct VsOut {
    float4 clip_pos : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VsOut vs_skybox(uint vid : SV_VertexID) {
    float2 pos = float2((vid == 1u) ? 3.0 : -1.0, (vid == 2u) ? 3.0 : -1.0);
    VsOut o;
    o.clip_pos = float4(pos, 0.0, 1.0); // Reverse-Z far plane = 0.0
    o.uv = pos * 0.5 + 0.5;
    return o;
}

[shader("fragment")]
float4 fs_skybox(VsOut input) : SV_Target {
    GpuFrameData f = load_frame_data(pc.frame_buf_idx);
    float2 ndc = input.uv * 2.0 - 1.0;
    float4 world_far = mul(f.inv_view_proj, float4(ndc, 0.0, 1.0));
    float3 dir = normalize(world_far.xyz / max(abs(world_far.w), 1e-6) - f.camera_pos_near.xyz);
    float3 col = sample_env_radiance(dir, f.ibl_indices_0.z, f.ibl_indices_0.w,
                                     f.sky_zenith_int.rgb, f.sky_horizon_rot.rgb,
                                     f.ground_color_flags.rgb, f.sky_zenith_int.w,
                                     f.sky_horizon_rot.w);
    return float4(col, 1.0);
}
