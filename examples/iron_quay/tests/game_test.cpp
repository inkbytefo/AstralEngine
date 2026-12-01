#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "game.hpp"
#include "features/skirmish/skirmish.hpp"

#include <astral/script/script.hpp>
#include <cmath>

using namespace astral;
using namespace quay;

namespace {

void play(App& app, std::uint32_t frames) {
    IronQuay game;
    app.run_frames(game, frames);
    REQUIRE(app.context().singleton<Match>());
    CHECK(app.context().scripts->take_errors().empty());
}

App make_app(std::span<const InputScriptEvent> input = {}) {
    return App({.headless = true, .fixed_timestep = 1.0f / 60.0f, .worker_threads = 2,
                .asset_root = ASTRAL_GAME_ASSETS, .hot_reload = false, .input_script = input});
}

} // namespace

TEST_CASE("the opening pulse burst scores once and reload transfers the spent rounds") {
    const InputScriptEvent input[] = {{1, Key::F}, {18, Key::F, false}, {20, Key::R}, {21, Key::R, false}};
    auto app = make_app(input);
    play(app, 115);

    const auto& match = *app.context().singleton<Match>();
    const auto& p = *app.context().singleton<Player>();
    const auto& cfg = *app.context().singleton<Tuning>();
    CHECK(match.score == 1);
    CHECK(p.ammo == cfg.magazine);
    CHECK(p.reserve == cfg.reserve - 3);
    CHECK(p.reload == 0);
    CHECK(p.health == cfg.max_health);
    CHECK(match.time_left == doctest::Approx(cfg.round_seconds - 115.0f / 60.0f).epsilon(0.00001));
}

TEST_CASE("the character capsule stops at a cover block") {
    const InputScriptEvent input[] = {{2, Key::D}};
    auto app = make_app(input);
    play(app, 180);

    app.world().each<const Transform, const Player>([](const Transform& t, const Player& p) {
        CHECK(t.position.x > 3.0f);
        CHECK(t.position.x < 6.0f);
        CHECK(std::abs(t.position.y - p.spawn.y) < 0.1f);
    });
}

TEST_CASE("a finished round rejects fire and a single Enter resets the match") {
    struct Scenario final : IronQuay {
        void on_start(Context& ctx) override {
            IronQuay::on_start(ctx);
            ctx.singleton_mut<Match>()->time_left = 0.01f;
        }
    };
    const InputScriptEvent input[] = {{1, Key::F}, {15, Key::F, false}, {24, Key::Enter}, {25, Key::Enter, false}};
    auto app = make_app(input);
    Scenario game;
    app.run_frames(game, 36);
    REQUIRE(app.context().singleton<Match>());
    CHECK(app.context().scripts->take_errors().empty());
    const auto& match = *app.context().singleton<Match>();
    const auto& cfg = *app.context().singleton<Tuning>();
    CHECK_FALSE(match.finished);
    CHECK(match.score == 0);
    CHECK(match.deaths == 0);
    CHECK(match.time_left > cfg.round_seconds - 0.25f);
    CHECK(app.context().singleton<Player>()->ammo == cfg.magazine);
}

TEST_CASE("a forward sprint jump leaves the ground and advances the character") {
    const InputScriptEvent input[] = {{2, Key::LeftShift}, {2, Key::W}, {8, Key::Space}, {9, Key::Space, false}};
    auto app = make_app(input);
    play(app, 24);

    app.world().each<const Transform, const Player>([](const Transform& t, const Player& p) {
        CHECK(t.position.z < p.spawn.z - 2.5f);
        CHECK(t.position.y > 0.8f);
    });
}

TEST_CASE("solid cover intercepts pulse shots and prevents return fire") {
    struct BehindCover final : IronQuay {
        void on_start(Context& ctx) override {
            IronQuay::on_start(ctx);
            ctx.singleton_mut<Player>()->shield = 0;
            ctx.world.create(Transform{.position = {0, 1.25f, 11}},
                RigidBody{.desc = {.shape = ShapeDesc::box({3, 1.25f, 0.4f}), .motion = MotionType::Static, .layer = 1}});
        }
    };
    const InputScriptEvent input[] = {{1, Key::F}, {32, Key::F, false}};
    auto app = make_app(input);
    BehindCover game;
    app.run_frames(game, 100);
    CHECK(app.context().scripts->take_errors().empty());
    CHECK(app.context().singleton<Match>()->score == 0);
    CHECK(app.context().singleton<Player>()->health == app.context().singleton<Tuning>()->max_health);
    CHECK(app.context().singleton<Player>()->ammo < app.context().singleton<Tuning>()->magazine);
}

TEST_CASE("an exposed operator can be knocked out and respawns once with full gear") {
    struct Exposed final : IronQuay {
        void on_start(Context& ctx) override {
            IronQuay::on_start(ctx);
            auto* p = ctx.singleton_mut<Player>();
            p->health = 1;
            p->shield = 0;
        }
    };
    auto app = make_app();
    Exposed game;
    app.run_frames(game, 235);
    CHECK(app.context().scripts->take_errors().empty());
    const auto& p = *app.context().singleton<Player>();
    const auto& cfg = *app.context().singleton<Tuning>();
    CHECK(app.context().singleton<Match>()->deaths == 1);
    CHECK(p.health == cfg.max_health);
    CHECK(p.ammo == cfg.magazine);
    CHECK(p.shield > 0);
}

TEST_CASE("the yard scene uses block sizes for collision and places the operator and patrols") {
    auto app = make_app();
    play(app, 1);
    auto& world = app.world();
    const Entity cover = find_by_name(world, "mid-cover-south");
    REQUIRE(cover.valid());
    const auto* mesh = world.get<const PrimitiveMesh>(cover);
    const auto* transform = world.get<const Transform>(cover);
    const auto* body = world.get<const RigidBody>(cover);
    REQUIRE(mesh != nullptr);
    REQUIRE(transform != nullptr);
    REQUIRE(body != nullptr);
    CHECK(mesh->material_file == "materials/grid-cover.material");
    CHECK(body->desc.shape.half_extents == transform->scale * 0.5f);
    CHECK(body->desc.motion == MotionType::Static);
    CHECK(body->desc.layer == 1);
    CHECK(app.context().physics->valid(body->handle));

    const Entity player = find_by_name(world, "operator");
    REQUIRE(world.has<CharacterController>(player));
    const auto* p = world.get<const Player>(player);
    REQUIRE(p != nullptr);
    CHECK(p->spawn == Vec3{0, 0.035f, 14});

    int sentinels = 0;
    world.each<const Sentinel, const RigidBody>([&](const Sentinel& bot, const RigidBody& collider) {
        ++sentinels;
        CHECK(bot.health == app.context().singleton<Tuning>()->bot_health);
        CHECK(bot.home != bot.patrol);
        CHECK(collider.desc.motion == MotionType::Kinematic);
    });
    CHECK(sentinels == 5);
}
