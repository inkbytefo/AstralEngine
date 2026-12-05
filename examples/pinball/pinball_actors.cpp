#include "astral/app/audio_bridge.hpp"
#include "astral/app/physics_bridge.hpp"
#include "astral/world/components.hpp"

#include "pinball_table.hpp"

namespace astral::pinball {

namespace {

[[nodiscard]] core::Result<void> add_chrome_ball(app::EngineServices& services,
                                                 render::RenderScene& scene,
                                                 const PinballMeshLibrary& meshes,
                                                 const PinballMaterials& mats,
                                                 PinballTableHandles& out) {
    auto* pw = services.physics();
    auto* pb = services.physics_bridge();
    auto& w = services.world();
    auto shape = pw->create_shape(physics::ShapeDesc::sphere(kBallRadius, 7850.0f));
    if (!shape) {
        return shape.error();
    }
    out.ball_spawn_world = table_to_world_pos({0.305f, kBallRadius + 0.001f, 0.38f});
    physics::BodyDesc bd{};
    bd.shape = shape.value();
    bd.motion_type = physics::MotionType::Dynamic;
    bd.motion_quality = physics::MotionQuality::LinearCast;
    bd.broad_phase_layer = physics::BroadPhaseLayer::Dynamic;
    bd.position = out.ball_spawn_world;
    bd.mass_override = kBallMassKg;
    bd.restitution = 0.68f;
    bd.friction = 0.03f;
    bd.linear_damping = 0.01f;
    bd.angular_damping = 0.03f;
    bd.allow_sleeping = false;
    auto bh = pw->create_body(bd);
    if (!bh) {
        return bh.error();
    }
    const math::Vec3 sc{kBallRadius, kBallRadius, kBallRadius};
    const auto ro = scene.create_object(
        {meshes.sphere, mats.mirror_chrome,
         math::Mat4::trs(out.ball_spawn_world, math::Quat::identity(), sc), true, true});
    out.ball = w.spawn();
    w.add<world::Name>(out.ball, {"ChromeBall"});
    w.add<world::LocalTransform>(
        out.ball, {math::Transform{out.ball_spawn_world, math::Quat::identity(), sc}});
    w.add<world::WorldTransform>(out.ball);
    w.add<app::RenderObjectBinding>(out.ball, {ro, sc});
    pb->bind_entity_body(out.ball, bh.value(), physics::MotionType::Dynamic, true);
    out.ball_body = bh.value();
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void>
add_single_flipper(app::EngineServices& services, render::RenderScene& scene,
                   const PinballMeshLibrary& meshes, const PinballMaterials& mats,
                   physics::ShapeHandle shape, const math::Vec3& flip_size, const char* name,
                   const math::Vec3& pivot_local, bool is_left, world::Entity& out_ent,
                   physics::ConstraintHandle& out_hinge) {
    auto* pw = services.physics();
    auto* pb = services.physics_bridge();
    auto& w = services.world();
    const float dir_x = is_left ? 1.0f : -1.0f;
    const math::Vec3 wpos =
        table_to_world_pos(pivot_local + math::Vec3{dir_x * flip_size.x * 0.45f, 0.0f, 0.0f});
    const math::Quat lrot = is_left ? math::Quat::identity()
                                    : math::Quat::from_axis_angle(math::Vec3::unit_y(), math::kPi);
    const math::Quat wrot = table_to_world_rot(lrot);
    physics::BodyDesc fd{};
    fd.shape = shape;
    fd.motion_type = physics::MotionType::Dynamic;
    fd.motion_quality = physics::MotionQuality::LinearCast;
    fd.broad_phase_layer = physics::BroadPhaseLayer::Dynamic;
    fd.position = wpos;
    fd.rotation = wrot;
    fd.gravity_factor = 0.0f;
    fd.restitution = 0.72f;
    fd.friction = 0.12f;
    fd.allow_sleeping = false;
    auto fbh = pw->create_body(fd);
    if (!fbh) {
        return fbh.error();
    }
    physics::HingeConstraintDesc hd{};
    hd.body_b = fbh.value();
    hd.pivot = table_to_world_pos(pivot_local);
    hd.hinge_axis = table_to_world_dir(math::Vec3::unit_y());
    hd.normal_axis = table_to_world_dir(math::Vec3::unit_x());
    hd.min_angle_rad = is_left ? -0.48f : -0.58f;
    hd.max_angle_rad = is_left ? 0.58f : 0.48f;
    hd.motor_mode = physics::MotorMode::Position;
    hd.max_torque = 180.0f;
    hd.target_angle_rad = is_left ? -0.40f : 0.40f;
    hd.spring_frequency = 26.0f;
    hd.spring_damping = 0.75f;
    auto ch = pw->create_hinge(hd);
    if (!ch) {
        return ch.error();
    }
    const auto ro = scene.create_object(
        {meshes.flipper, mats.flipper_ivory, math::Mat4::trs(wpos, wrot, flip_size), true, true});
    out_ent = w.spawn();
    w.add<world::Name>(out_ent, {name});
    w.add<world::LocalTransform>(out_ent, {math::Transform{wpos, wrot, flip_size}});
    w.add<world::WorldTransform>(out_ent);
    w.add<app::RenderObjectBinding>(out_ent, {ro, flip_size});
    pb->bind_entity_body(out_ent, fbh.value(), physics::MotionType::Dynamic, true);
    pb->bind_entity_hinge(out_ent, ch.value());
    out_hinge = ch.value();
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> add_flippers(app::EngineServices& services,
                                              render::RenderScene& scene,
                                              const PinballMeshLibrary& meshes,
                                              const PinballMaterials& mats,
                                              PinballTableHandles& out) {
    const math::Vec3 flip_size{0.135f, 0.030f, 0.026f};
    auto shape =
        services.physics()->create_shape(physics::ShapeDesc::box(flip_size * 0.5f, 2200.0f));
    if (!shape) {
        return shape.error();
    }
    if (auto r = add_single_flipper(services, scene, meshes, mats, shape.value(), flip_size,
                                    "LeftFlipper", {-0.195f, 0.022f, 0.44f}, true, out.left_flipper,
                                    out.left_hinge);
        !r) {
        return r.error();
    }
    return add_single_flipper(services, scene, meshes, mats, shape.value(), flip_size,
                              "RightFlipper", {0.095f, 0.022f, 0.44f}, false, out.right_flipper,
                              out.right_hinge);
}

[[nodiscard]] core::Result<void> add_plunger(app::EngineServices& services,
                                             render::RenderScene& scene,
                                             const PinballMeshLibrary& meshes,
                                             const PinballMaterials& mats,
                                             PinballTableHandles& out) {
    auto* pw = services.physics();
    auto* pb = services.physics_bridge();
    auto& w = services.world();
    const math::Vec3 pl_size{0.042f, 0.036f, 0.10f};
    auto shape = pw->create_shape(physics::ShapeDesc::box(pl_size * 0.5f, 5000.0f));
    if (!shape) {
        return shape.error();
    }
    const math::Vec3 wpos = table_to_world_pos({0.305f, 0.024f, 0.49f});
    const math::Quat wrot = table_rotation();
    physics::BodyDesc pld{};
    pld.shape = shape.value();
    pld.motion_type = physics::MotionType::Dynamic;
    pld.motion_quality = physics::MotionQuality::LinearCast;
    pld.broad_phase_layer = physics::BroadPhaseLayer::Dynamic;
    pld.position = wpos;
    pld.rotation = wrot;
    pld.mass_override = 0.60f;
    pld.gravity_factor = 0.0f;
    pld.restitution = 0.80f;
    pld.friction = 0.02f;
    pld.allow_sleeping = false;
    auto bh = pw->create_body(pld);
    if (!bh) {
        return bh.error();
    }
    physics::SliderConstraintDesc sld{};
    sld.body_b = bh.value();
    sld.anchor = wpos;
    sld.slider_axis = table_to_world_dir(math::Vec3::unit_z());
    sld.normal_axis = table_to_world_dir(math::Vec3::unit_y());
    sld.min_limit = -0.11f;
    sld.max_limit = 0.12f;
    sld.motor_mode = physics::MotorMode::Position;
    sld.max_force = 320.0f;
    sld.target_position = 0.0f;
    sld.spring_frequency = 24.0f;
    sld.spring_damping = 0.25f;
    auto ch = pw->create_slider(sld);
    if (!ch) {
        return ch.error();
    }
    const auto ro = scene.create_object(
        {meshes.box, mats.brass_plunger, math::Mat4::trs(wpos, wrot, pl_size), true, true});
    out.plunger = w.spawn();
    w.add<world::Name>(out.plunger, {"SpringPlunger"});
    w.add<world::LocalTransform>(out.plunger, {math::Transform{wpos, wrot, pl_size}});
    w.add<world::WorldTransform>(out.plunger);
    w.add<app::RenderObjectBinding>(out.plunger, {ro, pl_size});
    pb->bind_entity_body(out.plunger, bh.value(), physics::MotionType::Dynamic, true);
    pb->bind_entity_slider(out.plunger, ch.value());
    out.plunger_body = bh.value();
    out.plunger_slider = ch.value();
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> add_sensors_and_listener(app::EngineServices& services,
                                                          PinballTableHandles& out) {
    auto* pw = services.physics();
    auto* pb = services.physics_bridge();
    auto& w = services.world();
    auto drain_sh = pw->create_shape(physics::ShapeDesc::box({0.26f, 0.03f, 0.03f}));
    if (!drain_sh) {
        return drain_sh.error();
    }
    physics::BodyDesc dr{};
    dr.shape = drain_sh.value();
    dr.motion_type = physics::MotionType::Static;
    dr.broad_phase_layer = physics::BroadPhaseLayer::SensorDetectable;
    dr.is_sensor = true;
    dr.position = table_to_world_pos({-0.05f, 0.02f, 0.61f});
    dr.rotation = table_rotation();
    auto dr_bh = pw->create_body(dr);
    if (!dr_bh) {
        return dr_bh.error();
    }
    out.drain_sensor = w.spawn();
    w.add<world::Name>(out.drain_sensor, {"DrainSensor"});
    w.add<world::LocalTransform>(out.drain_sensor,
                                 {math::Transform{dr.position, dr.rotation, math::Vec3::one()}});
    pb->bind_entity_body(out.drain_sensor, dr_bh.value(), physics::MotionType::Static, false);

    out.score_entity = w.spawn();
    w.add<world::Name>(out.score_entity, {"PinballScoreBoard"});

    world::Entity listener = w.spawn();
    w.add<world::Name>(listener, {"PlayerListener"});
    w.add<world::LocalTransform>(
        listener,
        {math::Transform{{0.0f, 1.42f, 1.15f}, math::Quat::identity(), math::Vec3::one()}});
    w.add<world::WorldTransform>(listener);
    w.add<app::AudioListenerComponent>(listener, {math::normalize({0.0f, -0.78f, -0.62f}),
                                                  math::Vec3::unit_y(), math::Vec3::zero(), true});
    return core::Result<void>::success();
}

} // namespace

core::Result<void> build_pinball_actors(app::EngineServices& services, render::RenderScene& scene,
                                        const PinballMeshLibrary& meshes,
                                        const PinballMaterials& mats, PinballTableHandles& out) {
    if (auto r = add_chrome_ball(services, scene, meshes, mats, out); !r) {
        return r.error();
    }
    if (auto r = add_flippers(services, scene, meshes, mats, out); !r) {
        return r.error();
    }
    if (auto r = add_plunger(services, scene, meshes, mats, out); !r) {
        return r.error();
    }
    return add_sensors_and_listener(services, out);
}

} // namespace astral::pinball
