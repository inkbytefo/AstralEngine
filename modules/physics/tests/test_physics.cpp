#include "astral/core/job_system.hpp"
#include "astral/physics/physics_world.hpp"

#include "astral_test.hpp"

#include <cmath>
#include <limits>
#include <thread>
#include <vector>

using namespace astral;
using namespace astral::physics;

ASTRAL_TEST(physics_linear_cast_ccd_prevents_fast_pinball_tunneling) {
    PhysicsWorldDesc wdesc{};
    wdesc.gravity = math::Vec3::zero();
    wdesc.min_velocity_for_restitution = 0.05f;
    auto world_res = PhysicsWorld::create(wdesc);
    ASTRAL_REQUIRE(world_res.ok());
    PhysicsWorld& world = *world_res.value();

    // Thin 10 mm wall at z = 0.0f.
    auto wall_shape = world.create_shape(ShapeDesc::box({1.0f, 1.0f, 0.005f}));
    ASTRAL_REQUIRE(wall_shape.ok());
    BodyDesc wall_desc{};
    wall_desc.shape = wall_shape.value();
    wall_desc.motion_type = MotionType::Static;
    wall_desc.position = {0.0f, 0.0f, 0.0f};
    wall_desc.restitution = 0.85f;
    wall_desc.user_data = 1001U;
    auto wall = world.create_body(wall_desc);
    ASTRAL_REQUIRE(wall.ok());

    // Pinball-sized steel sphere (diameter 27 mm, radius 0.0135 m) moving at 50 m/s!
    // At 1/120 s step, travel is 0.417 m/step (> 15x ball diameter!).
    auto ball_shape = world.create_shape(ShapeDesc::sphere(0.0135f));
    ASTRAL_REQUIRE(ball_shape.ok());
    BodyDesc ball_desc{};
    ball_desc.shape = ball_shape.value();
    ball_desc.motion_type = MotionType::Dynamic;
    ball_desc.motion_quality = MotionQuality::LinearCast;
    ball_desc.position = {0.0f, 0.0f, 0.25f};
    ball_desc.linear_velocity = {0.0f, 0.0f, -50.0f};
    ball_desc.restitution = 0.85f;
    ball_desc.linear_damping = 0.0f;
    ball_desc.mass_override = 0.08f;
    ball_desc.user_data = 2002U;
    auto ball = world.create_body(ball_desc);
    ASTRAL_REQUIRE(ball.ok());

    bool saw_contact = false;
    float max_impulse = 0.0f;
    for (int i = 0; i < 6; ++i) {
        ASTRAL_REQUIRE(world.step(1.0f / 120.0f).ok());
        for (const auto& ev : world.contact_events()) {
            if (ev.type == ContactEventType::Added) {
                saw_contact = true;
                max_impulse = std::max(max_impulse, ev.impulse_magnitude);
                const bool match_pair = (ev.user_data_a == 1001U && ev.user_data_b == 2002U) ||
                                        (ev.user_data_a == 2002U && ev.user_data_b == 1001U);
                ASTRAL_CHECK(match_pair);
            }
        }
        auto tf = world.get_transform(ball.value());
        ASTRAL_REQUIRE(tf.ok());
        // Ball MUST stay on the +Z side of the thin wall — zero tunneling!
        ASTRAL_CHECK(tf.value().position.z > 0.0f);
    }
    auto vel = world.get_linear_velocity(ball.value());
    ASTRAL_REQUIRE(vel.ok());
    ASTRAL_CHECK(saw_contact);
    ASTRAL_CHECK(max_impulse > 1.0f);
    ASTRAL_CHECK(vel.value().z > 10.0f);
}

ASTRAL_TEST(physics_hinge_motor_flipper_and_limits) {
    PhysicsWorldDesc wdesc{};
    wdesc.gravity = math::Vec3::zero();
    auto world_res = PhysicsWorld::create(wdesc);
    ASTRAL_REQUIRE(world_res.ok());
    PhysicsWorld& world = *world_res.value();

    auto paddle_shape = world.create_shape(ShapeDesc::box({0.10f, 0.015f, 0.015f}));
    ASTRAL_REQUIRE(paddle_shape.ok());
    BodyDesc flipper_desc{};
    flipper_desc.shape = paddle_shape.value();
    flipper_desc.motion_type = MotionType::Dynamic;
    flipper_desc.motion_quality = MotionQuality::LinearCast;
    flipper_desc.position = {0.10f, 0.0f, 0.0f};
    flipper_desc.mass_override = 0.5f;
    auto flipper = world.create_body(flipper_desc);
    ASTRAL_REQUIRE(flipper.ok());

    HingeConstraintDesc hd{};
    hd.body_b = flipper.value();
    hd.pivot = math::Vec3::zero();
    hd.hinge_axis = math::Vec3::unit_y();
    hd.normal_axis = math::Vec3::unit_x();
    hd.min_angle_rad = -math::radians(10.0f);
    hd.max_angle_rad = math::radians(45.0f);
    hd.motor_mode = MotorMode::Velocity;
    hd.max_torque = 50.0f;
    hd.target_angular_velocity = 18.0f;
    auto hinge = world.create_hinge(hd);
    ASTRAL_REQUIRE(hinge.ok());

    for (int i = 0; i < 40; ++i) {
        ASTRAL_REQUIRE(world.step(1.0f / 120.0f).ok());
    }
    auto angle = world.get_hinge_angle(hinge.value());
    ASTRAL_REQUIRE(angle.ok());
    ASTRAL_CHECK(angle.value() > math::radians(38.0f));
    ASTRAL_CHECK(angle.value() < math::radians(52.0f));

    ASTRAL_REQUIRE(world.set_hinge_motor_target_velocity(hinge.value(), -18.0f).ok());
    for (int i = 0; i < 40; ++i) {
        ASTRAL_REQUIRE(world.step(1.0f / 120.0f).ok());
    }
    angle = world.get_hinge_angle(hinge.value());
    ASTRAL_REQUIRE(angle.ok());
    ASTRAL_CHECK(angle.value() < math::radians(0.0f));
    ASTRAL_CHECK(angle.value() > math::radians(-16.0f));

    // Destroying body automatically cleans up attached constraint safely.
    world.destroy_body(flipper.value());
    ASTRAL_CHECK(!world.get_hinge_angle(hinge.value()).ok());
    ASTRAL_REQUIRE(world.step(1.0f / 120.0f).ok());
}

ASTRAL_TEST(physics_slider_spring_plunger) {
    PhysicsWorldDesc wdesc{};
    wdesc.gravity = math::Vec3::zero();
    auto world_res = PhysicsWorld::create(wdesc);
    ASTRAL_REQUIRE(world_res.ok());
    PhysicsWorld& world = *world_res.value();

    auto plunger_shape = world.create_shape(ShapeDesc::box({0.02f, 0.02f, 0.05f}));
    ASTRAL_REQUIRE(plunger_shape.ok());
    BodyDesc pd{};
    pd.shape = plunger_shape.value();
    pd.motion_type = MotionType::Dynamic;
    pd.position = {0.0f, 0.0f, 0.0f}; // Rest position at anchor
    pd.mass_override = 0.25f;
    auto plunger = world.create_body(pd);
    ASTRAL_REQUIRE(plunger.ok());

    SliderConstraintDesc sd{};
    sd.body_b = plunger.value();
    sd.anchor = {0.0f, 0.0f, 0.0f};
    sd.slider_axis = math::Vec3::unit_z();
    sd.normal_axis = math::Vec3::unit_y();
    sd.min_limit = -0.02f;
    sd.max_limit = 0.20f;
    sd.motor_mode = MotorMode::Position;
    sd.max_force = 200.0f;
    sd.target_position = 0.15f; // Pull plunger back along +Z
    sd.spring_frequency = 12.0f;
    sd.spring_damping = 0.7f;
    auto slider = world.create_slider(sd);
    ASTRAL_REQUIRE(slider.ok());

    for (int i = 0; i < 40; ++i) {
        ASTRAL_REQUIRE(world.step(1.0f / 120.0f).ok());
    }
    auto pulled_pos = world.get_slider_position(slider.value());
    ASTRAL_REQUIRE(pulled_pos.ok());
    ASTRAL_CHECK(pulled_pos.value() > 0.10f);

    // Release plunger spring back to 0.0f!
    ASTRAL_REQUIRE(world.set_slider_motor_target_position(slider.value(), 0.0f).ok());
    for (int i = 0; i < 40; ++i) {
        ASTRAL_REQUIRE(world.step(1.0f / 120.0f).ok());
    }
    auto tf = world.get_transform(plunger.value());
    ASTRAL_REQUIRE(tf.ok());
    ASTRAL_CHECK(tf.value().position.z < 0.04f);
}

ASTRAL_TEST(physics_sensors_layers_queries_and_fti) {
    core::JobSystem jobs({.compute_workers = 2U, .async_workers = 1U, .io_workers = 1U});
    PhysicsWorldDesc wdesc{};
    wdesc.gravity = {0.0f, -10.0f, 0.0f};
    wdesc.job_system = &jobs;
    auto world_res = PhysicsWorld::create(wdesc);
    ASTRAL_REQUIRE(world_res.ok());
    PhysicsWorld& world = *world_res.value();

    auto box_shape = world.create_shape(ShapeDesc::box({0.5f, 0.5f, 0.5f}));
    auto sphere_shape = world.create_shape(ShapeDesc::sphere(0.2f));
    ASTRAL_REQUIRE(box_shape.ok() && sphere_shape.ok());

    BodyDesc sens_desc{};
    sens_desc.shape = box_shape.value();
    sens_desc.motion_type = MotionType::Static;
    sens_desc.is_sensor = true;
    sens_desc.collision_layer = 1U;
    sens_desc.collision_mask = 1U << 0U;
    sens_desc.user_data = 55U;
    auto sensor = world.create_body(sens_desc);
    ASTRAL_REQUIRE(sensor.ok());

    BodyDesc ball_desc{};
    ball_desc.shape = sphere_shape.value();
    ball_desc.motion_type = MotionType::Dynamic;
    ball_desc.position = {0.0f, 0.85f, 0.0f};
    ball_desc.collision_layer = 0U;
    ball_desc.collision_mask = (1U << 0U) | (1U << 1U);
    ball_desc.user_data = 99U;
    auto ball = world.create_body(ball_desc);
    ASTRAL_REQUIRE(ball.ok());

    QueryFilter sens_excluded{};
    sens_excluded.layer_mask = 1U << 1U;
    sens_excluded.include_sensors = false;
    ASTRAL_CHECK(
        !world.raycast({{0.0f, 2.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 5.0f}, sens_excluded).hit);

    QueryFilter sens_included{};
    sens_included.layer_mask = 1U << 1U;
    sens_included.include_sensors = true;
    const RayHit hit_sens =
        world.raycast({{0.0f, 2.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 5.0f}, sens_included);
    ASTRAL_CHECK(hit_sens.hit && hit_sens.body == sensor.value() && hit_sens.user_data == 55U);

    QueryFilter layer0_only{};
    layer0_only.layer_mask = 1U << 0U;
    std::vector<Ray> batch(24U, Ray{{0.0f, 2.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 5.0f});
    const auto batch_hits = world.raycast_batch(batch, layer0_only);
    ASTRAL_REQUIRE(batch_hits.size() == 24U);
    for (const auto& h : batch_hits) {
        ASTRAL_CHECK(h.hit && h.body == ball.value() && h.user_data == 99U);
    }

    const SweepHit sweep =
        world.sphere_cast({0.0f, 2.0f, 0.0f}, 0.1f, {0.0f, -1.0f, 0.0f}, 5.0f, layer0_only);
    ASTRAL_CHECK(sweep.hit && sweep.body == ball.value());

    const SweepHit box_hit =
        world.box_cast({0.0f, 2.0f, 0.0f}, {0.1f, 0.1f, 0.1f}, math::Quat::identity(),
                       {0.0f, -1.0f, 0.0f}, 5.0f, layer0_only);
    ASTRAL_CHECK(box_hit.hit && box_hit.body == ball.value());

    const auto overlaps = world.overlap_sphere({0.0f, 0.85f, 0.0f}, 0.3f, layer0_only);
    ASTRAL_CHECK(overlaps.size() == 1U && overlaps[0].body == ball.value());

    bool entered = false;
    bool exited = false;
    for (int i = 0; i < 90; ++i) {
        const auto before = world.get_transform(ball.value());
        ASTRAL_REQUIRE(world.step(1.0f / 60.0f).ok());
        const auto after = world.get_transform(ball.value());
        const auto mid = world.get_interpolated_transform(ball.value(), 0.5f);
        ASTRAL_REQUIRE(before.ok() && after.ok() && mid.ok());
        const float expected_y = 0.5f * (before.value().position.y + after.value().position.y);
        ASTRAL_CHECK(std::abs(mid.value().position.y - expected_y) < 1.0e-4f);

        for (const auto& ev : world.contact_events()) {
            if (ev.type == ContactEventType::SensorEnter) {
                entered = true;
            } else if (ev.type == ContactEventType::SensorExit) {
                exited = true;
            }
        }
    }
    ASTRAL_CHECK(entered);
    ASTRAL_CHECK(exited);
}

ASTRAL_TEST(physics_deterministic_repeatability_and_mesh_convex_shapes) {
    auto run_sim = []() -> math::Vec3 {
        PhysicsWorldDesc wdesc{};
        wdesc.gravity = {0.0f, -9.81f, 0.0f};
        auto w = PhysicsWorld::create(wdesc);
        ASTRAL_REQUIRE(w.ok());

        ShapeDesc mesh_d{};
        mesh_d.type = ShapeType::Mesh;
        mesh_d.vertices = {
            {-5.0f, 0.0f, -5.0f}, {5.0f, 0.0f, -5.0f}, {5.0f, 0.0f, 5.0f}, {-5.0f, 0.0f, 5.0f}};
        mesh_d.indices = {0U, 2U, 1U, 0U, 3U, 2U};
        auto floor_s = w.value()->create_shape(mesh_d);
        auto ball_s = w.value()->create_shape(ShapeDesc::sphere(0.05f));
        ASTRAL_REQUIRE(floor_s.ok() && ball_s.ok());

        BodyDesc fd{};
        fd.shape = floor_s.value();
        fd.broad_phase_layer = BroadPhaseLayer::StaticLarge;
        fd.restitution = 0.7f;
        (void)w.value()->create_body(fd);

        // Concave mesh cannot be Dynamic.
        BodyDesc invalid_dyn{};
        invalid_dyn.shape = floor_s.value();
        invalid_dyn.motion_type = MotionType::Dynamic;
        ASTRAL_CHECK(!w.value()->create_body(invalid_dyn).ok());

        BodyDesc bd{};
        bd.shape = ball_s.value();
        bd.motion_type = MotionType::Dynamic;
        bd.motion_quality = MotionQuality::LinearCast;
        bd.position = {0.2f, 1.5f, -0.1f};
        bd.linear_velocity = {1.5f, 0.0f, -0.8f};
        bd.restitution = 0.7f;
        auto ball = w.value()->create_body(bd);
        ASTRAL_REQUIRE(ball.ok());
        for (int i = 0; i < 120; ++i) {
            ASTRAL_REQUIRE(w.value()->step(1.0f / 120.0f).ok());
        }
        return w.value()->get_transform(ball.value()).value().position;
    };

    const math::Vec3 p1 = run_sim();
    const math::Vec3 p2 = run_sim();
    ASTRAL_CHECK(p1.x == p2.x && p1.y == p2.y && p1.z == p2.z);
    ASTRAL_CHECK(p1.y >= 0.0f);
}

ASTRAL_TEST(physics_ccd_fast_ball_triggers_thin_drain_sensor) {
    PhysicsWorldDesc wdesc{};
    wdesc.gravity = math::Vec3::zero();
    auto wres = PhysicsWorld::create(wdesc);
    ASTRAL_REQUIRE(wres.ok());
    PhysicsWorld& world = *wres.value();

    auto drain_shape = world.create_shape(ShapeDesc::box({1.0f, 1.0f, 0.005f}));
    auto ball_shape = world.create_shape(ShapeDesc::sphere(0.0135f));
    ASTRAL_REQUIRE(drain_shape.ok() && ball_shape.ok());

    BodyDesc dd{};
    dd.shape = drain_shape.value();
    dd.motion_type = MotionType::Static;
    dd.is_sensor = true;
    dd.user_data = 777U;
    ASTRAL_REQUIRE(world.create_body(dd).ok());

    BodyDesc bd{};
    bd.shape = ball_shape.value();
    bd.motion_type = MotionType::Dynamic;
    bd.motion_quality = MotionQuality::LinearCast;
    bd.position = {0.0f, 0.0f, 0.20f};
    bd.linear_velocity = {0.0f, 0.0f, -50.0f};
    bd.linear_damping = 0.0f;
    bd.user_data = 888U;
    ASTRAL_REQUIRE(world.create_body(bd).ok());

    // Single 1/120 s step moves 0.417 m across z=0 without discrete overlap at either endpoint!
    ASTRAL_REQUIRE(world.step(1.0f / 120.0f).ok());
    bool saw_enter = false;
    bool saw_exit = false;
    for (const auto& ev : world.contact_events()) {
        const bool pair_ok = (ev.user_data_a == 888U && ev.user_data_b == 777U) ||
                             (ev.user_data_a == 777U && ev.user_data_b == 888U);
        if (ev.type == ContactEventType::SensorEnter && pair_ok) {
            saw_enter = true;
        }
        if (ev.type == ContactEventType::SensorExit && pair_ok) {
            saw_exit = true;
        }
    }
    ASTRAL_CHECK(saw_enter);
    ASTRAL_CHECK(saw_exit);
}

ASTRAL_TEST(physics_hardening_regressions) {
    const float qnan = std::numeric_limits<float>::quiet_NaN();

    // 1. Solver tuning validation (#9).
    PhysicsWorldDesc bad_world{};
    bad_world.position_steps = 256U;
    ASTRAL_CHECK(!PhysicsWorld::create(bad_world).ok());

    // 2. Single-worker Compute job calling step() + shutdown() safely (#1).
    {
        core::JobSystem one_worker({.compute_workers = 1U, .async_workers = 1U, .io_workers = 1U});
        core::JobCounter done;
        bool ok = false;
        one_worker.dispatch(
            [&one_worker, &ok]() {
                PhysicsWorldDesc d{};
                d.job_system = &one_worker;
                auto w = PhysicsWorld::create(d);
                if (!w) {
                    return;
                }
                auto s = w.value()->create_shape(ShapeDesc::sphere(0.1f));
                BodyDesc bd{};
                bd.shape = s.value();
                bd.motion_type = MotionType::Dynamic;
                bd.position = {0.0f, 1.0f, 0.0f};
                (void)w.value()->create_body(bd);
                for (int i = 0; i < 4; ++i) {
                    if (!w.value()->step(1.0f / 60.0f).ok()) {
                        return;
                    }
                }
                w.value()->shutdown();
                ok = true;
            },
            &done, core::JobPool::Compute);
        one_worker.wait(done);
        ASTRAL_CHECK(ok);
    }

    // 3. Pending velocity/transform setters + concurrent const queries + destroyed-body SensorExit
    //    payload preservation + invalid constraint/query/kinematic-mesh checks
    //    (#2,#3,#4,#5,#6,#7,#10).
    auto wres = PhysicsWorld::create({});
    ASTRAL_REQUIRE(wres.ok());
    PhysicsWorld& world = *wres.value();

    auto box_s = world.create_shape(ShapeDesc::box({0.5f, 0.5f, 0.5f}));
    auto ball_s = world.create_shape(ShapeDesc::sphere(0.15f));
    ShapeDesc mesh_d{};
    mesh_d.type = ShapeType::Mesh;
    mesh_d.vertices = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
    mesh_d.indices = {0U, 1U, 2U};
    auto mesh_s = world.create_shape(mesh_d);
    ASTRAL_REQUIRE(box_s.ok() && ball_s.ok() && mesh_s.ok());

    // Kinematic mesh rejected (#7) and collision_layer >= 32 rejected (#5).
    BodyDesc km{};
    km.shape = mesh_s.value();
    km.motion_type = MotionType::Kinematic;
    ASTRAL_CHECK(!world.create_body(km).ok());
    BodyDesc bad_layer{};
    bad_layer.shape = box_s.value();
    bad_layer.collision_layer = 32U;
    ASTRAL_CHECK(!world.create_body(bad_layer).ok());

    // Pending body set_linear_velocity + set_transform(..., true) + destroy (#2).
    BodyDesc pend{};
    pend.shape = ball_s.value();
    pend.motion_type = MotionType::Dynamic;
    pend.start_active = false;
    auto pb = world.create_body(pend);
    ASTRAL_REQUIRE(pb.ok());
    ASTRAL_CHECK(world.set_linear_velocity(pb.value(), {1.0f, 0.0f, 0.0f}).ok());
    ASTRAL_CHECK(
        world.set_transform(pb.value(), {0.0f, 2.0f, 0.0f}, math::Quat::identity(), true).ok());
    world.destroy_body(pb.value());

    // SensorExit retains destroyed body's user_data (#4).
    BodyDesc sens{};
    sens.shape = box_s.value();
    sens.is_sensor = true;
    sens.user_data = 404U;
    auto sh = world.create_body(sens);
    BodyDesc dyn{};
    dyn.shape = ball_s.value();
    dyn.motion_type = MotionType::Dynamic;
    dyn.user_data = 909U;
    auto dh = world.create_body(dyn);
    ASTRAL_REQUIRE(sh.ok() && dh.ok());

    // Static move_kinematic rejected (#7), bad constraint limits/same-body/NaN rejected (#6).
    ASTRAL_CHECK(
        !world.move_kinematic(sh.value(), {0.0f, 1.0f, 0.0f}, math::Quat::identity(), 0.016f).ok());
    HingeConstraintDesc bad_h{};
    bad_h.body_a = dh.value();
    bad_h.body_b = dh.value();
    ASTRAL_CHECK(!world.create_hinge(bad_h).ok());
    bad_h.body_a = {};
    bad_h.min_angle_rad = 0.1f;
    bad_h.max_angle_rad = 1.0f;
    ASTRAL_CHECK(!world.create_hinge(bad_h).ok());

    // Concurrent const queries on newly created pending body (#3) + NaN queries (#10).
    std::thread t1([&]() {
        (void)world.raycast({{0.0f, 2.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 5.0f});
        ASTRAL_CHECK(!world
                          .box_cast({0.0f, 0.0f, 0.0f}, {qnan, qnan, qnan}, math::Quat::identity(),
                                    {0.0f, -1.0f, 0.0f}, 5.0f)
                          .hit);
    });
    std::thread t2([&]() {
        (void)world.overlap_sphere({0.0f, 0.0f, 0.0f}, 1.0f);
        ASTRAL_CHECK(world.overlap_sphere({qnan, 0.0f, 0.0f}, 1.0f).empty());
    });
    t1.join();
    t2.join();

    // Enter sensor -> destroy dynamic body -> next step emits SensorExit with user_data 909!
    ASTRAL_REQUIRE(world.step(1.0f / 60.0f).ok());
    world.destroy_body(dh.value());
    ASTRAL_REQUIRE(world.step(1.0f / 60.0f).ok());
    bool exit_kept_payload = false;
    for (const auto& ev : world.contact_events()) {
        if (ev.type == ContactEventType::SensorExit &&
            ((ev.user_data_a == 909U && ev.user_data_b == 404U) ||
             (ev.user_data_a == 404U && ev.user_data_b == 909U))) {
            exit_kept_payload = true;
        }
    }
    ASTRAL_CHECK(exit_kept_payload);

    // 4. Pass-2/3 regressions: hinge [-4,4] & [0,0] with a LIVE endpoint, oversized max_bodies
    //    preserves live world, overflowing FLT_MAX quat rejected against a real hittable box,
    //    deadlock-free raycast_batch under queued mutator, and CCD sensor sweep collision_group.
    BodyDesc live_d{};
    live_d.shape = ball_s.value();
    live_d.motion_type = MotionType::Dynamic;
    live_d.position = {3.0f, 0.0f, 0.0f};
    auto live_b = world.create_body(live_d);
    ASTRAL_REQUIRE(live_b.ok());
    bad_h.body_a = {};
    bad_h.body_b = live_b.value();
    bad_h.min_angle_rad = -4.0f;
    bad_h.max_angle_rad = 4.0f;
    ASTRAL_CHECK(!world.create_hinge(bad_h).ok());
    bad_h.min_angle_rad = 0.0f;
    bad_h.max_angle_rad = 0.0f;
    ASTRAL_CHECK(!world.create_hinge(bad_h).ok());

    PhysicsWorldDesc huge{};
    huge.max_bodies = 0xFFFFFFFFU;
    ASTRAL_CHECK(!world.init(huge).ok());
    ASTRAL_CHECK(world.is_initialized() && world.body_exists(sh.value()));

    BodyDesc target_box{};
    target_box.shape = box_s.value();
    target_box.position = {10.0f, -2.0f, 0.0f};
    ASTRAL_REQUIRE(world.create_body(target_box).ok());
    ASTRAL_CHECK(world
                     .box_cast({10.0f, 0.0f, 0.0f}, {0.1f, 0.1f, 0.1f}, math::Quat::identity(),
                               {0.0f, -1.0f, 0.0f}, 5.0f)
                     .hit);
    const float flt_max = std::numeric_limits<float>::max();
    ASTRAL_CHECK(!world
                      .box_cast({10.0f, 0.0f, 0.0f}, {0.1f, 0.1f, 0.1f},
                                {flt_max, 0.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 5.0f)
                      .hit);

    // Deadlock regression: 1 Compute worker + queued set_gravity + 16-ray batch from main thread.
    {
        core::JobSystem one_w({.compute_workers = 1U, .async_workers = 1U, .io_workers = 1U});
        PhysicsWorldDesc wd{};
        wd.job_system = &one_w;
        auto w2 = PhysicsWorld::create(wd);
        ASTRAL_REQUIRE(w2.ok());
        core::JobCounter c;
        PhysicsWorld* wp = w2.value().get();
        one_w.dispatch([wp]() { wp->set_gravity({0.0f, -5.0f, 0.0f}); }, &c,
                       core::JobPool::Compute);
        std::vector<Ray> rays(16U, Ray{{0.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 3.0f});
        const auto hits = wp->raycast_batch(rays);
        ASTRAL_CHECK(hits.size() == 16U);
        one_w.wait(c);
    }

    // CCD sweep respects same collision_group exclusion.
    {
        PhysicsWorldDesc wd{};
        wd.gravity = math::Vec3::zero();
        auto w3 = PhysicsWorld::create(wd);
        ASTRAL_REQUIRE(w3.ok());
        auto dshape = w3.value()->create_shape(ShapeDesc::box({1.0f, 1.0f, 0.005f}));
        auto bshape = w3.value()->create_shape(ShapeDesc::sphere(0.0135f));
        BodyDesc sd{};
        sd.shape = dshape.value();
        sd.is_sensor = true;
        sd.collision_group = 42U;
        ASTRAL_REQUIRE(w3.value()->create_body(sd).ok());
        BodyDesc bd{};
        bd.shape = bshape.value();
        bd.motion_type = MotionType::Dynamic;
        bd.motion_quality = MotionQuality::LinearCast;
        bd.position = {0.0f, 0.0f, 0.2f};
        bd.linear_velocity = {0.0f, 0.0f, -50.0f};
        bd.collision_group = 42U;
        ASTRAL_REQUIRE(w3.value()->create_body(bd).ok());
        ASTRAL_REQUIRE(w3.value()->step(1.0f / 120.0f).ok());
        ASTRAL_CHECK(w3.value()->contact_events().empty());
    }
}

ASTRAL_TEST_MAIN()
