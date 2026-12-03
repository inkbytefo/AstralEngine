// Depth-only Reverse-Z shadow caster pass into ShadowAtlas tiles.
#include "pbr_common.slang"

struct ShadowPush {
    uint shadow_buf_idx;
    uint instance_buf_idx;
    uint tile_idx;
    uint instance_idx;
};
[[vk::push_constant]] ShadowPush pc;

struct VsIn {
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
float4 vs_shadow(VsIn input) : SV_Position {
    GpuShadowTile tile = load_shadow_tile(pc.shadow_buf_idx, pc.tile_idx);
    GpuDrawInstance inst = load_instance(pc.instance_buf_idx, pc.instance_idx);
    float4 world_pos = mul(inst.world, float4(input.pos, 1.0));
    return mul(tile.light_view_proj, world_pos);
}
