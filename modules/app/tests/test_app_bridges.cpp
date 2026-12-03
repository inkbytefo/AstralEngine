#include "astral/app/app.hpp"
#include "astral/app/asset_render_bridge.hpp"
#include "astral/assets/importers.hpp"
#include "astral/core/reflect.hpp"
#include "astral/render/render_scene.hpp"
#include "astral/rhi/device.hpp"
#include "astral/script/types.hpp"
#include "astral/world/components.hpp"

#include "astral_test.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace astral;

namespace {

class BridgePhysicsGame final : public app::IGame {
public:
    world::Entity wall{};
    world::Entity ball{};
    world::Entity kin{};
    render::RenderObjectHandle ball_ro{};
    std::unique_ptr<rhi::IDevice> null_dev;
    std::unique_ptr<render::RenderScene> scene;

    void on_init(app::EngineServices& s) override {
        rhi::DeviceDesc dd{};
        dd.backend = rhi::BackendType::Null;
        dd.headless = true;
        auto dev_res = rhi::create_device(dd);
        ASTRAL_REQUIRE(dev_res.ok());
        null_dev = std::move(dev_res.value());
        scene = std::make_unique<render::RenderScene>(*null_dev);

        auto mesh = app::upload_mesh_to_scene(
            *scene, assets::make_box_mesh({0.25f, 0.25f, 0.25f}, "TestBall"));
        ASTRAL_REQUIRE(mesh.ok());
        const render::MaterialProxyHandle mat = scene->create_material({});
        ball_ro = scene->create_object({mesh.value(), mat, math::Mat4::identity(), true, true});

        auto* pw = s.physics();
        auto* pb = s.physics_bridge();
        ASTRAL_REQUIRE(pw != nullptr && pb != nullptr);

        auto wall_sh = pw->create_shape(physics::ShapeDesc::box({2.0f, 1.0f, 0.04f}));
        auto ball_sh = pw->create_shape(physics::ShapeDesc::sphere(0.25f));
        auto kin_sh = pw->create_shape(physics::ShapeDesc::box({0.5f, 0.1f, 0.5f}));
        ASTRAL_REQUIRE(wall_sh.ok() && ball_sh.ok() && kin_sh.ok());

        physics::BodyDesc wd{};
        wd.shape = wall_sh.value();
        wd.motion_type = physics::MotionType::Static;
        wd.position = {0.0f, 0.5f, -1.0f};
        auto wb = pw->create_body(wd);

        physics::BodyDesc bd{};
        bd.shape = ball_sh.value();
        bd.motion_type = physics::MotionType::Dynamic;
        bd.motion_quality = physics::MotionQuality::LinearCast;
        bd.broad_phase_layer = physics::BroadPhaseLayer::Dynamic;
        bd.position = {0.0f, 0.5f, 0.5f};
        bd.linear_velocity = {0.0f, 0.0f, -24.0f};
        bd.restitution = 0.8f;
        bd.gravity_factor = 0.0f;
        auto bb = pw->create_body(bd);

        physics::BodyDesc kd{};
        kd.shape = kin_sh.value();
        kd.motion_type = physics::MotionType::Kinematic;
        kd.broad_phase_layer = physics::BroadPhaseLayer::Dynamic;
        kd.position = {3.0f, 0.2f, 0.0f};
        auto kb = pw->create_body(kd);
        ASTRAL_REQUIRE(wb.ok() && bb.ok() && kb.ok());

        auto& w = s.world();
        wall = w.spawn();
        w.add<world::LocalTransform>(
            wall, {math::Transform{wd.position, math::Quat::identity(), math::Vec3::one()}});
        pb->bind_entity_body(wall, wb.value(), physics::MotionType::Static, false);

        ball = w.spawn();
        w.add<world::LocalTransform>(
            ball, {math::Transform{bd.position, math::Quat::identity(), math::Vec3::one()}});
        w.add<world::WorldTransform>(ball);
        w.add<app::RenderObjectBinding>(ball, {ball_ro, {2.0f, 2.0f, 2.0f}});
        pb->bind_entity_body(ball, bb.value(), physics::MotionType::Dynamic, true);

        kin = w.spawn();
        w.add<world::LocalTransform>(
            kin, {math::Transform{kd.position, math::Quat::identity(), math::Vec3::one()}});
        pb->bind_entity_body(kin, kb.value(), physics::MotionType::Kinematic, false);
    }

    void on_shutdown(app::EngineServices&) override {
        scene.reset();
        null_dev.reset();
    }
};

class BridgeAudioScriptGame final : public app::IGame {
public:
    world::Entity paddle{};
    world::Entity ball{};
    physics::ConstraintHandle hinge{};

    void on_init(app::EngineServices& s) override {
        ASTRAL_REQUIRE(s.audio_bridge() != nullptr && s.physics() != nullptr &&
                       s.physics_bridge() != nullptr && s.script() != nullptr);
        s.audio_bridge()->register_default_synth_presets();
        s.input_map().bind("flip", platform::InputBinding::key(platform::KeyCode::Space));

        auto& w = s.world();
        auto listener = w.spawn();
        w.add<world::LocalTransform>(listener);
        w.add<world::WorldTransform>(listener);
        w.add<app::AudioListenerComponent>(listener);

        auto* pw = s.physics();
        auto pad_sh = pw->create_shape(physics::ShapeDesc::box({0.4f, 0.1f, 0.1f}));
        auto ball_sh = pw->create_shape(physics::ShapeDesc::sphere(0.15f));
        ASTRAL_REQUIRE(pad_sh.ok() && ball_sh.ok());

        physics::BodyDesc pd{};
        pd.shape = pad_sh.value();
        pd.motion_type = physics::MotionType::Dynamic;
        pd.broad_phase_layer = physics::BroadPhaseLayer::Dynamic;
        pd.position = {0.4f, 1.0f, 0.0f};
        pd.gravity_factor = 0.0f;
        auto pb_h = pw->create_body(pd);

        physics::BodyDesc bd{};
        bd.shape = ball_sh.value();
        bd.motion_type = physics::MotionType::Dynamic;
        bd.broad_phase_layer = physics::BroadPhaseLayer::Dynamic;
        bd.position = {0.0f, 2.0f, 0.0f};
        bd.gravity_factor = 0.0f;
        auto bb_h = pw->create_body(bd);
        ASTRAL_REQUIRE(pb_h.ok() && bb_h.ok());

        physics::HingeConstraintDesc hd{};
        hd.body_b = pb_h.value();
        hd.pivot = {0.0f, 1.0f, 0.0f};
        hd.hinge_axis = math::Vec3::unit_y();
        hd.normal_axis = math::Vec3::unit_x();
        hd.min_angle_rad = -0.8f;
        hd.max_angle_rad = 0.8f;
        hd.motor_mode = physics::MotorMode::Position;
        hd.max_torque = 80.0f;
        auto ch = pw->create_hinge(hd);
        ASTRAL_REQUIRE(ch.ok());
        hinge = ch.value();

        paddle = w.spawn();
        w.add<world::LocalTransform>(paddle);
        s.physics_bridge()->bind_entity_body(paddle, pb_h.value(), physics::MotionType::Dynamic);
        s.physics_bridge()->bind_entity_hinge(paddle, hinge);

        ball = w.spawn();
        w.add<world::LocalTransform>(ball);
        s.physics_bridge()->bind_entity_body(ball, bb_h.value(), physics::MotionType::Dynamic);

        ASTRAL_REQUIRE(s.script()
                           ->load_module("bridge_mod", R"(
            local M = {}
            function M.on_init()
                world.define_component("PadTag", { fired = false })
                world.define_component("BallTag", { kicked = false })
            end
            function M.on_update(dt)
                if input.is_down("flip") then
                    for _, e in ipairs(world.entities_with("PadTag")) do
                        physics.set_hinge_target(e, 0.6)
                    end
                    for _, b in ipairs(world.entities_with("BallTag")) do
                        local tag = world.get(b, "BallTag")
                        if not tag.kicked then
                            physics.apply_impulse(b, vec3(0, 20, 0))
                            audio.play("bumper_ping", vec3(1, 0, -2), true, -2.0, 1.0)
                            log.info("bridge flipped")
                            world.set(b, "BallTag", { kicked = true })
                        end
                    end
                end
            end
            return M
        )")
                           .ok());
        ASTRAL_REQUIRE(s.script()
                           ->eval("local pads = {}; "
                                  "return true")
                           .ok());
    }
};

} // namespace

ASTRAL_TEST(app_physics_bridge_ccd_kinematic_fti_and_despawn_pruning) {
    app::AppConfig cfg{};
    cfg.headless = true;
    cfg.enable_gpu = false;
    cfg.enable_physics = true;
    cfg.enable_audio = false;
    cfg.enable_script = false;

    BridgePhysicsGame game;
    app::App app(cfg);
    ASTRAL_REQUIRE(app.initialize(game).ok());
    auto& s = app.services();

    size_t physics_contact_script_events = 0U;
    for (int i = 0; i < 15; ++i) {
        if (auto* klt = s.world().get_mut<world::LocalTransform>(game.kin)) {
            klt->value.position.x += 0.02f;
        }
        ASTRAL_REQUIRE(app.run_frame(1.0 / 120.0));
        if (const auto* sc = s.world().events().find_channel<script::ScriptEvent>()) {
            for (const script::ScriptEvent& ev : sc->previous()) {
                if (ev.name == "PhysicsContact") {
                    ++physics_contact_script_events;
                }
            }
        }
    }

    const auto* blt = s.world().get<world::LocalTransform>(game.ball);
    ASTRAL_REQUIRE(blt != nullptr);
    ASTRAL_CHECK(blt->value.position.z > -1.0f); // Rebounded without CCD tunneling!
    ASTRAL_CHECK(s.physics_bridge()->total_contact_events() >= 1U);
    ASTRAL_CHECK(physics_contact_script_events >= 1U);

    const auto kb = s.physics_bridge()->find_body(game.kin);
    ASTRAL_REQUIRE(kb.is_valid());
    const auto ktr = s.physics()->get_transform(kb);
    ASTRAL_REQUIRE(ktr.ok());
    ASTRAL_CHECK(ktr.value().position.x > 3.1f);

    // Step one more frame and verify FTI interpolation halfway between prev and curr.
    ASTRAL_REQUIRE(app.run_frame(1.0 / 120.0));
    const auto prev_t = s.physics_bridge()->get_entity_visual_transform(game.ball, 0.0f);
    const auto mid_t = s.physics_bridge()->get_entity_visual_transform(game.ball, 0.5f);
    const auto curr_t = s.physics_bridge()->get_entity_visual_transform(game.ball, 1.0f);
    s.physics_bridge()->sync_fti_to_render_scene(*game.scene, 0.5f);
    const auto* ro = game.scene->get_object(game.ball_ro);
    ASTRAL_REQUIRE(ro != nullptr);
    ASTRAL_CHECK_NEAR(ro->world_matrix.cols[3].z, mid_t.position.z, 1.0e-4f);
    ASTRAL_CHECK_NEAR(mid_t.position.z, 0.5f * (prev_t.position.z + curr_t.position.z), 1.0e-4f);

    ASTRAL_CHECK_NEAR(mid_t.scale.x, 2.0f, 1.0e-4f);

    // Despawning entity prunes bindings cleanly on next frame.
    ASTRAL_CHECK(s.world().despawn(game.kin));
    ASTRAL_REQUIRE(app.run_frame(1.0 / 120.0));
    ASTRAL_CHECK(!s.physics_bridge()->find_body(game.kin).is_valid());
    app.shutdown();
    ASTRAL_CHECK(app.services().physics() == nullptr);
    ASTRAL_CHECK(app.services().physics_bridge() == nullptr);
    ASTRAL_CHECK(app.services().window() == nullptr);
}

ASTRAL_TEST(app_physics_bridge_slider_and_dead_body_pruning) {
    app::AppConfig cfg{};
    cfg.headless = true;
    cfg.enable_gpu = false;
    cfg.enable_physics = true;
    cfg.enable_audio = false;
    cfg.enable_script = false;

    class EmptyGame final : public app::IGame {
    public:
        void on_init(app::EngineServices&) override {}
    };
    EmptyGame game;
    app::App app(cfg);
    ASTRAL_REQUIRE(app.initialize(game).ok());
    auto& s = app.services();

    const auto sld_sh = s.physics()->create_shape(physics::ShapeDesc::box({0.2f, 0.2f, 0.2f}));
    ASTRAL_REQUIRE(sld_sh.ok());
    physics::BodyDesc sd{};
    sd.shape = sld_sh.value();
    sd.motion_type = physics::MotionType::Dynamic;
    sd.broad_phase_layer = physics::BroadPhaseLayer::Dynamic;
    sd.position = {4.0f, 0.5f, 0.0f};
    auto sb = s.physics()->create_body(sd);
    ASTRAL_REQUIRE(sb.ok());
    physics::SliderConstraintDesc scd{};
    scd.body_b = sb.value();
    scd.anchor = {4.0f, 0.5f, 0.0f};
    scd.slider_axis = math::Vec3::unit_z();
    auto sh = s.physics()->create_slider(scd);
    ASTRAL_REQUIRE(sh.ok());
    const world::Entity slider_e = s.world().spawn();
    s.physics_bridge()->bind_entity_body(slider_e, sb.value(), physics::MotionType::Dynamic);
    s.physics_bridge()->bind_entity_slider(slider_e, sh.value());
    ASTRAL_CHECK(s.physics_bridge()->find_slider(slider_e) == sh.value());

    // Destroy body while entity stays alive: next step prunes body & attached constraints.
    s.physics()->destroy_body(sb.value());
    ASTRAL_REQUIRE(app.run_frame(1.0 / 120.0));
    ASTRAL_CHECK(!s.physics_bridge()->find_body(slider_e).is_valid());
    ASTRAL_CHECK(!s.physics_bridge()->find_slider(slider_e).is_valid());
    ASTRAL_CHECK(!s.world().has<app::SliderBinding>(slider_e));

    app.shutdown();
}

ASTRAL_TEST(app_audio_and_script_bridge_end_to_end_pcm_and_hinge) {
    app::AppConfig cfg{};
    cfg.headless = true;
    cfg.enable_gpu = false;
    cfg.enable_physics = true;
    cfg.enable_audio = true;
    cfg.enable_script = true;
    cfg.pump_null_audio = false;

    BridgeAudioScriptGame game;
    app::App app(cfg);
    ASTRAL_REQUIRE(app.initialize(game).ok());
    auto& s = app.services();

    // Attach PadTag / BallTag via dynamic component IDs.
    const world::ComponentId pad_cid = s.world().find_component_id_by_name("PadTag");
    const world::ComponentId ball_cid = s.world().find_component_id_by_name("BallTag");
    ASTRAL_REQUIRE(pad_cid != world::kInvalidComponentId && ball_cid != world::kInvalidComponentId);
    ASTRAL_REQUIRE(s.world().add_raw(game.paddle, pad_cid, nullptr) != nullptr);
    ASTRAL_REQUIRE(s.world().add_raw(game.ball, ball_cid, nullptr) != nullptr);

    s.input().inject_action("flip", 1.0f, true);
    for (int i = 0; i < 6; ++i) {
        ASTRAL_REQUIRE(app.run_frame(1.0 / 120.0));
    }

    ASTRAL_CHECK(app.script_error_count() == 0U);
    ASTRAL_CHECK(s.audio_bridge()->total_plays() >= 1U);
    ASTRAL_CHECK(s.audio_bridge()->last_played_clip() == "bumper_ping");

    const auto ang = s.physics()->get_hinge_angle(game.hinge);
    ASTRAL_REQUIRE(ang.ok());
    ASTRAL_CHECK(std::abs(ang.value()) > 0.01f);

    const auto bvel = s.physics()->get_linear_velocity(s.physics_bridge()->find_body(game.ball));
    ASTRAL_REQUIRE(bvel.ok());
    ASTRAL_CHECK(bvel.value().y > 0.5f);

    std::vector<float> pcm(4800U * 2U, 0.0f);
    ASTRAL_REQUIRE(s.audio()->render_frames(pcm).ok());
    float peak = 0.0f;
    for (float sample : pcm) {
        peak = std::max(peak, std::abs(sample));
    }
    ASTRAL_CHECK(peak > 0.01f);
    app.shutdown();
    ASTRAL_CHECK(app.services().audio() == nullptr);
    ASTRAL_CHECK(app.services().audio_bridge() == nullptr);
    ASTRAL_CHECK(app.services().script() == nullptr);
}

ASTRAL_TEST(app_audio_bridge_no_saturation_long_headless_run) {
    app::AppConfig cfg{};
    cfg.headless = true;
    cfg.enable_gpu = false;
    cfg.enable_physics = false;
    cfg.enable_audio = true;
    cfg.enable_script = false;

    class ListenerGame final : public app::IGame {
    public:
        world::Entity listener{};
        void on_init(app::EngineServices& s) override {
            ASTRAL_REQUIRE(s.audio_bridge() != nullptr);
            s.audio_bridge()->register_default_synth_presets();
            listener = s.world().spawn();
            s.world().add<world::LocalTransform>(listener);
            s.world().add<app::AudioListenerComponent>(listener);
        }
    } game;

    app::App app(cfg);
    ASTRAL_REQUIRE(app.initialize(game).ok());
    auto& s = app.services();
    for (int i = 0; i < 2150; ++i) {
        if (auto* lt = s.world().get_mut<world::LocalTransform>(game.listener)) {
            lt->value.position.x += 0.01f;
        }
        ASTRAL_REQUIRE(app.run_frame(1.0 / 120.0));
    }
    ASTRAL_CHECK(s.audio_bridge()->play_named("bumper_ping", {1.0f, 0.0f, 0.0f}, true).ok());
    ASTRAL_CHECK(
        s.audio()->set_bus_gain_db(s.audio()->built_in_bus(audio::BuiltInBus::SFX), -2.0f).ok());
    app.shutdown();
}

#if ASTRAL_ENABLE_AGENT_CONTROL
ASTRAL_TEST(app_phase4_sim_rpcs_via_agent_script) {
    const std::string script_path = "test_app_sim_rpcs.jsonl";
    {
        std::ofstream ofs(script_path, std::ios::binary | std::ios::trunc);
        ofs << R"({"jsonrpc":"2.0","id":1,"method":"physics.get_stats","params":{}})" << "\n";
        ofs << R"({"jsonrpc":"2.0","id":2,"method":"physics.raycast","params":{"origin":[0,3,0],"direction":[0,-1,0],"max_distance":10}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":3,"method":"physics.get_body_state","params":{"entity_index":2}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":4,"method":"audio.get_stats","params":{}})" << "\n";
        ofs << R"({"jsonrpc":"2.0","id":5,"method":"audio.set_bus_gain","params":{"bus":"SFX","gain_db":-3.0}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":6,"method":"audio.play_clip","params":{"clip":"bumper_ping","position":[0,1,0],"spatial":true}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":7,"method":"script.load_module","params":{"name":"rpc_m","source":"return { x = 7 }"}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":8,"method":"script.list_modules","params":{}})" << "\n";
        ofs << R"({"jsonrpc":"2.0","id":9,"method":"script.eval","params":{"source":"return 6 * 7"}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":10,"method":"script.emit_types","params":{}})" << "\n";
        ofs << R"({"jsonrpc":"2.0","id":11,"method":"physics.raycast","params":{"origin":[1e200,0,0],"direction":[0,-1,0]}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":12,"method":"engine.step","params":{"frames":2,"fixed_dt":0.0083333}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":13,"method":"engine.quit","params":{}})" << "\n";
    }

    app::AppConfig cfg{};
    cfg.headless = true;
    cfg.enable_gpu = false;
    cfg.enable_physics = true;
    cfg.enable_audio = true;
    cfg.enable_script = true;
    cfg.agent_script_path = script_path;

    BridgeAudioScriptGame game;
    app::App app(cfg);
    const int rc = app.run(game);
    std::remove(script_path.c_str());

    ASTRAL_CHECK(rc == 3);
    ASTRAL_REQUIRE(app.last_script_responses().size() == 13U);
    for (size_t i = 0U; i < 13U; ++i) {
        if (i == 10U) {
            ASTRAL_CHECK(app.last_script_responses()[i].find("\"error\"") != std::string::npos);
            ASTRAL_CHECK(app.last_script_responses()[i].find("-32602") != std::string::npos);
        } else {
            ASTRAL_CHECK(app.last_script_responses()[i].find("\"error\"") == std::string::npos);
        }
    }
    ASTRAL_CHECK(app.last_script_responses()[1].find("\"hit\":true") != std::string::npos);
    ASTRAL_CHECK(app.last_script_responses()[8].find("42") != std::string::npos);
    ASTRAL_CHECK(app.last_script_responses()[9].find("--!strict") != std::string::npos);
}
#endif

ASTRAL_TEST_MAIN()
