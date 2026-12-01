#include "game.hpp"

#include "features/race/race.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace sprint {

using namespace astral;

namespace {

void spawn_car(Context& ctx, Role role, float station, float lane, int direction, float cruise) {
    const float speed = role == Role::Traffic ? cruise : 0.0f;
    ctx.world.create(Transform{}, Car{.role = role, .direction = direction, .station = station, .lane = lane,
        .speed = speed, .spawn_station = station, .spawn_lane = lane, .cruise = cruise, .target_lane = lane});
}

} // namespace

void Breakwater::on_start(Context& ctx) {
    FeatureSet features;
    features.add("race", install_race);
    if (!features.install(ctx)) {
        ctx.quit();
        return;
    }

    const Tuning cfg = *ctx.singleton<Tuning>();
    const float near = cfg.road_half_width * 0.25f;
    const float far = cfg.road_half_width * 0.75f;
    constexpr std::array rival_speed{46.0f, 49.0f, 45.0f, 48.0f};
    const int entrants = static_cast<int>(rival_speed.size()) + 1;
    ctx.world.create(Race{.countdown = cfg.countdown, .position = entrants, .entrants = entrants}, Driver{});
    spawn_car(ctx, Role::Player, 0.0f, near, 1, cfg.top_speed);
    for (std::size_t i = 0; i < rival_speed.size(); ++i) {
        const float station = 5.5f * static_cast<float>(i + 1);
        spawn_car(ctx, Role::Rival, station, i % 2 == 0 ? far : near, 1, rival_speed[i]);
    }

    const int density = std::clamp(cfg.traffic_per_lane, 1, 16);
    const float spacing = (cfg.distance + 2.0f * cfg.traffic_margin) / static_cast<float>(density);
    const std::array lane_centres{-far, -near, near, far};
    const std::array first_station{125.0f, 87.0f, 62.0f, 174.0f};
    const std::array lane_speed{24.0f, 21.5f, 19.0f, 24.5f};
    for (std::size_t lane = 0; lane < lane_centres.size(); ++lane) {
        for (int i = 0; i < density; ++i) {
            const float span = cfg.distance + 2.0f * cfg.traffic_margin;
            const float offset = first_station[lane] + cfg.traffic_margin + spacing * static_cast<float>(i);
            const float station = std::fmod(offset, span) - cfg.traffic_margin;
            spawn_car(ctx, Role::Traffic, station, lane_centres[lane], lane < 2 ? -1 : 1, lane_speed[lane]);
        }
    }

    if (ctx.device) build_presentation(ctx);
}

} // namespace sprint
