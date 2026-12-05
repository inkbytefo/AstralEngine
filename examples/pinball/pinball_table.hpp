#pragma once

#include "astral/app/engine_services.hpp"
#include "astral/core/math.hpp"
#include "astral/core/result.hpp"
#include "astral/physics/types.hpp"
#include "astral/render/render_scene.hpp"
#include "astral/world/entity.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace astral::pinball {

inline constexpr float kTableTiltRad = math::radians(7.2f);
inline constexpr float kBallRadius = 0.022f;
inline constexpr float kBallMassKg = 0.08f;
inline constexpr uint32_t kBumperCount = 3U;
inline constexpr uint32_t kRolloverCount = 2U;

struct BumperHandles {
    world::Entity entity{};
    render::MaterialProxyHandle cap_material{};
    render::LightProxyHandle light{};
    math::Vec3 base_emissive{};
    math::Vec3 world_pos{};
};

struct RolloverHandles {
    world::Entity entity{};
    render::MaterialProxyHandle indicator_material{};
    render::LightProxyHandle light{};
    math::Vec3 base_emissive{};
};

struct PinballTableHandles {
    world::Entity ball{};
    world::Entity left_flipper{};
    world::Entity right_flipper{};
    world::Entity plunger{};
    world::Entity drain_sensor{};
    world::Entity score_entity{};
    physics::BodyHandle ball_body{};
    physics::BodyHandle plunger_body{};
    physics::ConstraintHandle left_hinge{};
    physics::ConstraintHandle right_hinge{};
    physics::ConstraintHandle plunger_slider{};
    std::array<BumperHandles, kBumperCount> bumpers{};
    std::array<RolloverHandles, kRolloverCount> rollovers{};
    math::Vec3 ball_spawn_world{};
};

struct PinballMeshLibrary {
    render::MeshProxyHandle box{};
    render::MeshProxyHandle sphere{};
    render::MeshProxyHandle cylinder{};
    render::MeshProxyHandle flipper{};
    render::TextureProxyHandle wood_playfield_tex{};
    render::TextureProxyHandle studio_hdri_tex{};
};

[[nodiscard]] inline math::Quat table_rotation() noexcept {
    return math::Quat::from_axis_angle(math::Vec3{1.0f, 0.0f, 0.0f}, kTableTiltRad);
}

[[nodiscard]] inline math::Vec3 table_to_world_pos(const math::Vec3& local_pos) noexcept {
    return table_rotation().rotate(local_pos) + math::Vec3{0.0f, 0.35f, 0.0f};
}

[[nodiscard]] inline math::Vec3 table_to_world_dir(const math::Vec3& local_dir) noexcept {
    return math::normalize(table_rotation().rotate(local_dir));
}

[[nodiscard]] inline math::Quat table_to_world_rot(const math::Quat& local_rot) noexcept {
    return (table_rotation() * local_rot).normalized();
}

struct PinballMaterials {
    render::MaterialProxyHandle playfield_wood{};
    render::MaterialProxyHandle cabinet_wood{};
    render::MaterialProxyHandle brushed_chrome{};
    render::MaterialProxyHandle mirror_chrome{};
    render::MaterialProxyHandle flipper_ivory{};
    render::MaterialProxyHandle brass_plunger{};
    render::MaterialProxyHandle glass_cover{};
};

[[nodiscard]] core::Result<PinballMeshLibrary> upload_pinball_assets(render::RenderScene& scene);
[[nodiscard]] core::Result<void> build_pinball_actors(app::EngineServices& services,
                                                      render::RenderScene& scene,
                                                      const PinballMeshLibrary& meshes,
                                                      const PinballMaterials& mats,
                                                      PinballTableHandles& out);
[[nodiscard]] core::Result<PinballTableHandles>
build_pinball_table(app::EngineServices& services, render::RenderScene& scene,
                    const PinballMeshLibrary& meshes);

} // namespace astral::pinball
