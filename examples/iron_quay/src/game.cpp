#include "game.hpp"

#include "features/skirmish/skirmish.hpp"
#include <astral/platform/window.hpp>

namespace quay {

using namespace astral;

void IronQuay::on_start(Context& ctx) {
    FeatureSet features;
    features.add("skirmish", install_skirmish);
    if (!features.install(ctx)) {
        ctx.quit();
        return;
    }

    const Tuning tuning = *ctx.singleton<Tuning>();
    const Vec3 spawn{0, 0.035f, 14};
    ctx.world.create(Match{.time_left = tuning.round_seconds});
    ctx.world.create(Name{"operator"}, Transform{.position = spawn},
                     CharacterController{.desc = {.radius = 0.30f, .height = 1.74f}},
                     Player{.health = tuning.max_health, .ammo = tuning.magazine, .reserve = tuning.reserve,
                            .shield = tuning.shield_seconds, .spawn = spawn});

    build_yard(ctx);
    if (ctx.device) build_presentation(ctx);
    if (ctx.window) ctx.window->set_mouse_captured(true);
}

} // namespace quay
