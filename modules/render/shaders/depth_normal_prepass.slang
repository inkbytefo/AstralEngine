// Reverse-Z Depth + View-space Normal/Roughness Prepass with AlphaMode::Mask support (ADR-008).
#include "pbr_common.slang"

struct PrepassPush {
    uint frame_buf_idx;
    uint instance_idx;
};
[[vk::push_constant]] PrepassPush pc;

struct VsIn {
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : TEXCOORD0;
};

struct VsOut {
    float4 clip_pos : SV_Position;
    float3 view_normal : NORMAL;
    float2 uv : TEXCOORD0;
    nointerpolation uint material_idx : TEXCOORD1;
};

[shader("vertex")]
VsOut vs_prepass(VsIn input) {
    GpuFrameData f = load_frame_data(pc.frame_buf_idx);
    GpuDrawInstance inst = load_instance(f.extra_indices.x, pc.instance_idx);
    float4 world_pos = mul(inst.world, float4(input.pos, 1.0));
    float3 world_n = normalize(mul(inst.normal_mat, float4(input.normal, 0.0)).xyz);
    VsOut o;
    o.clip_pos = mul(f.view_proj, world_pos);
    o.view_normal = normalize(mul(f.view, float4(world_n, 0.0)).xyz);
    o.uv = input.uv;
    o.material_idx = inst.meta.x;
    return o;
}

[shader("fragment")]
float4 fs_prepass(VsOut input, bool is_front_face : SV_IsFrontFace) : SV_Target {
    GpuFrameData f = load_frame_data(pc.frame_buf_idx);
    GpuMaterial mat = load_material(f.buffer_indices.y, input.material_idx);
    if ((uint(mat.misc_params.z) & 2u) != 0u) {
        float alpha = mat.base_color.a;
        if (mat.tex_indices_0.x != kInvalidIdx) {
            SamplerState rsamp = g_samplers[NonUniformResourceIndex(f.ibl_spec_4_aux.w)];
            alpha *= g_textures[NonUniformResourceIndex(mat.tex_indices_0.x)].Sample(rsamp, input.uv).a;
        }
        if (alpha < mat.misc_params.y) {
            discard;
        }
    }
    float3 vn = normalize(input.view_normal);
    if (!is_front_face) {
        vn = -vn;
    }
    return float4(vn * 0.5 + 0.5, mat.pbr_params.y);
}
