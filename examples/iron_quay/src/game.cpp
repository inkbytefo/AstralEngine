#include "game.hpp"

#include "features/skirmish/skirmish.hpp"

#include <astral/core/log.hpp>
#include <astral/platform/window.hpp>

#include <cmath>
#include <string_view>

namespace quay {

using namespace astral;

namespace {

constexpr std::string_view yard_scene = "scenes/yard.scene";

bool load_yard(Context& ctx) {
    const auto scene = ctx.scenes().load_scene(yard_scene);
    if (!scene.errors.empty()) return false;

    for (const Entity entity : scene.entities) {
        auto* body = ctx.world.get<RigidBody>(entity);
        if (!body || body->desc.motion != MotionType::Static || body->desc.shape.type != ShapeType::Box) continue;
        const auto* block = ctx.world.get<const Transform>(entity);
        const auto* mesh = ctx.world.get<const PrimitiveMesh>(entity);
        if (!block || !mesh || mesh->shape != Primitive::Cube || ctx.world.has<Parent>(entity)
            || !(block->scale.x > 0 && block->scale.y > 0 && block->scale.z > 0)
            || !std::isfinite(block->scale.x) || !std::isfinite(block->scale.y) || !std::isfinite(block->scale.z)) {
            const auto* name = ctx.world.get<const Name>(entity);
            ctx.log.error("{}: static block '{}' needs a root cube and positive, finite dimensions",
                          yard_scene, name ? name->value : "(unnamed)");
            return false;
        }
        // Transform.scale is the sole source of box dimensions. Jolt takes half extents in metres.
        body->desc.shape.half_extents = block->scale * 0.5f;
    }
    return true;
}

bool initialize_match(Context& ctx) {
    const Entity player = find_by_name(ctx.world, "operator");
    const auto* start = ctx.world.get<const Transform>(player);
    if (!start || !ctx.world.has<CharacterController>(player)) {
        ctx.log.error("{}: missing operator transform or character controller", yard_scene);
        return false;
    }

    const Tuning tuning = *ctx.singleton<Tuning>();
    const Vec3 spawn = start->position;
    ctx.world.add(player, Player{.health = tuning.max_health, .ammo = tuning.magazine, .reserve = tuning.reserve,
                                 .shield = tuning.shield_seconds, .spawn = spawn});
    ctx.world.create(Match{.time_left = tuning.round_seconds});
    ctx.world.each<Sentinel, const Transform>([&](Sentinel& bot, const Transform& transform) {
        bot.home = transform.position;
        bot.health = tuning.bot_health;
        bot.attack = bot.offset;
    });
    return true;
}

} // namespace

void IronQuay::on_start(Context& ctx) {
    FeatureSet features;
    features.add("skirmish", install_skirmish);
    if (!features.install(ctx) || !load_yard(ctx) || !initialize_match(ctx)) {
        ctx.quit();
        return;
    }

    if (ctx.device) build_presentation(ctx);
    if (ctx.window) ctx.window->set_mouse_captured(true);
}

} // namespace quay
