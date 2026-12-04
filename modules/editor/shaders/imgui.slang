// Isolated Dear ImGui 2D UI shader using Astral::Rhi bindless textures & samplers (ADR-013).

[[vk::binding(0, 0)]] Texture2D g_textures[];
[[vk::binding(0, 3)]] SamplerState g_samplers[];

static const uint kInvalidIdx = 0xFFFFFFFFu;

struct ImGuiPush {
    float2 scale;
    float2 translate;
    uint tex_idx;
    uint samp_idx;
    uint is_srgb_target;
    uint _pad;
};
[[vk::push_constant]] ImGuiPush pc;

struct VsIn {
    float2 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 col : COLOR0;
};

struct VsOut {
    float4 clip_pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 col : COLOR0;
};

float3 srgb_to_linear(float3 c) {
    float3 lo = c / 12.92;
    float3 hi = pow(max((c + 0.055) / 1.055, 0.0), 2.4);
    return select(c <= 0.04045, lo, hi);
}

[shader("vertex")]
VsOut vs_imgui(VsIn input) {
    VsOut o;
    o.clip_pos = float4(input.pos * pc.scale + pc.translate, 0.0, 1.0);
    o.uv = input.uv;
    o.col = input.col;
    return o;
}

[shader("fragment")]
float4 fs_imgui(VsOut input) : SV_Target {
    float4 texel = float4(1.0, 1.0, 1.0, 1.0);
    if (pc.tex_idx != kInvalidIdx && pc.samp_idx != kInvalidIdx) {
        SamplerState samp = g_samplers[NonUniformResourceIndex(pc.samp_idx)];
        texel = g_textures[NonUniformResourceIndex(pc.tex_idx)].SampleLevel(samp, input.uv, 0.0);
    }
    float4 col = input.col;
    if (pc.is_srgb_target != 0u) {
        col.rgb = srgb_to_linear(col.rgb);
        texel.rgb = srgb_to_linear(texel.rgb);
    }
    return texel * col;
}
