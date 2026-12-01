#include "features/race/race.hpp"

namespace sprint {

void install_race(astral::FeatureContext& feature) {
    feature.component<Tuning>();
    feature.component<Race>();
    feature.component<Driver>();
    feature.component<Car>();

    const auto number = [&feature](std::string_view key, float fallback) {
        return static_cast<float>(feature.number(key, fallback));
    };
    feature.game.world.create(Tuning{
        .distance = number("distance", 1750),
        .road_half_width = number("road_half_width", 7.2f),
        .traffic_margin = number("traffic_margin", 170),
        .countdown = number("countdown", 2.4f),
        .top_speed = number("top_speed", 57),
        .boost_speed = number("boost_speed", 71),
        .acceleration = number("acceleration", 17),
        .brake_rate = number("brake_rate", 28),
        .coast_rate = number("coast_rate", 4.8f),
        .steer_acceleration = number("steer_acceleration", 28),
        .steer_drag = number("steer_drag", 4.2f),
        .drift_drag = number("drift_drag", 2.6f),
        .drift_brake = number("drift_brake", 23.0f),
        .boost_drain = number("boost_drain", 0.28f),
        .boost_recovery = number("boost_recovery", 0.046f),
        .boost_min_speed = number("boost_min_speed", 8),
        .car_half_width = number("car_half_width", 0.95f),
        .car_length = number("car_length", 4.15f),
        .impact_time = number("impact_time", 0.54f),
        .impact_speed_factor = number("impact_speed_factor", 0.48f),
        .rival_lookahead = number("rival_lookahead", 52),
        .rival_headway = number("rival_headway", 9),
        .lane_lock_time = number("lane_lock_time", 0.92f),
        .traffic_per_lane = static_cast<int>(feature.number("traffic_per_lane", 7)),
    });
}

} // namespace sprint
