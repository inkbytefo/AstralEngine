#pragma once

#include "astral/core/asset_id.hpp"
#include "astral/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace astral::assets {

// Move/rename-safe .ameta JSON sidecar metadata (ADR-010).
struct AssetMeta {
    core::AssetId id{};
    std::string asset_type; // "mesh", "texture", "material", "scene", "audio", "hdri"
    std::string source_path;
    uint64_t source_hash = 0U;
    bool srgb = true;
    bool generate_mips = true;
};

[[nodiscard]] core::Result<AssetMeta> read_asset_meta(std::string_view meta_path);
[[nodiscard]] core::Result<void> write_asset_meta(std::string_view meta_path,
                                                  const AssetMeta& meta);
[[nodiscard]] core::Result<AssetMeta> ensure_asset_meta(std::string_view asset_path,
                                                        std::string_view asset_type = "generic");

} // namespace astral::assets
