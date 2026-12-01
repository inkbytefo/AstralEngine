#pragma once

#include <astral/app/feature.hpp>

#include <string>

namespace quay {

struct Tuning {
    float round_seconds, walk_speed, sprint_speed, aim_speed, mouse_scale, eye_height;
    float fire_interval, reload_seconds, respawn_seconds, shield_seconds, shot_range;
    float bot_speed, bot_range, bot_interval;
    int goal, max_health, magazine, reserve, shot_damage, bot_health, bot_damage;
};

struct Match {
    float time_left = 0;
    int score = 0, deaths = 0;
    bool finished = false, reset = false;
};

struct Player {
    int health = 0, ammo = 0, reserve = 0;
    float yaw = 0, pitch = 0;
    float cooldown = 0, reload = 0, shield = 0, respawn = 0, kick = 0, hit_flash = 0, hurt_flash = 0;
    bool fire = false, reload_request = false, jump = false, aim = false, sprint = false, reposition = false;
    astral::Vec3 move{};
    astral::Vec3 spawn{};
};

struct Sentinel {
    astral::Vec3 home{}, patrol{};
    int health = 0, burst = 0;
    float respawn = 0, attack = 0, offset = 0;
    bool returning = false;
};

struct Cue {
    std::string kind;
    astral::Vec3 from{}, to{};
};

void install_skirmish(astral::FeatureContext& feature);

} // namespace quay

ASTRAL_REFLECT(quay::Tuning, round_seconds, walk_speed, sprint_speed, aim_speed, mouse_scale, eye_height,
               fire_interval, reload_seconds, respawn_seconds, shield_seconds, shot_range,
               bot_speed, bot_range, bot_interval, goal, max_health, magazine, reserve, shot_damage, bot_health, bot_damage)
ASTRAL_REFLECT(quay::Match, time_left, score, deaths, finished, reset)
ASTRAL_REFLECT(quay::Player, health, ammo, reserve, yaw, pitch, cooldown, reload, shield, respawn, kick,
               hit_flash, hurt_flash, fire, reload_request, jump, aim, sprint, reposition, move, spawn)
ASTRAL_REFLECT(quay::Sentinel, home, patrol, health, burst, respawn, attack, offset, returning)
ASTRAL_REFLECT(quay::Cue, kind, from, to)
