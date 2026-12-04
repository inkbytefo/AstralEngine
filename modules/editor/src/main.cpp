#include "astral/app/app.hpp"
#include "astral/editor/editor_app.hpp"

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {

[[nodiscard]] bool take_editor_flag(int argc, char** argv, int& idx, std::string_view flag,
                                    std::string& out) {
    const std::string_view arg(argv[idx]);
    if (arg == flag) {
        if (idx + 1 < argc && argv[idx + 1]) {
            out = argv[++idx];
        }
        return true;
    }
    if (arg.size() > flag.size() && arg.starts_with(flag) && arg[flag.size()] == '=') {
        out = std::string(arg.substr(flag.size() + 1U));
        return true;
    }
    return false;
}

} // namespace

int main(int argc, char** argv) {
    astral::app::AppConfig app_cfg{};
    app_cfg.title = "AstralEngine v4 Editor";
    app_cfg.enable_gpu = true;
    app_cfg.enable_physics = false;
    app_cfg.enable_audio = false;
    app_cfg.enable_script = false;

    astral::editor::EditorAppConfig ed_cfg{};
    std::vector<const char*> forwarded;
    forwarded.reserve(static_cast<size_t>(argc > 0 ? argc : 1));
    if (argc > 0) {
        forwarded.push_back(argv[0]);
    }
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) {
            continue;
        }
        const std::string_view arg(argv[i]);
        if (arg == "--no-gpu") {
            app_cfg.enable_gpu = false;
        } else if (take_editor_flag(argc, argv, i, "--project", ed_cfg.project_root)) {
            continue;
        } else if (take_editor_flag(argc, argv, i, "--scene", ed_cfg.initial_scene_path)) {
            continue;
        } else {
            forwarded.push_back(argv[i]);
        }
    }

    if (auto r = astral::app::parse_cli_args(static_cast<int>(forwarded.size()), forwarded.data(),
                                             app_cfg);
        !r) {
        std::fprintf(stderr, "astral_editor_app: %s\n", r.error().message.c_str());
        return 1;
    }

    astral::app::App app(app_cfg);
    astral::editor::EditorApp editor(std::move(ed_cfg));
    return app.run(editor);
}
