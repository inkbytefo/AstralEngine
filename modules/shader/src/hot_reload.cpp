#include "astral/shader/hot_reload.hpp"

#include <chrono>
#include <filesystem>
#include <unordered_set>

namespace astral::shader {

namespace {

[[nodiscard]] std::filesystem::path utf8_path(std::string_view s) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

} // namespace

int64_t ShaderHotReloader::query_mtime_ns(const std::string& path) noexcept {
    std::error_code ec;
    const auto ftime = std::filesystem::last_write_time(utf8_path(path), ec);
    if (ec) {
        return 0;
    }
    return std::chrono::duration_cast<std::chrono::nanoseconds>(ftime.time_since_epoch()).count();
}

std::vector<std::pair<std::string, int64_t>>
ShaderHotReloader::snapshot_files(const ShaderCompileRequest& req, const CompiledShader& compiled) {
    std::vector<std::pair<std::string, int64_t>> out;
    std::unordered_set<std::string> seen;
    auto add_file = [&](const std::string& p) {
        if (!p.empty() && seen.insert(p).second) {
            out.emplace_back(p, query_mtime_ns(p));
        }
    };
    if (req.source_code.empty()) {
        add_file(req.source_path);
    }
    for (const auto& dep : compiled.dependencies) {
        add_file(dep);
    }
    return out;
}

void ShaderHotReloader::watch(std::string key, ShaderCompileRequest request,
                              const CompiledShader& compiled) {
    WatchedEntry entry{};
    entry.file_timestamps = snapshot_files(request, compiled);
    entry.request = std::move(request);
    entries_.insert_or_assign(std::move(key), std::move(entry));
}

void ShaderHotReloader::unwatch(const std::string& key) {
    entries_.erase(key);
}

std::vector<std::string> ShaderHotReloader::poll_modified() const {
    std::vector<std::string> modified;
    for (const auto& [key, entry] : entries_) {
        for (const auto& [path, saved_mtime] : entry.file_timestamps) {
            const int64_t current = query_mtime_ns(path);
            if (current != saved_mtime) {
                modified.push_back(key);
                break;
            }
        }
    }
    return modified;
}

std::vector<std::pair<std::string, core::Result<CompiledShader>>>
ShaderHotReloader::recompile_modified(ShaderCompiler& compiler) {
    std::vector<std::pair<std::string, core::Result<CompiledShader>>> results;
    const std::vector<std::string> dirty = poll_modified();
    results.reserve(dirty.size());
    for (const std::string& key : dirty) {
        auto it = entries_.find(key);
        if (it == entries_.end()) {
            continue;
        }
        auto res = compiler.compile(it->second.request);
        if (res.ok()) {
            it->second.file_timestamps = snapshot_files(it->second.request, res.value());
        } else {
            // Re-snapshot current timestamps so broken edits don't respawn slangc every frame (N6).
            for (auto& [path, mtime] : it->second.file_timestamps) {
                mtime = query_mtime_ns(path);
            }
        }
        results.emplace_back(key, std::move(res));
    }
    return results;
}

} // namespace astral::shader
