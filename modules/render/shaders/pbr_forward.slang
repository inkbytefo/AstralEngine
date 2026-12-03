// Multi-scattering GGX PBR + Clearcoat + Normal Map + IBL + GTAO + Soft Shadows Forward+ (ADR-008).
#include "pbr_common.slang"

struct PbrPush {
    uint frame_buf_idx;
    uint instance_idx;
};
[[vk::push_constant]] PbrPush pc;

struct VsIn {
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : TEXCOORD0;
};

struct VsOut {
    float4 clip_pos : SV_Position;
    float3 world_pos : POSITION;
    float3 world_normal : NORMAL;
    float4 world_tangent : TANGENT;
    float2 uv : TEXCOORD0;
    nointerpolation uint material_idx : TEXCOORD1;
};

[shader("vertex")]
VsOut vs_pbr(VsIn input) {
    GpuFrameData f = load_frame_data(pc.frame_buf_idx);
    GpuDrawInstance inst = load_instance(f.extra_indices.x, pc.instance_idx);
    float4 world_pos = mul(inst.world, float4(input.pos, 1.0));
    float3 wn = normalize(mul(inst.normal_mat, float4(input.normal, 0.0)).xyz);
    float3 wt = normalize(mul(inst.world, float4(input.tangent.xyz, 0.0)).xyz);
    VsOut o;
    o.clip_pos = mul(f.view_proj, world_pos);
    o.world_pos = world_pos.xyz;
    o.world_normal = wn;
    o.world_tangent = float4(wt, input.tangent.w);
    o.uv = input.uv;
    o.material_idx = inst.meta.x;
    return o;
}

float eval_light_shadow(GpuFrameData f, GpuLight light, float3 world_pos, float3 world_n,
                        float view_dist, float2 pixel_pos) {
    int start = int(light.spot_shadow.z);
    int count = int(light.spot_shadow.w);
    if (start < 0 || count <= 0) {
        return 1.0;
    }
    uint chosen = uint(start);
    if (count > 1) {
        for (int c = 0; c < count; ++c) {
            GpuShadowTile t = load_shadow_tile(f.buffer_indices.w, uint(start + c));
            if (view_dist <= t.bias_split.z || c == count - 1) {
                chosen = uint(start + c);
                break;
            }
        }
    }
    GpuShadowTile tile = load_shadow_tile(f.buffer_indices.w, chosen);
    return sample_shadow_tile_pcf(f, tile, world_pos, world_n, pixel_pos);
}

float3 eval_direct_brdf(float3 n, float3 v, float3 l, float3 base_color, float metallic,
                        float roughness, float3 f0, float3 energy_comp,
                        float clearcoat, float cc_roughness) {
    float ndotl = max(dot(n, l), 0.0);
    if (ndotl <= 1e-5) {
        return float3(0.0, 0.0, 0.0);
    }
    float ndotv = max(dot(n, v), 1e-4);
    float3 h = normalize(v + l);
    float ndoth = max(dot(n, h), 0.0);
    float vdoth = max(dot(v, h), 0.0);

    float a = max(roughness * roughness, 0.002);
    float a2 = a * a;
    float d = d_ggx(ndoth, a2);
    float vis = v_smith_ggx_correlated(ndotv, ndotl, a2);
    float3 f = f_schlick(vdoth, f0);
    float3 spec = (d * vis) * f * energy_comp;
    float3 kd = (1.0 - f) * (1.0 - metallic);
    float3 diff = kd * base_color * kInvPi;
    float3 color = (diff + spec) * ndotl;

    if (clearcoat > 0.001) {
        float ca = max(cc_roughness * cc_roughness, 0.004);
        float ca2 = ca * ca;
        float cd = d_ggx(ndoth, ca2);
        float cv = v_smith_ggx_correlated(ndotv, ndotl, ca2);
        float cf = f_schlick_scalar(vdoth, 0.04) * clearcoat;
        color = color * (1.0 - cf) + float3(cd * cv * cf * ndotl);
    }
    return color;
}

[shader("fragment")]
float4 fs_pbr(VsOut input, bool is_front_face : SV_IsFrontFace) : SV_Target {
    GpuFrameData f = load_frame_data(pc.frame_buf_idx);
    GpuMaterial mat = load_material(f.buffer_indices.y, input.material_idx);
    SamplerState rsamp = g_samplers[NonUniformResourceIndex(f.ibl_spec_4_aux.w)];
    SamplerState csamp = g_samplers[NonUniformResourceIndex(f.ibl_indices_0.w)];

    float4 base_col = mat.base_color;
    if (mat.tex_indices_0.x != kInvalidIdx) {
        base_col *= g_textures[NonUniformResourceIndex(mat.tex_indices_0.x)].Sample(rsamp, input.uv);
    }
    if ((uint(mat.misc_params.z) & 2u) != 0u && base_col.a < mat.misc_params.y) {
        discard;
    }

    float metallic = mat.pbr_params.x;
    float roughness = mat.pbr_params.y;
    if (mat.tex_indices_0.z != kInvalidIdx) {
        float4 mr = g_textures[NonUniformResourceIndex(mat.tex_indices_0.z)].Sample(rsamp, input.uv);
        roughness *= mr.g;
        metallic *= mr.b;
    }
    roughness = clamp(roughness, 0.04, 1.0);
    metallic = clamp(metallic, 0.0, 1.0);

    float3 geom_n = normalize(input.world_normal);
    if (!is_front_face) {
        geom_n = -geom_n;
    }
    float3 n = geom_n;
    if (mat.tex_indices_0.y != kInvalidIdx) {
        float3 tn = g_textures[NonUniformResourceIndex(mat.tex_indices_0.y)].Sample(rsamp, input.uv).xyz * 2.0 - 1.0;
        float3 t_raw = input.world_tangent.xyz - geom_n * dot(geom_n, input.world_tangent.xyz);
        if (dot(t_raw, t_raw) > 1e-8) {
            float3 t = normalize(t_raw);
            float3 b = cross(geom_n, t) * input.world_tangent.w;
            n = normalize(t * tn.x + b * tn.y + geom_n * tn.z);
        }
    }

    float3 v = normalize(f.camera_pos_near.xyz - input.world_pos);
    float ndotv = max(dot(n, v), 1e-4);
    float ior = max(mat.misc_params.x, 1.0);
    float dielec_f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
    float3 f0 = lerp(float3(dielec_f0, dielec_f0, dielec_f0), base_col.rgb, metallic);

    float2 dfg = g_textures[NonUniformResourceIndex(f.ibl_indices_0.x)].SampleLevel(
                     csamp, float2(ndotv, roughness), 0.0).rg;
    // Multi-scattering GGX energy compensation (Fdez-Aguera / Filament).
    float3 energy_comp = 1.0 + f0 * (1.0 / max(dfg.x + dfg.y, 1e-4) - 1.0);

    float clearcoat = saturate(mat.pbr_params.z);
    float cc_roughness = clamp(mat.pbr_params.w, 0.04, 1.0);
    float view_dist = length(f.camera_pos_near.xyz - input.world_pos);

    float3 lo = float3(0.0, 0.0, 0.0);
    uint light_count = f.counts.x;
    for (uint li = 0u; li < light_count; ++li) {
        GpuLight light = load_light(f.buffer_indices.z, li);
        uint ltype = uint(light.pos_type.w + 0.5);
        float3 l = float3(0.0, 1.0, 0.0);
        float atten = 1.0;

        if (ltype == 0u) {
            l = normalize(-light.dir_range.xyz);
        } else {
            float3 to_l = light.pos_type.xyz - input.world_pos;
            float d2 = max(dot(to_l, to_l), 1e-4);
            float d = sqrt(d2);
            l = to_l / d;
            atten = 1.0 / d2;
            if (light.dir_range.w > 0.0) {
                float range = max(light.dir_range.w, 0.01);
                float r2 = d2 / (range * range);
                float win = saturate(1.0 - r2 * r2);
                atten *= win * win;
            }
            if (ltype == 2u) {
                float cos_a = dot(-l, normalize(light.dir_range.xyz));
                float spot = saturate((cos_a - light.spot_shadow.y) /
                                      max(light.spot_shadow.x - light.spot_shadow.y, 1e-4));
                atten *= spot * spot;
            }
        }
        if (atten <= 1e-6) {
            continue;
        }
        float shadow = ((uint(f.ground_color_flags.w) & 1u) != 0u)
                           ? eval_light_shadow(f, light, input.world_pos, geom_n, view_dist, input.clip_pos.xy)
                           : 1.0;
        float3 radiance = light.color_intensity.rgb * (light.color_intensity.w * atten * shadow);
        lo += eval_direct_brdf(n, v, l, base_col.rgb, metallic, roughness, f0, energy_comp,
                               clearcoat, cc_roughness) * radiance;
    }

    // IBL + GTAO (multi-bounce).
    float ao = 1.0;
    if (mat.tex_indices_0.w != kInvalidIdx) {
        ao *= g_textures[NonUniformResourceIndex(mat.tex_indices_0.w)].Sample(rsamp, input.uv).r;
    }
    if (f.ibl_spec_4_aux.z != kInvalidIdx && (uint(f.ground_color_flags.w) & 2u) != 0u) {
        float2 screen_uv = input.clip_pos.xy / max(f.viewport_far_time.xy, float2(1.0, 1.0));
        ao *= g_textures[NonUniformResourceIndex(f.ibl_spec_4_aux.z)].SampleLevel(csamp, screen_uv, 0.0).r;
    }

    float3 ibl = float3(0.0, 0.0, 0.0);
    if ((uint(f.ground_color_flags.w) & 4u) != 0u && f.ibl_indices_0.y != kInvalidIdx) {
        float3 irradiance = g_textures[NonUniformResourceIndex(f.ibl_indices_0.y)].SampleLevel(
                                csamp, dir_to_oct_uv(n), 0.0).rgb;
        float3 r = reflect(-v, n);
        float3 prefiltered = sample_ibl_specular(f, r, roughness);

        float3 k_s = f0 * dfg.x + dfg.y;
        float3 k_d = (1.0 - k_s) * (1.0 - metallic);
        float3 diff_ibl = k_d * base_col.rgb * irradiance * gtao_multi_bounce(ao, base_col.rgb);
        float spec_ao = saturate(pow(ndotv + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao);
        float3 spec_ibl = prefiltered * (f0 * dfg.x + dfg.y) * energy_comp * spec_ao;
        ibl = diff_ibl + spec_ibl;

        if (clearcoat > 0.001) {
            float3 cc_r = reflect(-v, geom_n);
            float3 cc_pref = sample_ibl_specular(f, cc_r, cc_roughness);
            float cc_f = f_schlick_scalar(max(dot(geom_n, v), 0.0), 0.04) * clearcoat;
            ibl = ibl * (1.0 - cc_f) + cc_pref * (cc_f * spec_ao);
        }
    }

    float3 emissive = mat.emissive_strength.rgb * mat.emissive_strength.w;
    if (mat.tex_indices_1.x != kInvalidIdx) {
        emissive *= g_textures[NonUniformResourceIndex(mat.tex_indices_1.x)].Sample(rsamp, input.uv).rgb;
    }

    return float4(lo + ibl + emissive, base_col.a);
}
