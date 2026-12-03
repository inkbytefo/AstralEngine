#include "pbr_renderer_state.hpp"

#include <algorithm>
#include <cmath>

namespace astral::render::detail {

namespace {

[[nodiscard]] math::Vec3 safe_up(math::Vec3 dir) noexcept {
    return std::abs(dir.y) < 0.98f ? math::Vec3::unit_y() : math::Vec3::unit_x();
}

void push_tile(uint32_t tile_idx, uint32_t atlas_size, const math::Mat4& lvp, float depth_bias,
               float normal_bias, float split_far, ShadowPassPlan& plan) {
    // 4x2 grid => up to 8 shadow tiles (e.g. 4 CSM cascades + 4 spot lights).
    constexpr uint32_t kCols = 4U;
    constexpr uint32_t kRows = 2U;
    const uint32_t col = tile_idx % kCols;
    const uint32_t row = tile_idx / kCols;
    const uint32_t tw = std::max(atlas_size / kCols, 64U);
    const uint32_t th = std::max(atlas_size / kRows, 64U);
    const uint32_t ox = col * tw;
    const uint32_t oy = row * th;

    GpuShadowTile tile{};
    tile.light_view_proj = lvp;
    tile.atlas_rect[0] = static_cast<float>(ox) / static_cast<float>(atlas_size);
    tile.atlas_rect[1] = static_cast<float>(oy) / static_cast<float>(atlas_size);
    tile.atlas_rect[2] = static_cast<float>(tw) / static_cast<float>(atlas_size);
    tile.atlas_rect[3] = static_cast<float>(th) / static_cast<float>(atlas_size);
    tile.bias_split[0] = depth_bias;
    tile.bias_split[1] = normal_bias;
    tile.bias_split[2] = split_far;
    tile.bias_split[3] = 1.0f / static_cast<float>(std::min(tw, th));

    plan.tiles.push_back(tile);
    plan.viewports.push_back(rhi::Viewport{
        .x = static_cast<float>(ox),
        .y = static_cast<float>(oy),
        .width = static_cast<float>(tw),
        .height = static_cast<float>(th),
        .min_depth = 0.0f,
        .max_depth = 1.0f,
    });
    plan.scissors.push_back(rhi::Scissor{
        .x = static_cast<int32_t>(ox),
        .y = static_cast<int32_t>(oy),
        .width = tw,
        .height = th,
    });
}

[[nodiscard]] math::Mat4 build_directional_cascade_vp(const math::Vec3& light_dir,
                                                      const RenderCamera& cam, float near_d,
                                                      float far_d, uint32_t tile_res) noexcept {
    // Compute world-space frustum sphere enclosing [near_d, far_d] along camera forward.
    const math::Vec3 fwd =
        math::normalize(math::Vec3{-cam.view.cols[0].z, -cam.view.cols[1].z, -cam.view.cols[2].z});
    const float mid = 0.5f * (near_d + far_d);
    const math::Vec3 center = cam.position + fwd * mid;
    const float half_h = far_d * std::tan(cam.fov_y_rad * 0.5f);
    const float half_w = half_h * cam.aspect;
    const float radius = std::max(
        std::sqrt(half_w * half_w + half_h * half_h + (far_d - mid) * (far_d - mid)), 2.5f);

    // Fixed-origin light-space frame + cascade center texel snapping eliminates shimmer.
    const math::Vec3 ldir = math::normalize(light_dir);
    const math::Mat4 lview = math::Mat4::look_at_rh(-ldir, math::Vec3::zero(), safe_up(ldir));
    const math::Vec3 ls_center = lview.transform_point(center);
    const float world_per_texel = (2.0f * radius) / static_cast<float>(std::max(tile_res, 1U));
    const float snap_x = std::floor(ls_center.x / world_per_texel) * world_per_texel;
    const float snap_y = std::floor(ls_center.y / world_per_texel) * world_per_texel;
    const float z_center = -ls_center.z;
    const float z_near = z_center - radius * 3.0f;
    const float z_far = z_center + radius * 3.0f;

    const math::Mat4 lproj = math::Mat4::ortho_reverse_z_rh(
        snap_x - radius, snap_x + radius, snap_y - radius, snap_y + radius, z_near, z_far, true);
    return lproj * lview;
}

} // namespace

void build_shadow_plan(const RenderScene& scene, const RenderCamera& camera, uint32_t atlas_size,
                       std::vector<GpuLight>& gpu_lights, ShadowPassPlan& out_plan) {
    out_plan.atlas_size = std::max(atlas_size, 512U);
    out_plan.tiles.clear();
    out_plan.viewports.clear();
    out_plan.scissors.clear();

    constexpr uint32_t kCsmCascades = 4U;
    const float max_shadow_dist = std::min(camera.far_plane, 80.0f);
    const std::array<float, kCsmCascades + 1U> splits = {
        camera.near_plane,
        std::min(4.0f, max_shadow_dist * 0.12f),
        std::min(12.0f, max_shadow_dist * 0.30f),
        std::min(30.0f, max_shadow_dist * 0.60f),
        max_shadow_dist,
    };

    size_t idx = 0U;
    scene.lights().for_each([&](LightProxyHandle, const LightDesc& l) {
        if (idx >= gpu_lights.size()) {
            return;
        }
        GpuLight& gl = gpu_lights[idx++];
        if (!l.cast_shadows) {
            return;
        }
        if (l.type == LightType::Directional &&
            out_plan.tiles.size() + kCsmCascades <= kMaxShadowTilesPerFrame) {
            const auto start_tile = static_cast<uint32_t>(out_plan.tiles.size());
            const uint32_t tile_res = out_plan.atlas_size / 4U;
            for (uint32_t c = 0U; c < kCsmCascades; ++c) {
                const math::Mat4 lvp = build_directional_cascade_vp(l.direction, camera, splits[c],
                                                                    splits[c + 1U], tile_res);
                push_tile(start_tile + c, out_plan.atlas_size, lvp, l.shadow_bias, l.normal_bias,
                          splits[c + 1U], out_plan);
            }
            gl.spot_shadow[2] = static_cast<float>(start_tile);
            gl.spot_shadow[3] = static_cast<float>(kCsmCascades);
        } else if (l.type == LightType::Spot && out_plan.tiles.size() < kMaxShadowTilesPerFrame) {
            const auto tile_idx = static_cast<uint32_t>(out_plan.tiles.size());
            const math::Vec3 dir = math::normalize(l.direction);
            const math::Mat4 lview =
                math::Mat4::look_at_rh(l.position, l.position + dir, safe_up(dir));
            const float fov =
                std::clamp(l.outer_cone_rad * 2.0f, math::radians(10.0f), math::radians(150.0f));
            const float far_p = l.range > 0.0f ? std::max(l.range, 1.0f) : 50.0f;
            const math::Mat4 lproj =
                math::Mat4::perspective_reverse_z_rh(fov, 1.0f, 0.08f, far_p, true);
            push_tile(tile_idx, out_plan.atlas_size, lproj * lview, l.shadow_bias, l.normal_bias,
                      far_p, out_plan);
            gl.spot_shadow[2] = static_cast<float>(tile_idx);
            gl.spot_shadow[3] = 1.0f;
        }
    });
}

} // namespace astral::render::detail
