#include "pack_lib.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace {

[[nodiscard]] bool take_arg(int argc, char** argv, int& idx, std::string_view flag,
                            std::string& out) {
    const std::string_view arg(argv[idx]);
    if (arg == flag) {
        if (idx + 1 >= argc || !argv[idx + 1]) {
            return false;
        }
        out = argv[++idx];
        return true;
    }
    if (arg.size() > flag.size() && arg.starts_with(flag) && arg[flag.size()] == '=') {
        out = std::string(arg.substr(flag.size() + 1U));
        return true;
    }
    return false;
}

void print_usage() {
    std::printf(
        "Usage: astral_pack --name=<game> --exe=<binary> --out=<dist_dir> [options]\n"
        "  --game-assets=<dir>    Source game assets root (cooked into game.apak)\n"
        "  --engine-assets=<dir>  Source engine assets/shaders root (cooked into engine.apak)\n"
        "  --cache-dir=<dir>      Incremental shader/cook cache directory\n"
        "  --version=<semver>     Package version string (default 1.0.0)\n"
        "  --no-shaders           Skip Slang -> SPIR-V precompilation\n"
        "  --no-validate          Skip asset validation\n");
}

} // namespace

int main(int argc, char** argv) {
    astral::tools::PackOptions opts{};
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) {
            continue;
        }
        const std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        }
        if (arg == "--no-shaders") {
            opts.compile_shaders = false;
        } else if (arg == "--no-validate") {
            opts.validate_assets = false;
        } else if (take_arg(argc, argv, i, "--name", opts.game_name)) {
            continue;
        } else if (take_arg(argc, argv, i, "--exe", opts.executable_path)) {
            continue;
        } else if (take_arg(argc, argv, i, "--game-assets", opts.game_assets_dir)) {
            continue;
        } else if (take_arg(argc, argv, i, "--engine-assets", opts.engine_assets_dir)) {
            continue;
        } else if (take_arg(argc, argv, i, "--out", opts.output_dir)) {
            continue;
        } else if (take_arg(argc, argv, i, "--cache-dir", opts.cache_dir)) {
            continue;
        } else if (take_arg(argc, argv, i, "--version", opts.version)) {
            continue;
        } else {
            std::fprintf(stderr, "astral_pack: unknown or incomplete flag '%s'\n", argv[i]);
            return 2;
        }
    }

    if (opts.game_name.empty() || opts.executable_path.empty() || opts.output_dir.empty()) {
        print_usage();
        return 2;
    }

    auto res = astral::tools::pack_standalone_game(opts);
    if (!res) {
        std::fprintf(stderr, "astral_pack: ERROR: %s\n", res.error().message.c_str());
        return 1;
    }
    const auto& r = res.value();
    std::printf(
        "astral_pack: OK out=%s exe=%lluB engine_apak=%u(%lluB) game_apak=%u(%lluB) shaders=%u\n",
        r.output_dir.c_str(), static_cast<unsigned long long>(r.executable_bytes), r.engine_entries,
        static_cast<unsigned long long>(r.engine_apak_bytes), r.game_entries,
        static_cast<unsigned long long>(r.game_apak_bytes), r.compiled_shaders);
    return 0;
}
