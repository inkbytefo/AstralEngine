// Shared bindless bindings, GPU structures, and PBR / IBL / shadow math (ADR-006 / ADR-008).

[[vk::binding(0, 0)]] Texture2D g_textures[];
[[vk::binding(0, 1)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_rw_textures[];
[[vk::binding(0, 2)]] ByteAddressBuffer g_buffers[];
[[vk::binding(0, 3)]] SamplerState g_samplers[];

static const float kPi = 3.14159265359;
static const float kInvPi = 0.31830988618;
static const uint kInvalidIdx = 0xFFFFFFFFu;

struct GpuFrameData {
    float4x4 view;
    float4x4 proj;
    float4x4 view_proj;
    float4x4 inv_view_proj;
    float4x4 inv_proj;
    float4 camera_pos_near;    // xyz = world pos, w = near
    float4 viewport_far_time;  // xy = (w, h), z = far, w = time
    float4 sky_zenith_int;     // xyz = zenith color, w = ibl intensity
    float4 sky_horizon_rot;    // xyz = horizon color, w = ibl rotation rad
    float4 ground_color_flags; // xyz = ground color, w = flags bitmask
    uint4 counts;              // x = light_count, y = shadow_tile_count, z = material_count, w = has_hdri
    uint4 ibl_indices_0;       // x = brdf_lut, y = irradiance, z = hdri_tex, w = linear_clamp_sampler
    uint4 ibl_spec_0_3;        // specular prefilter octahedral levels 0..3
    uint4 ibl_spec_4_aux;      // x = spec level 4, y = shadow_atlas_tex, z = gtao_tex, w = linear_repeat_sampler
    uint4 buffer_indices;      // x = frame_buf, y = material_buf, z = light_buf, w = shadow_buf
    uint4 extra_indices;       // x = instance_buf, y = depth_tex, z = normal_tex, w = nearest_clamp_sampler
};

struct GpuMaterial {
    float4 base_color;         // rgba
    float4 emissive_strength;  // xyz = emissive color, w = emissive strength
    float4 pbr_params;         // x = metallic, y = roughness, z = clearcoat, w = clearcoat_roughness
    float4 misc_params;        // x = ior, y = alpha_cutoff, z = flags (1=double_sided, 2=alpha_mask), w = pad
    uint4 tex_indices_0;       // x = base_color, y = normal, z = metallic_roughness, w = occlusion
    uint4 tex_indices_1;       // x = emissive, yzw = reserved
};

struct GpuLight {
    float4 pos_type;           // xyz = position, w = type (0=Dir, 1=Point, 2=Spot)
    float4 dir_range;          // xyz = direction (toward scene), w = range
    float4 color_intensity;    // xyz = linear color, w = intensity
    float4 spot_shadow;        // x = cos_inner, y = cos_outer, z = shadow_tile_start (-1=none), w = shadow_tile_count
};

struct GpuShadowTile {
    float4x4 light_view_proj;
    float4 atlas_rect;         // xy = uv offset, zw = uv scale
    float4 bias_split;         // x = depth_bias, y = normal_bias, z = cascade_far_dist, w = texel_size
};

struct GpuDrawInstance {
    float4x4 world;
    float4x4 normal_mat;       // inverse-transpose upper 3x3 stored in 4x4
    uint4 meta;                // x = material_index, yzw = reserved
};

GpuFrameData load_frame_data(uint buf_idx) {
    return g_buffers[NonUniformResourceIndex(buf_idx)].Load<GpuFrameData>(0u);
}

GpuMaterial load_material(uint buf_idx, uint mat_idx) {
    return g_buffers[NonUniformResourceIndex(buf_idx)].Load<GpuMaterial>(mat_idx * sizeof(GpuMaterial));
}

GpuLight load_light(uint buf_idx, uint light_idx) {
    return g_buffers[NonUniformResourceIndex(buf_idx)].Load<GpuLight>(light_idx * sizeof(GpuLight));
}

GpuShadowTile load_shadow_tile(uint buf_idx, uint tile_idx) {
    return g_buffers[NonUniformResourceIndex(buf_idx)].Load<GpuShadowTile>(tile_idx * sizeof(GpuShadowTile));
}

GpuDrawInstance load_instance(uint buf_idx, uint inst_idx) {
    return g_buffers[NonUniformResourceIndex(buf_idx)].Load<GpuDrawInstance>(inst_idx * sizeof(GpuDrawInstance));
}

float2 dir_to_oct_uv(float3 n) {
    float3 v = n / (abs(n.x) + abs(n.y) + abs(n.z) + 1e-7);
    if (v.z < 0.0) {
        float2 s = float2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
        v.xy = (1.0 - abs(v.yx)) * s;
    }
    return v.xy * 0.5 + 0.5;
}

float3 oct_uv_to_dir(float2 uv) {
    float2 f = uv * 2.0 - 1.0;
    float3 n = float3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.x += (n.x >= 0.0) ? -t : t;
    n.y += (n.y >= 0.0) ? -t : t;
    return normalize(n);
}

float2 dir_to_equirect_uv(float3 d, float rot_rad) {
    float c = cos(rot_rad);
    float s = sin(rot_rad);
    float3 r = float3(c * d.x - s * d.z, d.y, s * d.x + c * d.z);
    float phi = atan2(r.z, r.x);
    float theta = acos(clamp(r.y, -1.0, 1.0));
    return float2(phi / (2.0 * kPi) + 0.5, theta / kPi);
}

float3 eval_procedural_sky(float3 dir, float3 zenith, float3 horizon, float3 ground) {
    float y = clamp(dir.y, -1.0, 1.0);
    if (y >= 0.0) {
        float t = pow(y, 0.55);
        return lerp(horizon, zenith, t);
    }
    float g = pow(-y, 0.65);
    return lerp(horizon * 0.55, ground, g);
}

float3 sample_env_radiance(float3 dir, uint hdri_tex, uint clamp_samp,
                           float3 zenith, float3 horizon, float3 ground,
                           float intensity, float rot_rad) {
    if (hdri_tex != kInvalidIdx) {
        float2 uv = dir_to_equirect_uv(normalize(dir), rot_rad);
        return g_textures[NonUniformResourceIndex(hdri_tex)].SampleLevel(
                   g_samplers[NonUniformResourceIndex(clamp_samp)], uv, 0.0).rgb * intensity;
    }
    return eval_procedural_sky(normalize(dir), zenith, horizon, ground) * intensity;
}

float d_ggx(float ndoth, float a2) {
    float denom = (ndoth * ndoth) * (a2 - 1.0) + 1.0;
    return a2 / (kPi * denom * denom + 1e-7);
}

float v_smith_ggx_correlated(float ndotv, float ndotl, float a2) {
    float gv = ndotl * sqrt(ndotv * ndotv * (1.0 - a2) + a2);
    float gl = ndotv * sqrt(ndotl * ndotl * (1.0 - a2) + a2);
    return 0.5 / max(gv + gl, 1e-6);
}

float3 f_schlick(float vdoth, float3 f0) {
    float t = pow(saturate(1.0 - vdoth), 5.0);
    return f0 + (1.0 - f0) * t;
}

float f_schlick_scalar(float vdoth, float f0) {
    return f0 + (1.0 - f0) * pow(saturate(1.0 - vdoth), 5.0);
}

float3 sample_ibl_specular(GpuFrameData f, float3 r, float perceptual_roughness) {
    float lod = clamp(perceptual_roughness, 0.0, 1.0) * 4.0;
    uint lo = min(uint(floor(lod)), 4u);
    uint hi = min(lo + 1u, 4u);
    float frac_lod = frac(lod);
    uint tex_ids[5] = {
        f.ibl_spec_0_3.x, f.ibl_spec_0_3.y, f.ibl_spec_0_3.z, f.ibl_spec_0_3.w, f.ibl_spec_4_aux.x
    };
    float2 uv = dir_to_oct_uv(normalize(r));
    SamplerState samp = g_samplers[NonUniformResourceIndex(f.ibl_indices_0.w)];
    float3 c0 = g_textures[NonUniformResourceIndex(tex_ids[lo])].SampleLevel(samp, uv, 0.0).rgb;
    float3 c1 = g_textures[NonUniformResourceIndex(tex_ids[hi])].SampleLevel(samp, uv, 0.0).rgb;
    return lerp(c0, c1, frac_lod);
}

// Multi-bounce AO approximation (Jimenez et al. / Filament) to preserve colored indirect bounce.
float3 gtao_multi_bounce(float ao, float3 albedo) {
    float3 a = 2.0404 * albedo - 0.3324;
    float3 b = -4.7951 * albedo + 0.6417;
    float3 c = 2.7552 * albedo + 0.6903;
    return max(float3(ao, ao, ao), ((ao * a + b) * ao + c) * ao);
}

float ign_hash(float2 pos) {
    return frac(52.9829189 * frac(dot(pos, float2(0.06711056, 0.00583715))));
}

// Rotated 16-tap Vogel-disk PCF on Reverse-Z D32Sfloat shadow atlas (1=near, 0=far).
float sample_shadow_tile_pcf(GpuFrameData f, GpuShadowTile tile, float3 world_pos, float3 world_n,
                             float2 pixel_pos) {
    if (f.ibl_spec_4_aux.y == kInvalidIdx) {
        return 1.0;
    }
    float3 biased_pos = world_pos + world_n * tile.bias_split.y;
    float4 clip = mul(tile.light_view_proj, float4(biased_pos, 1.0));
    if (clip.w <= 1e-5) {
        return 1.0;
    }
    float3 ndc = clip.xyz / clip.w;
    float2 local_uv = ndc.xy * 0.5 + 0.5;
    if (local_uv.x <= 0.002 || local_uv.x >= 0.998 || local_uv.y <= 0.002 || local_uv.y >= 0.998 ||
        ndc.z <= 0.0 || ndc.z >= 1.0) {
        return 1.0;
    }
    float ref_depth = ndc.z + tile.bias_split.x; // Reverse-Z: closer = larger depth
    float angle = ign_hash(pixel_pos) * 6.2831853;
    float sa = sin(angle);
    float ca = cos(angle);
    float filter_radius = tile.bias_split.w * 2.75;
    Texture2D atlas = g_textures[NonUniformResourceIndex(f.ibl_spec_4_aux.y)];
    SamplerState nsamp = g_samplers[NonUniformResourceIndex(f.extra_indices.w)];

    float lit = 0.0;
    static const int kTaps = 16;
    for (int i = 0; i < kTaps; ++i) {
        float r = sqrt((float(i) + 0.5) / float(kTaps)) * filter_radius;
        float theta = float(i) * 2.39996323;
        float2 d = float2(cos(theta), sin(theta)) * r;
        float2 rd = float2(ca * d.x - sa * d.y, sa * d.x + ca * d.y);
        float2 suv = tile.atlas_rect.xy + clamp(local_uv + rd, 0.001, 0.999) * tile.atlas_rect.zw;
        float map_depth = atlas.SampleLevel(nsamp, suv, 0.0).r;
        // Reverse-Z: surface is lit when its depth >= shadow caster depth.
        lit += (ref_depth >= map_depth) ? 1.0 : 0.0;
    }
    return lit / float(kTaps);
}
