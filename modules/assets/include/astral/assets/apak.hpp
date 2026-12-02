#pragma once

#include "astral/core/asset_id.hpp"
#include "astral/core/result.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace astral::assets {

constexpr uint32_t kApakMagic = 0x4B415041U; // "APAK"
constexpr uint32_t kApakVersion = 1U;

struct ApakEntryInput {
    std::string virtual_path;
    core::AssetId asset_id{};
    std::vector<uint8_t> data;
};

struct ApakEntryInfo {
    std::string virtual_path;
    core::AssetId asset_id{};
    uint64_t path_hash = 0U;
    uint64_t offset = 0U;
    uint64_t size = 0U;
    uint32_t crc32 = 0U;
};

// Writes a compact CRC32-verified .apak v1 archive (ADR-010).
[[nodiscard]] core::Result<void> write_apak(std::string_view output_path,
                                            std::span<const ApakEntryInput> entries);

// Read-only memory-indexed .apak v1 archive with O(1) path/AssetId lookup & CRC32 validation.
class ApakArchive {
public:
    ApakArchive() = default;

    [[nodiscard]] static core::Result<ApakArchive> open(std::string_view path);

    [[nodiscard]] const ApakEntryInfo* find_path(std::string_view virtual_path) const noexcept;
    [[nodiscard]] const ApakEntryInfo* find_id(core::AssetId id) const noexcept;
    [[nodiscard]] core::Result<std::vector<uint8_t>> read_entry(const ApakEntryInfo& info) const;

    [[nodiscard]] const std::vector<ApakEntryInfo>& entries() const noexcept { return entries_; }
    [[nodiscard]] const std::string& file_path() const noexcept { return file_path_; }

private:
    std::string file_path_;
    uint64_t toc_offset_ = 0U;
    std::vector<ApakEntryInfo> entries_;
    std::unordered_map<std::string, size_t> path_index_;
    std::unordered_map<std::string, size_t> id_index_;
};

} // namespace astral::assets
