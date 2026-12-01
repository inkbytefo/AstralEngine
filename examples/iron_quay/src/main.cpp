#include "game.hpp"

#include <astral/app/shell.hpp>

int main(int argc, char** argv) {
    const auto options = astral::parse_shell_args(argc, argv);
    quay::IronQuay game;
    return astral::run_game(options,
                            {.title = "IRON QUAY",
                             .render = {.shadow_map_size = 2048, .ray_tracing = false, .bloom_strength = 0.035f},
                             .asset_root = ASTRAL_GAME_ASSETS,
                             .pack = ASTRAL_GAME_PACK,
                             .debug_ui = false},
                            game, 1);
}
