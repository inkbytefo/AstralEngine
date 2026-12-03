#pragma once

#include "astral/core/math.hpp"
#include "astral/rhi/types.hpp"

#include <cstdint>

namespace astral::render::detail {

constexpr uint32_t kMaxMaterialsPerFrame = 256U;
constexpr uint32_t kMaxLightsPerFrame = 128U;
constexpr uint32_t kMaxShadowTilesPerFrame = 8U;
constexpr uint32_t kMaxInstancesPerFrame = 2048U;
constexpr uint32_t kIblSpecLevels = 5U;

struct alignas(16) GpuFrameData {
    math::Mat4 view;
    math::Mat4 proj;
    math::Mat4 view_proj;
    math::Mat4 inv_view_proj;
    math::Mat4 inv_proj;
    float camera_pos_near[4]{};
    float viewport_far_time[4]{};
    float sky_zenith_int[4]{};
    float sky_horizon_rot[4]{};
    float ground_color_flags[4]{};
    uint32_t counts[4]{};
    uint32_t ibl_indices_0[4]{};
    uint32_t ibl_spec_0_3[4]{};
    uint32_t ibl_spec_4_aux[4]{};
    uint32_t buffer_indices[4]{};
    uint32_t extra_indices[4]{};
};
static_assert(sizeof(GpuFrameData) == 496U);

struct alignas(16) GpuMaterial {
    float base_color[4]{1.0f, 1.0f, 1.0f, 1.0f};
    float emissive_strength[4]{0.0f, 0.0f, 0.0f, 1.0f};
    float pbr_params[4]{0.0f, 0.5f, 0.0f, 0.08f};
    float misc_params[4]{1.5f, 0.5f, 0.0f, 0.0f};
    uint32_t tex_indices_0[4]{rhi::kInvalidBindlessIndex, rhi::kInvalidBindlessIndex,
                              rhi::kInvalidBindlessIndex, rhi::kInvalidBindlessIndex};
    uint32_t tex_indices_1[4]{rhi::kInvalidBindlessIndex, rhi::kInvalidBindlessIndex,
                              rhi::kInvalidBindlessIndex, rhi::kInvalidBindlessIndex};
};
static_assert(sizeof(GpuMaterial) == 96U);

struct alignas(16) GpuLight {
    float pos_type[4]{};
    float dir_range[4]{};
    float color_intensity[4]{};
    float spot_shadow[4]{0.0f, 0.0f, -1.0f, 0.0f};
};
static_assert(sizeof(GpuLight) == 64U);

struct alignas(16) GpuShadowTile {
    math::Mat4 light_view_proj;
    float atlas_rect[4]{};
    float bias_split[4]{};
};
static_assert(sizeof(GpuShadowTile) == 96U);

struct alignas(16) GpuDrawInstance {
    math::Mat4 world;
    math::Mat4 normal_mat;
    uint32_t meta[4]{};
};
static_assert(sizeof(GpuDrawInstance) == 144U);

struct IblPush {
    uint32_t dst_rw_tex = rhi::kInvalidBindlessIndex;
    uint32_t hdri_tex = rhi::kInvalidBindlessIndex;
    uint32_t linear_clamp_samp = rhi::kInvalidBindlessIndex;
    uint32_t width = 0U;
    uint32_t height = 0U;
    float roughness = 0.0f;
    float intensity = 1.0f;
    float rotation_rad = 0.0f;
    float sky_zenith[4]{};
    float sky_horizon[4]{};
    float ground_color[4]{};
};
static_assert(sizeof(IblPush) == 80U && sizeof(IblPush) <= rhi::kMaxPushConstantBytes);

struct ShadowPush {
    uint32_t shadow_buf_idx = rhi::kInvalidBindlessIndex;
    uint32_t instance_buf_idx = rhi::kInvalidBindlessIndex;
    uint32_t tile_idx = 0U;
    uint32_t instance_idx = 0U;
};
static_assert(sizeof(ShadowPush) == 16U);

struct PrepassPush {
    uint32_t frame_buf_idx = rhi::kInvalidBindlessIndex;
    uint32_t instance_idx = 0U;
};
static_assert(sizeof(PrepassPush) == 8U);

struct GtaoPush {
    uint32_t frame_buf_idx = rhi::kInvalidBindlessIndex;
    uint32_t src_tex = rhi::kInvalidBindlessIndex;
    uint32_t dst_rw_tex = rhi::kInvalidBindlessIndex;
    uint32_t width = 0U;
    uint32_t height = 0U;
    float radius = 0.55f;
    float intensity = 1.0f;
    float pad = 0.0f;
};
static_assert(sizeof(GtaoPush) == 32U);

struct PbrPush {
    uint32_t frame_buf_idx = rhi::kInvalidBindlessIndex;
    uint32_t instance_idx = 0U;
};
static_assert(sizeof(PbrPush) == 8U);

struct SkyPush {
    uint32_t frame_buf_idx = rhi::kInvalidBindlessIndex;
};
static_assert(sizeof(SkyPush) == 4U);

struct BloomPush {
    uint32_t src_tex = rhi::kInvalidBindlessIndex;
    uint32_t dst_rw_tex = rhi::kInvalidBindlessIndex;
    uint32_t linear_clamp_samp = rhi::kInvalidBindlessIndex;
    uint32_t dst_width = 0U;
    uint32_t dst_height = 0U;
    float threshold = 1.0f;
    float blend_weight = 0.7f;
    uint32_t is_first_pass = 0U;
    uint32_t add_tex = rhi::kInvalidBindlessIndex;
};
static_assert(sizeof(BloomPush) == 36U);

struct TonemapPush {
    uint32_t hdr_tex = rhi::kInvalidBindlessIndex;
    uint32_t bloom_tex = rhi::kInvalidBindlessIndex;
    uint32_t linear_clamp_samp = rhi::kInvalidBindlessIndex;
    uint32_t tonemap_mode = 0U;
    float exposure_scale = 1.0f;
    float bloom_intensity = 0.08f;
    uint32_t apply_srgb_oetf = 1U;
    uint32_t pad = 0U;
};
static_assert(sizeof(TonemapPush) == 32U);

} // namespace astral::render::detail
