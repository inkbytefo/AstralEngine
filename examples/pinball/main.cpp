#include "astral/app/app.hpp"
#include "astral/core/visitor.hpp"

#include "pinball_game.hpp"

#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

[[nodiscard]] bool verify_agent_responses(const std::vector<std::string>& responses) {
    bool ok = true;
    for (const std::string& resp : responses) {
        auto parsed = astral::core::parse_json(resp);
        if (!parsed || !parsed.value().is_object() || parsed.value().find("error") != nullptr) {
            std::cerr << "pinball agent RPC error: " << resp << "\n";
            ok = false;
        }
    }
    return ok;
}

} // namespace

int main(int argc, char** argv) {
    astral::app::AppConfig cfg{};
    cfg.title = "AstralEngine v4 — 3D Pinball";
    cfg.scene_name = "pinball";
    cfg.width = 1280U;
    cfg.height = 720U;
    cfg.fixed_dt = 1.0 / 120.0;
    cfg.enable_gpu = true;
    cfg.enable_validation = true;
    cfg.enable_physics = true;
    cfg.enable_audio = true;
    cfg.enable_script = true;

    if (auto r = astral::app::parse_cli_args(argc, argv, cfg); !r) {
        std::cerr << "pinball: " << r.error().message << "\n";
        return 1;
    }

    std::string exe_dir;
    if (argc > 0 && argv[0] != nullptr) {
        std::error_code ec;
        const std::filesystem::path exe_path = std::filesystem::weakly_canonical(argv[0], ec);
        const std::filesystem::path parent =
            ec ? std::filesystem::path(argv[0]).parent_path() : exe_path.parent_path();
        const auto u8 = parent.u8string();
        exe_dir.assign(reinterpret_cast<const char*>(u8.data()), u8.size());
    }

    astral::app::App application(cfg);
    astral::pinball::PinballGame game(std::move(exe_dir));
    const int rc = application.run(game);
    const bool rpc_ok = verify_agent_responses(application.last_script_responses());
    if (rc != 0 || game.failed() || !rpc_ok || game.validation_error_count() > 0U ||
        game.validation_warning_count() > 0U || application.render_error_count() > 0U ||
        application.script_error_count() > 0U ||
        (cfg.enable_gpu && application.rendered_gpu_frames() == 0U)) {
        std::cerr << "pinball failed: rc=" << rc << " game_failed=" << game.failed()
                  << " rpc_ok=" << rpc_ok << " val_err=" << game.validation_error_count()
                  << " val_warn=" << game.validation_warning_count()
                  << " render_err=" << application.render_error_count()
                  << " script_err=" << application.script_error_count() << "\n";
        return 1;
    }
    return 0;
}
