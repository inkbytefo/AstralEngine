#pragma once

#include "astral/core/math.hpp"
#include "astral/core/result.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace astral::assets::detail {

[[nodiscard]] std::filesystem::path gltf_utf8_path(std::string_view s);
[[nodiscard]] std::string gltf_path_to_utf8(const std::filesystem::path& p);
[[nodiscard]] bool gltf_path_within_root(const std::filesystem::path& canon_root,
                                         const std::filesystem::path& canon_candidate);
[[nodiscard]] core::Result<std::filesystem::path>
gltf_resolve_sandboxed_uri(const std::filesystem::path& base_dir, std::string_view raw_uri);
[[nodiscard]] core::Result<std::vector<uint8_t>> gltf_decode_base64(std::string_view b64);
[[nodiscard]] math::Transform gltf_decompose_trs_matrix(const float m[16]) noexcept;

} // namespace astral::assets::detail
