#pragma once

#include "astral/core/asset_id.hpp"
#include "astral/core/result.hpp"
#include "astral/shader/types.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace astral::tools {

struct SlangEntryPoint {
    std::string name;
    shader::ShaderStage stage = shader::ShaderStage::Vertex;
};

struct CookOptions {
    std::string input_dir;
    std::string output_apak;
    std::string cache_dir;
    std::string catalog_out;
    bool write_ameta = false;
    bool compile_shaders = true;
    bool validate_assets = true;
    bool optimize_shaders = true;
};

struct CookCatalogRecord {
    std::string virtual_path;
    core::AssetId asset_id{};
    std::string asset_type;
    uint64_t size_bytes = 0U;
    uint64_t content_hash = 0U;
    std::vector<std::string> cooked_artifacts;
};

struct CookReport {
    uint32_t source_files = 0U;
    uint32_t packed_entries = 0U;
    uint32_t compiled_shaders = 0U;
    uint32_t shader_cache_hits = 0U;
    uint64_t output_bytes = 0U;
    std::vector<CookCatalogRecord> catalog;
};

// Scans Slang source for [shader("vertex"|"fragment"|"compute")] entry-point declarations.
[[nodiscard]] std::vector<SlangEntryPoint> discover_slang_entrypoints(std::string_view source);

// Infers canonical asset type ("shader", "mesh", "texture", "hdri", "audio", "script", "scene",
// "json", "generic") from file extension.
[[nodiscard]] std::string infer_asset_type(std::string_view virtual_path);

// Offline asset cooker: scans source tree, resolves/optionally generates .ameta sidecars,
// validates assets, precompiles .slang shaders to SPIR-V 1.6, builds AssetCatalog.json,
// and atomically writes & verifies a CRC32-checked .apak archive (ADR-010).
[[nodiscard]] core::Result<CookReport> cook_assets(const CookOptions& options);

} // namespace astral::tools
