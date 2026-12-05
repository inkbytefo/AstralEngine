#include "pinball_table.hpp"

#include "astral/app/physics_bridge.hpp"
#include "astral/world/components.hpp"

#include <array>

namespace astral::pinball {

namespace {

struct StaticBoxSpec {
    math::Vec3 local_pos;
    math::Vec3 size;
    float yaw_rad = 0.0f;
    render::MaterialProxyHandle material{};
    bool has_visual = true;
    bool cast_shadows = true;
    float restitution = 0.55f;
    float friction = 0.12f;
};

[[nodiscard]] core::Result<physics::BodyHandle> add_static_box(physics::PhysicsWorld& pw,
                                                               render::RenderScene& scene,
                                                               render::MeshProxyHandle box_mesh,
                                                               const StaticBoxSpec& spec) {
    auto sh = pw.create_shape(physics::ShapeDesc::box(spec.size * 0.5f));
    if (!sh) {
        return sh.error();
    }
    const math::Quat lrot = math::Quat::from_axis_angle(math::Vec3::unit_y(), spec.yaw_rad);
    const math::Vec3 wpos = table_to_world_pos(spec.local_pos);
    const math::Quat wrot = table_to_world_rot(lrot);

    physics::BodyDesc bd{};
    bd.shape = sh.value();
    bd.motion_type = physics::MotionType::Static;
    bd.broad_phase_layer = physics::BroadPhaseLayer::Static;
    bd.position = wpos;
    bd.rotation = wrot;
    bd.restitution = spec.restitution;
    bd.friction = spec.friction;
    auto bh = pw.create_body(bd);
    if (!bh) {
        return bh.error();
    }
    if (spec.has_visual && spec.material.is_valid()) {
        render::RenderObjectDesc ro{};
        ro.mesh = box_mesh;
        ro.material = spec.material;
        ro.world_matrix = math::Mat4::trs(wpos, wrot, spec.size);
        ro.cast_shadows = spec.cast_shadows;
        (void)scene.create_object(ro);
    }
    return bh.value();
}

void create_surface_materials(render::RenderScene& scene, const PinballMeshLibrary& meshes,
                              PinballMaterials& m) {
    render::MaterialDesc wood{};
    wood.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f};
    wood.base_color_tex = meshes.wood_playfield_tex;
    wood.metallic_factor = 0.0f;
    wood.roughness_factor = 0.28f;
    wood.clearcoat_factor = 1.0f;
    wood.clearcoat_roughness = 0.05f;
    wood.debug_name = "PinballClearcoatWood";
    m.playfield_wood = scene.create_material(wood);

    render::MaterialDesc cab{};
    cab.base_color_factor = {0.10f, 0.055f, 0.04f, 1.0f};
    cab.roughness_factor = 0.34f;
    cab.clearcoat_factor = 0.80f;
    cab.clearcoat_roughness = 0.08f;
    cab.debug_name = "PinballCabinetWood";
    m.cabinet_wood = scene.create_material(cab);

    render::MaterialDesc rail{};
    rail.base_color_factor = {0.86f, 0.89f, 0.94f, 1.0f};
    rail.metallic_factor = 0.96f;
    rail.roughness_factor = 0.14f;
    rail.clearcoat_factor = 0.25f;
    rail.debug_name = "PinballBrushedRail";
    m.brushed_chrome = scene.create_material(rail);

    // Tempered cabinet glass cover routed through TransparentForwardPass (AlphaMode::Blend).
    render::MaterialDesc glass{};
    glass.base_color_factor = {0.72f, 0.86f, 1.0f, 0.055f};
    glass.roughness_factor = 0.04f;
    glass.clearcoat_factor = 1.0f;
    glass.clearcoat_roughness = 0.02f;
    glass.ior = 1.52f;
    glass.alpha_mode = render::AlphaMode::Blend;
    glass.double_sided = true;
    glass.debug_name = "PinballGlassCover";
    m.glass_cover = scene.create_material(glass);
}

void create_actor_materials(render::RenderScene& scene, PinballMaterials& m) {
    render::MaterialDesc ball{};
    ball.base_color_factor = {0.97f, 0.98f, 1.0f, 1.0f};
    ball.metallic_factor = 1.0f;
    ball.roughness_factor = 0.04f;
    ball.clearcoat_factor = 0.35f;
    ball.clearcoat_roughness = 0.03f;
    ball.debug_name = "PinballChromeBall";
    m.mirror_chrome = scene.create_material(ball);

    render::MaterialDesc flip{};
    flip.base_color_factor = {0.96f, 0.92f, 0.84f, 1.0f};
    flip.emissive_factor = {0.88f, 0.24f, 0.12f};
    flip.emissive_strength = 0.28f;
    flip.metallic_factor = 0.05f;
    flip.roughness_factor = 0.22f;
    flip.clearcoat_factor = 0.85f;
    flip.debug_name = "PinballFlipperMat";
    m.flipper_ivory = scene.create_material(flip);

    render::MaterialDesc brass{};
    brass.base_color_factor = {0.92f, 0.72f, 0.28f, 1.0f};
    brass.metallic_factor = 0.95f;
    brass.roughness_factor = 0.18f;
    brass.debug_name = "PinballBrassPlunger";
    m.brass_plunger = scene.create_material(brass);
}

[[nodiscard]] core::Result<void> build_cabinet_frame(physics::PhysicsWorld& pw,
                                                     render::RenderScene& scene,
                                                     const PinballMeshLibrary& meshes,
                                                     const PinballMaterials& mats) {
    const std::array<StaticBoxSpec, 6U> parts = {{
        {{0.0f, -0.02f, 0.0f},
         {0.72f, 0.04f, 1.32f},
         0.0f,
         mats.playfield_wood,
         true,
         false,
         0.20f,
         0.05f},
        {{-0.375f, 0.03f, 0.0f},
         {0.03f, 0.12f, 1.36f},
         0.0f,
         mats.cabinet_wood,
         true,
         true,
         0.65f,
         0.08f},
        {{0.375f, 0.03f, 0.0f},
         {0.03f, 0.12f, 1.36f},
         0.0f,
         mats.cabinet_wood,
         true,
         true,
         0.65f,
         0.08f},
        {{0.0f, 0.03f, -0.675f},
         {0.78f, 0.12f, 0.03f},
         0.0f,
         mats.cabinet_wood,
         true,
         true,
         0.72f,
         0.06f},
        {{0.0f, 0.03f, 0.675f},
         {0.78f, 0.12f, 0.03f},
         0.0f,
         mats.cabinet_wood,
         true,
         true,
         0.35f,
         0.10f},
        {{0.0f, 0.18f, -0.70f},
         {0.78f, 0.32f, 0.04f},
         0.0f,
         mats.cabinet_wood,
         true,
         true,
         0.4f,
         0.2f},
    }};
    for (const StaticBoxSpec& p : parts) {
        if (auto r = add_static_box(pw, scene, meshes.box, p); !r) {
            return r.error();
        }
    }
    render::RenderObjectDesc glass_ro{};
    glass_ro.mesh = meshes.box;
    glass_ro.material = mats.glass_cover;
    glass_ro.world_matrix = math::Mat4::trs(table_to_world_pos({0.0f, 0.095f, 0.0f}),
                                            table_rotation(), {0.74f, 0.006f, 1.34f});
    glass_ro.cast_shadows = false;
    (void)scene.create_object(glass_ro);
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> build_guide_rails(physics::PhysicsWorld& pw,
                                                   render::RenderScene& scene,
                                                   const PinballMeshLibrary& meshes,
                                                   const PinballMaterials& mats) {
    const std::array<StaticBoxSpec, 8U> rails = {{
        {{-0.352f, 0.028f, 0.0f},
         {0.016f, 0.056f, 1.28f},
         0.0f,
         mats.brushed_chrome,
         true,
         true,
         0.72f,
         0.06f},
        {{0.352f, 0.028f, 0.0f},
         {0.016f, 0.056f, 1.28f},
         0.0f,
         mats.brushed_chrome,
         true,
         true,
         0.72f,
         0.06f},
        {{0.252f, 0.028f, 0.16f},
         {0.016f, 0.056f, 1.00f},
         0.0f,
         mats.brushed_chrome,
         true,
         true,
         0.72f,
         0.05f},
        {{0.245f, 0.028f, -0.545f},
         {0.32f, 0.056f, 0.018f},
         -0.7854f,
         mats.brushed_chrome,
         true,
         true,
         0.85f,
         0.03f},
        {{-0.245f, 0.028f, -0.545f},
         {0.32f, 0.056f, 0.018f},
         0.7854f,
         mats.brushed_chrome,
         true,
         true,
         0.85f,
         0.03f},
        {{-0.275f, 0.026f, 0.365f},
         {0.19f, 0.052f, 0.018f},
         -0.55f,
         mats.brushed_chrome,
         true,
         true,
         0.60f,
         0.05f},
        {{0.168f, 0.026f, 0.365f},
         {0.19f, 0.052f, 0.018f},
         0.55f,
         mats.brushed_chrome,
         true,
         true,
         0.60f,
         0.05f},
        // Invisible ceiling collider keeping ball safely inside cabinet under bumper kicks.
        {{0.0f, 0.072f, 0.0f}, {0.72f, 0.02f, 1.32f}, 0.0f, {}, false, false, 0.15f, 0.02f},
    }};
    for (const StaticBoxSpec& p : rails) {
        if (auto r = add_static_box(pw, scene, meshes.box, p); !r) {
            return r.error();
        }
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> add_bumpers(app::EngineServices& services,
                                             render::RenderScene& scene,
                                             const PinballMeshLibrary& meshes,
                                             const PinballMaterials& mats,
                                             PinballTableHandles& out) {
    auto* pw = services.physics();
    auto* pb = services.physics_bridge();
    auto& w = services.world();
    struct BumperDef {
        const char* name;
        math::Vec3 local_pos;
        math::Vec3 color;
    };
    const std::array<BumperDef, kBumperCount> defs = {{
        {"BumperTop", {-0.05f, 0.028f, -0.34f}, {1.0f, 0.18f, 0.24f}},
        {"BumperLeft", {-0.175f, 0.028f, -0.15f}, {0.14f, 0.85f, 1.0f}},
        {"BumperRight", {0.075f, 0.028f, -0.15f}, {1.0f, 0.72f, 0.12f}},
    }};
    auto shape = pw->create_shape(physics::ShapeDesc::cylinder(0.056f, 0.028f));
    if (!shape) {
        return shape.error();
    }
    for (uint32_t i = 0U; i < kBumperCount; ++i) {
        const math::Vec3 wpos = table_to_world_pos(defs[i].local_pos);
        const math::Quat wrot = table_rotation();
        physics::BodyDesc bd{};
        bd.shape = shape.value();
        bd.motion_type = physics::MotionType::Static;
        bd.broad_phase_layer = physics::BroadPhaseLayer::Static;
        bd.position = wpos;
        bd.rotation = wrot;
        bd.restitution = 0.96f;
        bd.friction = 0.04f;
        auto bh = pw->create_body(bd);
        if (!bh) {
            return bh.error();
        }
        (void)scene.create_object(
            {meshes.cylinder, mats.brushed_chrome,
             math::Mat4::trs(table_to_world_pos(defs[i].local_pos - math::Vec3{0.0f, 0.012f, 0.0f}),
                             wrot, {0.058f, 0.024f, 0.058f}),
             true, true});
        render::MaterialDesc cap_m{};
        cap_m.base_color_factor = {defs[i].color.x, defs[i].color.y, defs[i].color.z, 1.0f};
        cap_m.emissive_factor = defs[i].color;
        cap_m.emissive_strength = 1.4f;
        cap_m.roughness_factor = 0.18f;
        cap_m.clearcoat_factor = 1.0f;
        cap_m.debug_name = defs[i].name;
        const auto cap_mat = scene.create_material(cap_m);
        (void)scene.create_object(
            {meshes.cylinder, cap_mat,
             math::Mat4::trs(table_to_world_pos(defs[i].local_pos + math::Vec3{0.0f, 0.012f, 0.0f}),
                             wrot, {0.052f, 0.026f, 0.052f}),
             true, true});
        render::LightDesc ld{};
        ld.type = render::LightType::Point;
        ld.position = table_to_world_pos(defs[i].local_pos + math::Vec3{0.0f, 0.075f, 0.0f});
        ld.color = defs[i].color;
        ld.intensity = 0.045f;
        ld.range = 0.55f;
        const auto lh = scene.create_light(ld);
        world::Entity e = w.spawn();
        w.add<world::Name>(e, {defs[i].name});
        w.add<world::LocalTransform>(e, {math::Transform{wpos, wrot, math::Vec3::one()}});
        w.add<world::WorldTransform>(e);
        pb->bind_entity_body(e, bh.value(), physics::MotionType::Static, false);
        out.bumpers[i] = BumperHandles{e, cap_mat, lh, defs[i].color, wpos};
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> add_rollovers(app::EngineServices& services,
                                               render::RenderScene& scene,
                                               const PinballMeshLibrary& meshes,
                                               PinballTableHandles& out) {
    auto* pw = services.physics();
    auto* pb = services.physics_bridge();
    auto& w = services.world();
    struct RollDef {
        const char* name;
        math::Vec3 local_pos;
        math::Vec3 color;
    };
    const std::array<RollDef, kRolloverCount> defs = {{
        {"RolloverLeft", {-0.14f, 0.018f, -0.50f}, {0.25f, 1.0f, 0.45f}},
        {"RolloverRight", {0.06f, 0.018f, -0.50f}, {0.95f, 0.35f, 1.0f}},
    }};
    auto shape = pw->create_shape(physics::ShapeDesc::cylinder(0.038f, 0.024f));
    if (!shape) {
        return shape.error();
    }
    for (uint32_t i = 0U; i < kRolloverCount; ++i) {
        const math::Vec3 wpos = table_to_world_pos(defs[i].local_pos);
        const math::Quat wrot = table_rotation();
        physics::BodyDesc sd{};
        sd.shape = shape.value();
        sd.motion_type = physics::MotionType::Static;
        sd.broad_phase_layer = physics::BroadPhaseLayer::SensorDetectable;
        sd.is_sensor = true;
        sd.position = wpos;
        sd.rotation = wrot;
        auto bh = pw->create_body(sd);
        if (!bh) {
            return bh.error();
        }
        render::MaterialDesc rm{};
        rm.base_color_factor = {defs[i].color.x, defs[i].color.y, defs[i].color.z, 1.0f};
        rm.emissive_factor = defs[i].color;
        rm.emissive_strength = 0.9f;
        rm.roughness_factor = 0.20f;
        rm.clearcoat_factor = 0.9f;
        const auto rmat = scene.create_material(rm);
        (void)scene.create_object(
            {meshes.cylinder, rmat,
             math::Mat4::trs(table_to_world_pos(defs[i].local_pos - math::Vec3{0.0f, 0.014f, 0.0f}),
                             wrot, {0.032f, 0.008f, 0.032f}),
             false, true});
        render::LightDesc rl{};
        rl.type = render::LightType::Point;
        rl.position = table_to_world_pos(defs[i].local_pos + math::Vec3{0.0f, 0.055f, 0.0f});
        rl.color = defs[i].color;
        rl.intensity = 0.015f;
        rl.range = 0.38f;
        const auto rlh = scene.create_light(rl);
        world::Entity e = w.spawn();
        w.add<world::Name>(e, {defs[i].name});
        w.add<world::LocalTransform>(e, {math::Transform{wpos, wrot, math::Vec3::one()}});
        w.add<world::WorldTransform>(e);
        pb->bind_entity_body(e, bh.value(), physics::MotionType::Static, false);
        out.rollovers[i] = RolloverHandles{e, rmat, rlh, defs[i].color};
    }
    return core::Result<void>::success();
}

void setup_arcade_lighting(render::RenderScene& scene, const PinballMeshLibrary& meshes) {
    render::EnvironmentDesc env{};
    env.hdri_texture = meshes.studio_hdri_tex;
    env.sky_zenith = {0.02f, 0.03f, 0.07f};
    env.sky_horizon = {0.06f, 0.08f, 0.14f};
    env.ground_color = {0.02f, 0.015f, 0.025f};
    env.intensity = 0.65f;
    scene.set_environment(env);

    render::LightDesc key{};
    key.type = render::LightType::Directional;
    key.direction = math::normalize({-0.30f, -0.92f, -0.25f});
    key.color = {1.0f, 0.96f, 0.90f};
    key.intensity = 1.25f;
    key.cast_shadows = true;
    (void)scene.create_light(key);

    render::LightDesc back_spot{};
    back_spot.type = render::LightType::Point;
    back_spot.position = table_to_world_pos({0.0f, 0.55f, -0.45f});
    back_spot.color = {0.75f, 0.86f, 1.0f};
    back_spot.intensity = 0.42f;
    back_spot.range = 3.0f;
    (void)scene.create_light(back_spot);
}

} // namespace

core::Result<PinballTableHandles> build_pinball_table(app::EngineServices& services,
                                                      render::RenderScene& scene,
                                                      const PinballMeshLibrary& meshes) {
    auto* pw = services.physics();
    auto* pb = services.physics_bridge();
    if (!pw || !pb) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Pinball table requires PhysicsWorld and PhysicsBridge");
    }
    PinballMaterials mats{};
    create_surface_materials(scene, meshes, mats);
    create_actor_materials(scene, mats);
    setup_arcade_lighting(scene, meshes);
    if (auto r = build_cabinet_frame(*pw, scene, meshes, mats); !r) {
        return r.error();
    }
    if (auto r = build_guide_rails(*pw, scene, meshes, mats); !r) {
        return r.error();
    }
    PinballTableHandles handles{};
    if (auto r = add_bumpers(services, scene, meshes, mats, handles); !r) {
        return r.error();
    }
    if (auto r = add_rollovers(services, scene, meshes, handles); !r) {
        return r.error();
    }
    if (auto r = build_pinball_actors(services, scene, meshes, mats, handles); !r) {
        return r.error();
    }
    pw->flush_pending_bodies();
    return handles;
}

} // namespace astral::pinball
