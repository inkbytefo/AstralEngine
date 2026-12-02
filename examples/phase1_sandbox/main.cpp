#include "astral/app/app.hpp"
#include "astral/core/reflect.hpp"
#include "astral/world/components.hpp"

#include <iostream>

struct SandboxMover {
    float speed = 5.0f;
    int32_t jumps = 0;
};

ASTRAL_REFLECT_STRUCT(SandboxMover, "SandboxMover",
                      ASTRAL_FIELD_ATTR(SandboxMover, speed,
                                        astral::core::FieldAttr::range(0.0, 100.0)),
                      ASTRAL_FIELD(SandboxMover, jumps));

namespace {

// Runnable Phase 1 demonstration built strictly with the public Astral::App API.
class Phase1SandboxGame final : public astral::app::IGame {
public:
    void on_init(astral::app::EngineServices& services) override {
        services.types().register_reflected<SandboxMover>();

        auto& map = services.input_map();
        map.bind("move_right", astral::platform::InputBinding::key(astral::platform::KeyCode::D));
        map.bind("move_right",
                 astral::platform::InputBinding::key(astral::platform::KeyCode::Right));
        map.bind("move_left", astral::platform::InputBinding::key(astral::platform::KeyCode::A));
        map.bind("move_left", astral::platform::InputBinding::key(astral::platform::KeyCode::Left));
        map.bind("jump", astral::platform::InputBinding::key(astral::platform::KeyCode::Space));
        map.bind("quit", astral::platform::InputBinding::key(astral::platform::KeyCode::Escape));

        auto& w = services.world();
        player_ = w.spawn();
        w.add<astral::world::Name>(player_, astral::world::Name{"sandbox_player"});
        w.add<astral::world::LocalTransform>(player_);
        w.add<astral::world::WorldTransform>(player_);
        w.add<SandboxMover>(player_, SandboxMover{6.0f, 0});

        services.logger().info("phase1_sandbox", "Initialized Phase 1 Sandbox");
    }

    void on_fixed_update(astral::app::EngineServices& services, double fixed_dt) override {
        if (services.input().is_action_down("quit", services.input_map())) {
            services.request_quit();
            return;
        }
        const float dir = services.input().action_value("move_right", services.input_map()) -
                          services.input().action_value("move_left", services.input_map());
        const bool jumped =
            services.input().consume_buffered_action("jump", services.elapsed_seconds());

        auto& w = services.world();
        if (auto* lt = w.get_mut<astral::world::LocalTransform>(player_)) {
            if (auto* mover = w.get_mut<SandboxMover>(player_)) {
                lt->value.position.x += dir * mover->speed * static_cast<float>(fixed_dt);
                if (jumped) {
                    ++mover->jumps;
                    lt->value.position.y += 1.0f;
                }
            }
        }
    }

    void on_shutdown(astral::app::EngineServices& services) override {
        services.logger().info("phase1_sandbox", "Shutting down Phase 1 Sandbox");
    }

private:
    astral::world::Entity player_{};
};

} // namespace

int main(int argc, char** argv) {
    astral::app::AppConfig config;
    config.title = "AstralEngine v4 — Phase 1 Sandbox";
    config.scene_name = "phase1_sandbox";

    auto parsed = astral::app::parse_cli_args(argc, argv, config);
    if (!parsed) {
        std::cerr << "CLI error: " << parsed.error().message << "\n";
        return 1;
    }

    Phase1SandboxGame game;
    astral::app::App app(config);
    return app.run(game);
}
