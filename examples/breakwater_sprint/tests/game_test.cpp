#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "game.hpp"
#include "features/race/race.hpp"

#include <astral/script/script.hpp>

using namespace astral;
using namespace sprint;

namespace {

App make_app(std::span<const InputScriptEvent> input = {}) {
    return App({.headless = true, .fixed_timestep = 1.0f / 60.0f, .worker_threads = 2,
                .asset_root = ASTRAL_GAME_ASSETS, .hot_reload = false, .input_script = input});
}

const Car& player(World& world) {
    const Car* result = nullptr;
    world.each<const Car>([&](const Car& car) {
        if (car.role == Role::Player) result = &car;
    });
    REQUIRE(result != nullptr);
    return *result;
}

void play(App& app, Breakwater& game, std::uint32_t frames) {
    app.run_frames(game, frames);
    REQUIRE(app.context().singleton<Race>() != nullptr);
    CHECK(app.context().scripts->take_errors().empty());
}

struct OnTrack : Breakwater {
    void on_start(Context& ctx) override {
        Breakwater::on_start(ctx);
        ctx.singleton_mut<Race>()->countdown = 0;
        ctx.world.each<Car>([](Car& car) {
            if (car.role != Role::Player) car.station = 800.0f + car.spawn_station * 0.02f;
        });
    }
};

} // namespace

TEST_CASE("the starting countdown holds the player while traffic runs both ways") {
    const InputScriptEvent inputs[]{{0, Key::W}};
    auto app = make_app(inputs);
    Breakwater game;
    play(app, game, 90);
    CHECK(player(app.world()).station == 0);
    CHECK(app.context().singleton<Race>()->elapsed == 0);
    CHECK(app.context().singleton<Race>()->countdown < 1.0f);
    int with_flow = 0, against_flow = 0;
    app.world().each<const Car>([&](const Car& car) {
        if (car.role != Role::Traffic || car.spawn_station < 0 || car.spawn_station > 500) return;
        if (car.direction == 1 && car.station > car.spawn_station) ++with_flow;
        if (car.direction == -1 && car.station < car.spawn_station) ++against_flow;
    });
    CHECK(with_flow > 0);
    CHECK(against_flow > 0);
}

TEST_CASE("nitro can increase race speed while steering shifts the car between lanes") {
    const InputScriptEvent inputs[]{{0, Key::W}, {120, Key::LeftShift}, {145, Key::D}, {175, Key::D, false}};
    auto app = make_app(inputs);
    OnTrack game;
    play(app, game, 270);
    const auto& p = player(app.world());
    CHECK(p.station > 100);
    CHECK(p.lane > p.spawn_lane + 1.5f);
    CHECK(p.speed > app.context().singleton<Tuning>()->top_speed);
    CHECK(p.nitro >= 0);
    CHECK(p.nitro < 0.75f);
    CHECK(app.context().singleton<Race>()->impacts == 0);
}

TEST_CASE("an oncoming car causes a single impact and reduces speed without skipping the racer forwards") {
    struct Oncoming final : OnTrack {
        void on_start(Context& ctx) override {
            OnTrack::on_start(ctx);
            bool placed = false;
            ctx.world.each<Car>([&](Car& car) {
                if (car.role == Role::Player) {
                    car.lane = -1.8f;
                    car.speed = 37;
                }
                if (!placed && car.role == Role::Traffic && car.direction == -1) {
                    placed = true;
                    car.lane = -1.8f;
                    car.station = 11;
                }
            });
        }
    };
    auto app = make_app();
    Oncoming game;
    play(app, game, 14);
    const auto& p = player(app.world());
    CHECK(app.context().singleton<Race>()->impacts == 1);
    CHECK(p.speed < 25);
    CHECK(p.station >= 0);
    CHECK(p.station < 9);
    CHECK(p.lane > -0.4f);
}

TEST_CASE("rival AI moves into the passing lane when traffic blocks its lane") {
    struct Passing final : OnTrack {
        void on_start(Context& ctx) override {
            OnTrack::on_start(ctx);
            bool rival = false, traffic = false;
            ctx.world.each<Car>([&](Car& car) {
                if (!rival && car.role == Role::Rival) {
                    rival = true;
                    car.lane = car.target_lane = 1.8f;
                    car.station = 18;
                    car.speed = 32;
                }
                if (!traffic && car.role == Role::Traffic && car.direction == 1) {
                    traffic = true;
                    car.station = 40;
                    car.lane = 1.8f;
                }
            });
        }
    };
    auto app = make_app();
    Passing game;
    play(app, game, 75);
    bool passed = false;
    app.world().each<const Car>([&](const Car& car) {
        if (car.role == Role::Rival && car.station < 200) passed = car.lane > 4.0f;
    });
    CHECK(passed);
}

TEST_CASE("crossing the finish captures the placing and restart restores the grid") {
    struct AtFinish final : OnTrack {
        void on_start(Context& ctx) override {
            OnTrack::on_start(ctx);
            ctx.world.each<Car>([](Car& car) {
                if (car.role == Role::Player) {
                    car.station = 1749.5f;
                    car.speed = 32;
                }
            });
        }
    };
    SUBCASE("finish") {
        auto app = make_app();
        AtFinish game;
        play(app, game, 60);
        const auto& r = *app.context().singleton<Race>();
        CHECK(r.finished);
        CHECK(r.position == 1);
        CHECK(player(app.world()).station == doctest::Approx(1750));
        CHECK(r.elapsed < 0.1f);
    }
    SUBCASE("restart") {
        const InputScriptEvent inputs[]{{45, Key::R}, {46, Key::R, false}};
        auto app = make_app(inputs);
        AtFinish game;
        play(app, game, 60);
        const auto& r = *app.context().singleton<Race>();
        CHECK_FALSE(r.finished);
        CHECK(r.position == r.entrants);
        CHECK(r.countdown > 2);
        CHECK(player(app.world()).station == 0);
        CHECK(player(app.world()).nitro == 1);
    }
}

TEST_CASE("handbrake lowers speed and carries more lateral motion than steering alone") {
    struct Rolling final : OnTrack {
        void on_start(Context& ctx) override {
            OnTrack::on_start(ctx);
            ctx.world.each<Car>([](Car& c) { if (c.role == Role::Player) c.speed = 35; });
        }
    };
    const InputScriptEvent steering[]{{0, Key::W}, {0, Key::D}};
    const InputScriptEvent handbrake[]{{0, Key::W}, {0, Key::D}, {0, Key::Space}};
    auto normal = make_app(steering);
    auto drifting = make_app(handbrake);
    Rolling normal_run, drift_run;
    play(normal, normal_run, 22);
    play(drifting, drift_run, 22);
    const auto& grip = player(normal.world());
    const auto& slip = player(drifting.world());
    CHECK(slip.drifting);
    CHECK(slip.speed < 35);
    CHECK(slip.lateral_speed > grip.lateral_speed);
}

TEST_CASE("a full route can finish with the authored traffic and rivals") {
    const InputScriptEvent inputs[]{{0, Key::W}};
    auto app = make_app(inputs);
    Breakwater game;
    play(app, game, 6000);
    const auto& r = *app.context().singleton<Race>();
    CHECK(r.finished);
    CHECK(r.position >= 1);
    CHECK(r.position <= r.entrants);
    CHECK(r.entrants == 5);
    CHECK(r.impacts > 0);
    CHECK(r.elapsed > 30);
    CHECK(player(app.world()).station == app.context().singleton<Tuning>()->distance);
}
