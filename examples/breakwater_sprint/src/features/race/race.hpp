#pragma once

#include <astral/app/feature.hpp>

namespace sprint {

enum class Role : std::uint8_t { Player, Rival, Traffic };

struct Tuning {
    float distance, road_half_width, traffic_margin, countdown;
    float top_speed, boost_speed, acceleration, brake_rate, coast_rate;
    float steer_acceleration, steer_drag, drift_drag, drift_brake;
    float boost_drain, boost_recovery, boost_min_speed;
    float car_half_width, car_length, impact_time, impact_speed_factor;
    float rival_lookahead, rival_headway, lane_lock_time;
    int traffic_per_lane;
};

struct Race {
    float countdown = 0, elapsed = 0;
    int position = 1, entrants = 1, impacts = 0;
    bool finished = false, restart = false;
};

struct Driver {
    float steering = 0, throttle = 0, brake = 0;
    bool drift = false, boost = false;
};

struct Car {
    Role role = Role::Traffic;
    int direction = 1;
    float station = 0, lane = 0, speed = 0, lateral_speed = 0;
    float spawn_station = 0, spawn_lane = 0, cruise = 0, target_lane = 0, lane_lock = 0;
    float nitro = 1, impact = 0;
    bool boosting = false, drifting = false;
};

void install_race(astral::FeatureContext& feature);

} // namespace sprint

ASTRAL_REFLECT_ENUM(sprint::Role, Player, Rival, Traffic)
ASTRAL_REFLECT(sprint::Tuning, distance, road_half_width, traffic_margin, countdown, top_speed, boost_speed,
               acceleration, brake_rate, coast_rate, steer_acceleration, steer_drag, drift_drag, drift_brake,
               boost_drain, boost_recovery, boost_min_speed, car_half_width, car_length, impact_time,
               impact_speed_factor, rival_lookahead, rival_headway, lane_lock_time, traffic_per_lane)
ASTRAL_REFLECT(sprint::Race, countdown, elapsed, position, entrants, impacts, finished, restart)
ASTRAL_REFLECT(sprint::Driver, steering, throttle, brake, drift, boost)
ASTRAL_REFLECT(sprint::Car, role, direction, station, lane, speed, lateral_speed, spawn_station, spawn_lane,
               cruise, target_lane, lane_lock, nitro, impact, boosting, drifting)
