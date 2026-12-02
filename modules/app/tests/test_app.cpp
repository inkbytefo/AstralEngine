#include "astral/app/app.hpp"
#include "astral/core/reflect.hpp"
#include "astral/world/components.hpp"

#include "astral_test.hpp"

#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>

struct TestActor {
    float speed = 10.0f;
    int32_t jumps = 0;
};

ASTRAL_REFLECT_STRUCT(TestActor, "TestActor", ASTRAL_FIELD(TestActor, speed),
                      ASTRAL_FIELD(TestActor, jumps));

namespace {

class TestGame final : public astral::app::IGame {
public:
    astral::world::Entity player{};
    uint32_t fixed_ticks = 0U;
    uint32_t update_ticks = 0U;
    bool init_called = false;
    bool shutdown_called = false;
    bool throw_on_init = false;

    void on_init(astral::app::EngineServices& s) override {
        init_called = true;
        if (throw_on_init) {
            throw std::runtime_error("simulated init failure");
        }
        s.types().register_reflected<TestActor>();
        s.input_map().bind("move_right",
                           astral::platform::InputBinding::key(astral::platform::KeyCode::D));
        s.input_map().bind("jump",
                           astral::platform::InputBinding::key(astral::platform::KeyCode::Space));

        player = s.world().spawn();
        s.world().add<astral::world::Name>(player, astral::world::Name{"player"});
        s.world().add<astral::world::LocalTransform>(player);
        s.world().add<astral::world::WorldTransform>(player);
        s.world().add<TestActor>(player, TestActor{10.0f, 0});
    }

    void on_fixed_update(astral::app::EngineServices& s, double fixed_dt) override {
        ++fixed_ticks;
        auto* lt = s.world().get_mut<astral::world::LocalTransform>(player);
        auto* actor = s.world().get_mut<TestActor>(player);
        if (!lt || !actor) {
            return;
        }
        const float move = s.input().action_value("move_right", s.input_map());
        lt->value.position.x += move * actor->speed * static_cast<float>(fixed_dt);
        if (s.input().consume_buffered_action("jump", s.elapsed_seconds())) {
            ++actor->jumps;
        }
    }

    void on_update(astral::app::EngineServices&, double) override { ++update_ticks; }

    void on_shutdown(astral::app::EngineServices&) override { shutdown_called = true; }
};

} // namespace

ASTRAL_TEST(app_cli_arg_parsing_and_config_validation) {
    using namespace astral::app;

    AppConfig cfg;
    const char* argv[] = {
        "sandbox",         "--headless",  "--mcp-port=47888", "--max-frames",   "30",
        "--fixed-dt=0.01", "--width=800", "--height=600",     "--agent-script", "demo.jsonl"};
    ASTRAL_REQUIRE(parse_cli_args(10, argv, cfg).ok());
    ASTRAL_CHECK(cfg.headless);
    ASTRAL_CHECK(cfg.enable_mcp_tcp);
    ASTRAL_CHECK(cfg.mcp_port == 47888U);
    ASTRAL_CHECK(cfg.max_frames == 30U);
    ASTRAL_CHECK_NEAR(cfg.fixed_dt, 0.01, 1.0e-9);
    ASTRAL_CHECK(cfg.width == 800U && cfg.height == 600U);
    ASTRAL_CHECK(cfg.agent_script_path == "demo.jsonl");

    AppConfig bad;
    const char* bad_port[] = {"sandbox", "--mcp-port=70000"};
    ASTRAL_CHECK(!parse_cli_args(2, bad_port, bad).ok());
    const char* ws_dt[] = {"sandbox", "--fixed-dt= 0.05"};
    ASTRAL_CHECK(!parse_cli_args(2, ws_dt, bad).ok());
    const char* unknown[] = {"sandbox", "--bogus-flag"};
    ASTRAL_CHECK(!parse_cli_args(2, unknown, bad).ok());

    // Invalid AppConfig fields rejected in initialize().
    AppConfig invalid_cfg;
    invalid_cfg.headless = true;
    invalid_cfg.max_frame_dt = -1.0;
    TestGame g;
    App bad_app(invalid_cfg);
    ASTRAL_CHECK(!bad_app.initialize(g).ok());

    // Combining --mcp-stdio and --agent-script is rejected.
    AppConfig conflict_cfg;
    conflict_cfg.headless = true;
    conflict_cfg.enable_mcp_stdio = true;
    conflict_cfg.agent_script_path = "smoke.jsonl";
    App conflict_app(conflict_cfg);
    ASTRAL_CHECK(!conflict_app.initialize(g).ok());
}

ASTRAL_TEST(app_on_init_exception_does_not_uaf_or_call_shutdown) {
    using namespace astral::app;

    AppConfig cfg;
    cfg.headless = true;
    App app(cfg);
    bool caught = false;
    bool shutdown_invoked = false;
    {
        TestGame game;
        game.throw_on_init = true;
        try {
            (void)app.initialize(game);
        } catch (const std::runtime_error&) {
            caught = true;
        }
        shutdown_invoked = game.shutdown_called;
    }
    // `game` is now destroyed; `app` destructor/shutdown must NOT touch it!
    ASTRAL_CHECK(caught);
    ASTRAL_CHECK(!shutdown_invoked);
    ASTRAL_CHECK(!app.is_initialized());
    app.shutdown();
}

#if ASTRAL_ENABLE_AGENT_CONTROL
ASTRAL_TEST(app_headless_deterministic_step_override_and_action_release) {
    using namespace astral::app;

    const std::string script_path = "test_app_smoke_script.jsonl";
    {
        std::ofstream ofs(script_path, std::ios::binary | std::ios::trunc);
        ofs << R"({"jsonrpc":"2.0","id":1,"method":"engine.ping"})" << "\n";
        ofs << R"({"jsonrpc":"2.0","id":2,"method":"input.inject_action","params":{"action":"move_right","pressed":true}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":3,"method":"input.inject_key","params":{"key":"Space","pressed":true}})"
            << "\n";
        // Config uses default fixed_dt = 1/120, but engine.step overrides fixed_dt = 0.1!
        ofs << R"({"jsonrpc":"2.0","id":4,"method":"engine.step","params":{"frames":10,"fixed_dt":0.1}})"
            << "\n";
        // Release action with omitted 'value' must actually release (value defaults to 0.0).
        ofs << R"({"jsonrpc":"2.0","id":5,"method":"input.inject_action","params":{"action":"move_right","pressed":false}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":6,"method":"engine.step","params":{"frames":5,"fixed_dt":0.1}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":7,"method":"input.clear"})" << "\n";
        ofs << R"({"jsonrpc":"2.0","id":8,"method":"engine.quit"})" << "\n";
    }

    AppConfig cfg;
    cfg.headless = true;
    // Deliberately keep default fixed_dt = 1/120 to verify engine.step fixed_dt=0.1 override!
    cfg.agent_script_path = script_path;

    TestGame game;
    App app(cfg);
    const int rc = app.run(game);
    std::remove(script_path.c_str());

    ASTRAL_CHECK(rc == 0);
    ASTRAL_CHECK(game.init_called && game.shutdown_called);
    ASTRAL_CHECK(game.fixed_ticks == 15U);
    ASTRAL_CHECK(app.frame_index() == 15U);
    ASTRAL_REQUIRE(app.last_script_responses().size() == 8U);

    // Moved 10 * 0.1s * 10.0 = 10.0 during first 10 frames, then 0.0 during next 5 frames!
    const auto* wt = app.services().world().get<astral::world::WorldTransform>(game.player);
    ASTRAL_REQUIRE(wt != nullptr);
    const auto world_pos = wt->matrix.transform_point(astral::math::Vec3::zero());
    ASTRAL_CHECK_NEAR(world_pos.x, 10.0f, 1.0e-3f);
    ASTRAL_CHECK(app.services().world().get<TestActor>(game.player)->jumps == 1);
}
#endif

ASTRAL_TEST(app_manual_frame_stepping_and_max_frames) {
    using namespace astral::app;

    AppConfig cfg;
    cfg.headless = true;
    cfg.fixed_dt = 1.0 / 60.0;
    cfg.max_frames = 5U;
#if ASTRAL_ENABLE_AGENT_CONTROL
    cfg.enable_mcp_tcp = true;
    cfg.mcp_port = 0U;
#endif

    TestGame game;
    App app(cfg);
    ASTRAL_REQUIRE(app.initialize(game).ok());
#if ASTRAL_ENABLE_AGENT_CONTROL
    ASTRAL_CHECK(app.bound_mcp_port() != 0U);
#endif

    uint32_t frames = 0U;
    while (app.run_frame(cfg.fixed_dt)) {
        ++frames;
    }
    ++frames;
    ASTRAL_CHECK(frames == 5U);
    ASTRAL_CHECK(app.frame_index() == 5U);
    ASTRAL_CHECK(game.fixed_ticks == 5U);
    app.shutdown();
    ASTRAL_CHECK(!app.is_initialized());
    ASTRAL_CHECK(game.shutdown_called);
}

ASTRAL_TEST_MAIN()
