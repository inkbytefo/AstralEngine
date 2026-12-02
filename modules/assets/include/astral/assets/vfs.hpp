#pragma once

#include "astral/assets/apak.hpp"
#include "astral/core/asset_id.hpp"
#include "astral/core/result.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace astral::assets {

// Prioritized Virtual File System supporting Disk and .apak archive mounts (ADR-010).
class Vfs {
public:
    Vfs() = default;

    // Higher priority wins when the same virtual path exists in multiple mounts.
    [[nodiscard]] core::Result<void> mount_disk(std::string virtual_prefix, std::string host_dir,
                                                int32_t priority = 0);
    [[nodiscard]] core::Result<void> mount_apak(std::string virtual_prefix,
                                                std::string apak_file_path, int32_t priority = 10);

    void clear_mounts();

    // Normalizes virtual path ('/' separators, strips leading '/') and rejects '..' traversal.
    [[nodiscard]] static core::Result<std::string> normalize_virtual_path(std::string_view raw);

    [[nodiscard]] bool exists(std::string_view virtual_path) const;
    [[nodiscard]] core::Result<std::vector<uint8_t>>
    read_bytes(std::string_view virtual_path) const;
    [[nodiscard]] core::Result<std::vector<uint8_t>> read_by_id(core::AssetId id) const;
    [[nodiscard]] std::vector<std::string> list_files(std::string_view prefix = {}) const;

private:
    struct Mount {
        std::string prefix;
        int32_t priority = 0;
        bool is_apak = false;
        std::string host_dir;
        std::shared_ptr<ApakArchive> archive;
    };

    mutable std::mutex mutex_;
    std::vector<Mount> mounts_;
};

} // namespace astral::assets
