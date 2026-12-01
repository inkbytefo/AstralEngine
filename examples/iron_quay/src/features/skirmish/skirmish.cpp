#include "features/skirmish/skirmish.hpp"

namespace quay {

using namespace astral;

void install_skirmish(FeatureContext& feature) {
    feature.component<Tuning>();
    feature.component<Match>();
    feature.component<Player>();
    feature.component<Sentinel>();
    feature.event<Cue>();

    const auto setting = [&feature](std::string_view key, float fallback) {
        return static_cast<float>(feature.number(key, fallback));
    };
    const auto count = [&feature](std::string_view key, int fallback) {
        return static_cast<int>(feature.number(key, fallback));
    };
    feature.game.world.create(Tuning{
        .round_seconds = setting("round_seconds", 120),
        .walk_speed = setting("walk_speed", 5.2f),
        .sprint_speed = setting("sprint_speed", 8),
        .aim_speed = setting("aim_speed", 3.4f),
        .mouse_scale = setting("mouse_scale", 0.0022f),
        .eye_height = setting("eye_height", 1.58f),
        .fire_interval = setting("fire_interval", 0.11f),
        .reload_seconds = setting("reload_seconds", 1.35f),
        .respawn_seconds = setting("respawn_seconds", 2.35f),
        .shield_seconds = setting("shield_seconds", 2.0f),
        .shot_range = setting("shot_range", 75),
        .bot_speed = setting("bot_speed", 2.4f),
        .bot_range = setting("bot_range", 21),
        .bot_interval = setting("bot_interval", 0.62f),
        .goal = count("goal", 15),
        .max_health = count("max_health", 100),
        .magazine = count("magazine", 24),
        .reserve = count("reserve", 96),
        .shot_damage = count("shot_damage", 35),
        .bot_health = count("bot_health", 100),
        .bot_damage = count("bot_damage", 11),
    });

    // The Luau physics API teleports rigid bodies. The engine exposes character repositioning in C++.
    feature.system(Phase::FixedUpdate, "quay::RepositionPlayer", [](Context& ctx) {
        ctx.world.each<Player, CharacterController, Transform>([&](Player& p, CharacterController& cc, Transform& t) {
            if (!p.reposition || !ctx.physics->valid(cc.handle)) return;
            ctx.physics->set_character_position(cc.handle, p.spawn);
            t.position = p.spawn;
            p.reposition = false;
        });
    });
}

} // namespace quay
