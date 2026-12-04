#pragma once

#include "astral/core/result.hpp"

#include <cstdint>
#include <string>

namespace astral::tools {

struct PackOptions {
    std::string game_name;
    std::string executable_path;
    std::string game_assets_dir;
    std::string engine_assets_dir;
    std::string output_dir;
    std::string cache_dir;
    std::string version = "1.0.0";
    bool compile_shaders = true;
    bool validate_assets = true;
};

struct PackReport {
    std::string output_dir;
    std::string executable_path;
    std::string game_apak_path;
    std::string engine_apak_path;
    std::string manifest_path;
    uint32_t game_entries = 0U;
    uint32_t engine_entries = 0U;
    uint32_t compiled_shaders = 0U;
    uint64_t executable_bytes = 0U;
    uint64_t game_apak_bytes = 0U;
    uint64_t engine_apak_bytes = 0U;
};

// Packages a standalone runnable game distribution directory containing:
//   <game_name>(.exe) + game.apak + engine.apak + manifest.json
// with zero editor/ImGui dependencies (ADR-010).
[[nodiscard]] core::Result<PackReport> pack_standalone_game(const PackOptions& options);

} // namespace astral::tools
