#include "astral/assets/vfs.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace astral::assets {

namespace {

namespace fs = std::filesystem;

[[nodiscard]] fs::path utf8_path(std::string_view s) {
    return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] std::string path_to_utf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] bool strip_prefix(std::string_view full, std::string_view prefix,
                                std::string_view& rel) noexcept {
    if (prefix.empty()) {
        rel = full;
        return true;
    }
    if (full == prefix) {
        rel = {};
        return true;
    }
    if (full.size() > prefix.size() && full.starts_with(prefix) && full[prefix.size()] == '/') {
        rel = full.substr(prefix.size() + 1U);
        return true;
    }
    return false;
}

[[nodiscard]] bool path_is_within_root(const fs::path& canon_root,
                                       const fs::path& canon_candidate) {
    auto it_r = canon_root.begin();
    auto it_c = canon_candidate.begin();
    for (; it_r != canon_root.end(); ++it_r, ++it_c) {
        if (it_c == canon_candidate.end() || *it_r != *it_c) {
            return false;
        }
    }
    return it_c != canon_candidate.end();
}

[[nodiscard]] bool is_safe_disk_file(const fs::path& host_root, const fs::path& full_path) {
    std::error_code ec;
    if (fs::is_symlink(full_path, ec) || ec) {
        return false;
    }
    if (!fs::is_regular_file(full_path, ec) || ec) {
        return false;
    }
    const fs::path canon_root = fs::canonical(host_root, ec);
    if (ec) {
        return false;
    }
    const fs::path canon_file = fs::canonical(full_path, ec);
    if (ec) {
        return false;
    }
    return path_is_within_root(canon_root, canon_file);
}

} // namespace

core::Result<std::string> Vfs::normalize_virtual_path(std::string_view raw) {
    std::string normalized;
    normalized.reserve(raw.size());
    std::vector<std::string> parts;
    std::string cur;

    for (char ch : raw) {
        if (static_cast<unsigned char>(ch) < 0x20U || ch == ':') {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Illegal character in virtual path");
        }
        if (ch == '/' || ch == '\\') {
            if (!cur.empty()) {
                if (cur == "..") {
                    return core::Error::make(core::ErrorCode::InvalidArgument,
                                             "Path traversal '..' forbidden in VFS");
                }
                if (cur != ".") {
                    parts.push_back(cur);
                }
                cur.clear();
            }
        } else {
            cur.push_back(ch);
        }
    }
    if (!cur.empty()) {
        if (cur == "..") {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Path traversal '..' forbidden in VFS");
        }
        if (cur != ".") {
            parts.push_back(cur);
        }
    }

    for (size_t i = 0U; i < parts.size(); ++i) {
        if (i > 0U) {
            normalized.push_back('/');
        }
        normalized += parts[i];
    }
    return normalized;
}

core::Result<void> Vfs::mount_disk(std::string virtual_prefix, std::string host_dir,
                                   int32_t priority) {
    auto pref = normalize_virtual_path(virtual_prefix);
    if (!pref) {
        return pref.error();
    }
    std::error_code ec;
    if (!fs::is_directory(utf8_path(host_dir), ec)) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "Mount directory not found: " + host_dir);
    }
    std::scoped_lock lock(mutex_);
    Mount m{};
    m.prefix = std::move(pref.value());
    m.priority = priority;
    m.is_apak = false;
    m.host_dir = std::move(host_dir);
    mounts_.push_back(std::move(m));
    std::stable_sort(mounts_.begin(), mounts_.end(),
                     [](const Mount& a, const Mount& b) { return a.priority > b.priority; });
    return core::Result<void>::success();
}

core::Result<void> Vfs::mount_apak(std::string virtual_prefix, std::string apak_file_path,
                                   int32_t priority) {
    auto pref = normalize_virtual_path(virtual_prefix);
    if (!pref) {
        return pref.error();
    }
    auto arch = ApakArchive::open(apak_file_path);
    if (!arch) {
        return arch.error();
    }
    std::scoped_lock lock(mutex_);
    Mount m{};
    m.prefix = std::move(pref.value());
    m.priority = priority;
    m.is_apak = true;
    m.archive = std::make_shared<ApakArchive>(std::move(arch.value()));
    mounts_.push_back(std::move(m));
    std::stable_sort(mounts_.begin(), mounts_.end(),
                     [](const Mount& a, const Mount& b) { return a.priority > b.priority; });
    return core::Result<void>::success();
}

void Vfs::clear_mounts() {
    std::scoped_lock lock(mutex_);
    mounts_.clear();
}

bool Vfs::exists(std::string_view virtual_path) const {
    auto norm = normalize_virtual_path(virtual_path);
    if (!norm || norm.value().empty()) {
        return false;
    }
    std::scoped_lock lock(mutex_);
    for (const auto& m : mounts_) {
        std::string_view rel;
        if (!strip_prefix(norm.value(), m.prefix, rel) || rel.empty()) {
            continue;
        }
        if (m.is_apak && m.archive) {
            if (m.archive->find_path(rel) != nullptr) {
                return true;
            }
        } else {
            const fs::path root = utf8_path(m.host_dir);
            if (is_safe_disk_file(root, root / utf8_path(rel))) {
                return true;
            }
        }
    }
    return false;
}

core::Result<std::vector<uint8_t>> Vfs::read_bytes(std::string_view virtual_path) const {
    auto norm = normalize_virtual_path(virtual_path);
    if (!norm || norm.value().empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid VFS virtual path");
    }
    std::vector<Mount> snapshot;
    {
        std::scoped_lock lock(mutex_);
        snapshot = mounts_;
    }
    for (const auto& m : snapshot) {
        std::string_view rel;
        if (!strip_prefix(norm.value(), m.prefix, rel) || rel.empty()) {
            continue;
        }
        if (m.is_apak && m.archive) {
            if (const auto* info = m.archive->find_path(rel)) {
                return m.archive->read_entry(*info);
            }
        } else {
            const fs::path root = utf8_path(m.host_dir);
            const fs::path full = root / utf8_path(rel);
            if (!is_safe_disk_file(root, full)) {
                continue;
            }
            std::ifstream ifs(full, std::ios::binary | std::ios::ate);
            if (!ifs) {
                return core::Error::make(core::ErrorCode::IoError,
                                         "Failed opening mounted file: " + path_to_utf8(full));
            }
            const auto sz = ifs.tellg();
            if (sz < 0) {
                return core::Error::make(core::ErrorCode::IoError, "Failed sizing mounted file");
            }
            std::vector<uint8_t> out(static_cast<size_t>(sz));
            ifs.seekg(0);
            if (sz > 0 && !ifs.read(reinterpret_cast<char*>(out.data()), sz)) {
                return core::Error::make(core::ErrorCode::IoError, "Failed reading mounted file");
            }
            return out;
        }
    }
    return core::Error::make(core::ErrorCode::NotFound,
                             "VFS file not found: " + std::string(virtual_path));
}

core::Result<std::vector<uint8_t>> Vfs::read_by_id(core::AssetId id) const {
    if (!id.is_valid()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid AssetId");
    }
    std::vector<Mount> snapshot;
    {
        std::scoped_lock lock(mutex_);
        snapshot = mounts_;
    }
    for (const auto& m : snapshot) {
        if (m.is_apak && m.archive) {
            if (const auto* info = m.archive->find_id(id)) {
                return m.archive->read_entry(*info);
            }
        }
    }
    return core::Error::make(core::ErrorCode::NotFound,
                             "AssetId not found in mounted archives: " + id.to_string());
}

std::vector<std::string> Vfs::list_files(std::string_view prefix) const {
    std::string norm_prefix;
    if (!prefix.empty()) {
        auto np = normalize_virtual_path(prefix);
        if (!np) {
            return {};
        }
        norm_prefix = std::move(np.value());
    }
    std::vector<Mount> snapshot;
    {
        std::scoped_lock lock(mutex_);
        snapshot = mounts_;
    }
    std::unordered_set<std::string> seen;
    std::vector<std::string> out;
    auto push_if_match = [&](const std::string& vpath) {
        if (norm_prefix.empty() || vpath == norm_prefix ||
            (vpath.size() > norm_prefix.size() && vpath.starts_with(norm_prefix) &&
             vpath[norm_prefix.size()] == '/')) {
            if (seen.insert(vpath).second) {
                out.push_back(vpath);
            }
        }
    };

    for (const auto& m : snapshot) {
        if (m.is_apak && m.archive) {
            for (const auto& e : m.archive->entries()) {
                const std::string full =
                    m.prefix.empty() ? e.virtual_path : (m.prefix + "/" + e.virtual_path);
                push_if_match(full);
            }
        } else {
            std::error_code ec;
            const fs::path root = utf8_path(m.host_dir);
            const fs::path canon_root = fs::canonical(root, ec);
            if (ec) {
                continue;
            }
            for (const auto& it : fs::recursive_directory_iterator(
                     root, fs::directory_options::skip_permission_denied, ec)) {
                if (it.is_symlink(ec) || !it.is_regular_file(ec)) {
                    continue;
                }
                const fs::path canon_file = fs::canonical(it.path(), ec);
                if (ec || !path_is_within_root(canon_root, canon_file)) {
                    continue;
                }
                const std::string rel = path_to_utf8(fs::relative(it.path(), root, ec));
                auto nr = normalize_virtual_path(rel);
                if (nr && !nr.value().empty()) {
                    const std::string full =
                        m.prefix.empty() ? nr.value() : (m.prefix + "/" + nr.value());
                    push_if_match(full);
                }
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace astral::assets
