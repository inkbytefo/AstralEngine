#pragma once

#include "astral/core/result.hpp"
#include "astral/shader/compiler.hpp"
#include "astral/shader/types.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace astral::shader {

// Timestamp-based dev hot-reloader polled safely at BeginFrame (ADR-007).
class ShaderHotReloader {
public:
    ShaderHotReloader() = default;

    // Registers or updates a compiled shader and snapshots timestamps of source + dependencies.
    void watch(std::string key, ShaderCompileRequest request, const CompiledShader& compiled);

    void unwatch(const std::string& key);
    void clear() noexcept { entries_.clear(); }
    [[nodiscard]] size_t watched_count() const noexcept { return entries_.size(); }

    // Returns keys whose source file or any transitive dependency file has a newer mtime.
    [[nodiscard]] std::vector<std::string> poll_modified() const;

    // Recompiles all modified shaders and updates stored timestamps on success.
    [[nodiscard]] std::vector<std::pair<std::string, core::Result<CompiledShader>>>
    recompile_modified(ShaderCompiler& compiler);

private:
    struct WatchedEntry {
        ShaderCompileRequest request;
        std::vector<std::pair<std::string, int64_t>> file_timestamps;
    };

    [[nodiscard]] static int64_t query_mtime_ns(const std::string& path) noexcept;
    [[nodiscard]] static std::vector<std::pair<std::string, int64_t>>
    snapshot_files(const ShaderCompileRequest& req, const CompiledShader& compiled);

    std::unordered_map<std::string, WatchedEntry> entries_;
};

} // namespace astral::shader
