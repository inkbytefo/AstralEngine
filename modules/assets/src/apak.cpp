#include "astral/assets/apak.hpp"

#include "astral/assets/vfs.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <unordered_set>

namespace astral::assets {

namespace {

constexpr uint32_t kMaxApakEntries = 1000000U;
constexpr uint32_t kMaxApakPathLen = 4096U;
constexpr uint64_t kMinApakRecordBytes = 52ULL;

[[nodiscard]] std::filesystem::path utf8_path(std::string_view s) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] uint32_t crc32_ieee(std::span<const uint8_t> data) noexcept {
    uint32_t crc = 0xFFFFFFFFU;
    for (uint8_t b : data) {
        crc ^= static_cast<uint32_t>(b);
        for (int i = 0; i < 8; ++i) {
            const uint32_t mask = (crc & 1U) != 0U ? 0xEDB88320U : 0U;
            crc = (crc >> 1U) ^ mask;
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

struct LeWriter {
    std::vector<uint8_t> buf;
    void u32(uint32_t v) {
        buf.push_back(static_cast<uint8_t>(v & 0xFFU));
        buf.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
        buf.push_back(static_cast<uint8_t>((v >> 16U) & 0xFFU));
        buf.push_back(static_cast<uint8_t>((v >> 24U) & 0xFFU));
    }
    void u64(uint64_t v) {
        u32(static_cast<uint32_t>(v & 0xFFFFFFFFULL));
        u32(static_cast<uint32_t>((v >> 32U) & 0xFFFFFFFFULL));
    }
    void str(std::string_view s) {
        u32(static_cast<uint32_t>(s.size()));
        buf.insert(buf.end(), s.begin(), s.end());
    }
};

struct LeReader {
    std::span<const uint8_t> data;
    size_t pos = 0U;
    bool u32(uint32_t& out) noexcept {
        if (data.size() - pos < 4U) {
            return false;
        }
        out = static_cast<uint32_t>(data[pos]) | (static_cast<uint32_t>(data[pos + 1U]) << 8U) |
              (static_cast<uint32_t>(data[pos + 2U]) << 16U) |
              (static_cast<uint32_t>(data[pos + 3U]) << 24U);
        pos += 4U;
        return true;
    }
    bool u64(uint64_t& out) noexcept {
        uint32_t lo = 0U;
        uint32_t hi = 0U;
        if (!u32(lo) || !u32(hi)) {
            return false;
        }
        out = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32U);
        return true;
    }
    bool str(std::string& out) {
        uint32_t len = 0U;
        if (!u32(len) || len > kMaxApakPathLen || data.size() - pos < len) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(data.data() + pos), len);
        pos += len;
        return true;
    }
};

[[nodiscard]] std::vector<uint8_t> serialize_apak_toc(std::span<const ApakEntryInfo> infos) {
    LeWriter toc;
    toc.u32(static_cast<uint32_t>(infos.size()));
    for (const auto& info : infos) {
        toc.str(info.virtual_path);
        toc.u64(info.asset_id.guid.high);
        toc.u64(info.asset_id.guid.low);
        toc.u32(info.asset_id.sub_id);
        toc.u64(info.path_hash);
        toc.u64(info.offset);
        toc.u64(info.size);
        toc.u32(info.crc32);
    }
    return toc.buf;
}

core::Result<void> parse_apak_toc(std::span<const uint8_t> toc_bytes, uint64_t toc_offset,
                                  std::vector<ApakEntryInfo>& entries,
                                  std::unordered_map<std::string, size_t>& path_index,
                                  std::unordered_map<std::string, size_t>& id_index) {
    LeReader tr{toc_bytes, 0U};
    uint32_t count = 0U;
    if (!tr.u32(count) || count > kMaxApakEntries) {
        return core::Error::make(core::ErrorCode::ParseError, "Invalid .apak entry count");
    }
    const uint64_t remaining_toc = static_cast<uint64_t>(tr.data.size() - tr.pos);
    if (static_cast<uint64_t>(count) * kMinApakRecordBytes > remaining_toc) {
        return core::Error::make(core::ErrorCode::ParseError,
                                 ".apak entry count exceeds TOC byte length");
    }
    entries.reserve(count);
    for (uint32_t i = 0U; i < count; ++i) {
        ApakEntryInfo e{};
        if (!tr.str(e.virtual_path) || !tr.u64(e.asset_id.guid.high) ||
            !tr.u64(e.asset_id.guid.low) || !tr.u32(e.asset_id.sub_id) || !tr.u64(e.path_hash) ||
            !tr.u64(e.offset) || !tr.u64(e.size) || !tr.u32(e.crc32)) {
            return core::Error::make(core::ErrorCode::ParseError, "Corrupt .apak TOC record");
        }
        auto np = Vfs::normalize_virtual_path(e.virtual_path);
        if (!np || np.value().empty() || np.value() != e.virtual_path) {
            return core::Error::make(core::ErrorCode::ParseError,
                                     "Invalid virtual path in .apak TOC");
        }
        if (e.path_hash != core::fnv1a_64(e.virtual_path)) {
            return core::Error::make(core::ErrorCode::ParseError, ".apak TOC path_hash mismatch");
        }
        if (e.offset < 16U || e.offset > toc_offset || e.size > toc_offset - e.offset) {
            return core::Error::make(core::ErrorCode::ParseError,
                                     ".apak entry offset out of bounds");
        }
        if (!path_index.emplace(e.virtual_path, i).second) {
            return core::Error::make(core::ErrorCode::ParseError,
                                     "Duplicate virtual path in .apak TOC");
        }
        if (e.asset_id.is_valid() && !id_index.emplace(e.asset_id.to_string(), i).second) {
            return core::Error::make(core::ErrorCode::ParseError, "Duplicate AssetId in .apak TOC");
        }
        entries.push_back(std::move(e));
    }
    if (tr.pos != tr.data.size()) {
        return core::Error::make(core::ErrorCode::ParseError, "Trailing bytes in .apak TOC");
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<void> write_apak(std::string_view output_path,
                              std::span<const ApakEntryInput> entries) {
    if (entries.size() > kMaxApakEntries) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Too many entries for .apak archive");
    }
    // Normalize & validate uniqueness of virtual paths and AssetIds first.
    std::vector<std::string> norm_paths;
    norm_paths.reserve(entries.size());
    std::unordered_set<std::string> seen_paths;
    std::unordered_set<std::string> seen_ids;
    for (const auto& e : entries) {
        auto np = Vfs::normalize_virtual_path(e.virtual_path);
        if (!np || np.value().empty() || np.value().size() > kMaxApakPathLen) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Invalid virtual path in .apak: " + e.virtual_path);
        }
        if (!seen_paths.insert(np.value()).second) {
            return core::Error::make(core::ErrorCode::AlreadyExists,
                                     "Duplicate .apak virtual path: " + np.value());
        }
        const core::AssetId resolved_id =
            e.asset_id.is_valid() ? e.asset_id : core::AssetId::from_path(np.value());
        if (resolved_id.is_valid() && !seen_ids.insert(resolved_id.to_string()).second) {
            return core::Error::make(core::ErrorCode::AlreadyExists,
                                     "Duplicate .apak AssetId: " + resolved_id.to_string());
        }
        norm_paths.push_back(std::move(np.value()));
    }

    // Build payload table offsets (Header = 16 bytes, followed by payload blob, followed by TOC).
    uint64_t cursor = 16U;
    std::vector<ApakEntryInfo> infos(entries.size());
    for (size_t i = 0U; i < entries.size(); ++i) {
        infos[i].virtual_path = norm_paths[i];
        infos[i].asset_id = entries[i].asset_id.is_valid()
                                ? entries[i].asset_id
                                : core::AssetId::from_path(norm_paths[i]);
        infos[i].path_hash = core::fnv1a_64(norm_paths[i]);
        infos[i].offset = cursor;
        infos[i].size = entries[i].data.size();
        infos[i].crc32 = crc32_ieee(entries[i].data);
        cursor += infos[i].size;
    }

    const uint64_t toc_offset = cursor;
    LeWriter hdr;
    hdr.u32(kApakMagic);
    hdr.u32(kApakVersion);
    hdr.u64(toc_offset);

    const std::vector<uint8_t> toc_buf = serialize_apak_toc(infos);

    const auto p = utf8_path(output_path);
    std::error_code ec;
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed to open .apak for writing: " + std::string(output_path));
    }
    ofs.write(reinterpret_cast<const char*>(hdr.buf.data()),
              static_cast<std::streamsize>(hdr.buf.size()));
    for (const auto& e : entries) {
        if (!e.data.empty()) {
            ofs.write(reinterpret_cast<const char*>(e.data.data()),
                      static_cast<std::streamsize>(e.data.size()));
        }
    }
    ofs.write(reinterpret_cast<const char*>(toc_buf.data()),
              static_cast<std::streamsize>(toc_buf.size()));
    if (!ofs) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed writing .apak: " + std::string(output_path));
    }
    return core::Result<void>::success();
}

core::Result<ApakArchive> ApakArchive::open(std::string_view path) {
    std::error_code ec;
    const auto p = utf8_path(path);
    if (!std::filesystem::is_regular_file(p, ec)) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 ".apak archive not found: " + std::string(path));
    }
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    const auto file_sz_pos = ifs ? ifs.tellg() : std::streampos(-1);
    if (file_sz_pos < 20) {
        return core::Error::make(core::ErrorCode::ParseError, "Truncated .apak archive");
    }
    const uint64_t file_size = static_cast<uint64_t>(file_sz_pos);

    uint8_t hdr_bytes[16]{};
    ifs.seekg(0);
    if (!ifs.read(reinterpret_cast<char*>(hdr_bytes), 16)) {
        return core::Error::make(core::ErrorCode::IoError, "Failed reading .apak header");
    }
    LeReader hr{hdr_bytes, 0U};
    uint32_t magic = 0U;
    uint32_t ver = 0U;
    uint64_t toc_offset = 0U;
    if (!hr.u32(magic) || !hr.u32(ver) || !hr.u64(toc_offset) || magic != kApakMagic ||
        ver != kApakVersion || toc_offset < 16U || toc_offset >= file_size) {
        return core::Error::make(core::ErrorCode::ParseError, "Invalid .apak header");
    }

    const uint64_t toc_size = file_size - toc_offset;
    if (toc_size > 256ULL * 1024ULL * 1024ULL) {
        return core::Error::make(core::ErrorCode::ParseError, ".apak TOC exceeds size cap");
    }
    std::vector<uint8_t> toc_bytes(static_cast<size_t>(toc_size));
    ifs.seekg(static_cast<std::streamoff>(toc_offset));
    if (!ifs.read(reinterpret_cast<char*>(toc_bytes.data()),
                  static_cast<std::streamsize>(toc_size))) {
        return core::Error::make(core::ErrorCode::IoError, "Failed reading .apak TOC");
    }

    ApakArchive arch;
    arch.file_path_ = std::string(path);
    arch.toc_offset_ = toc_offset;
    if (auto pr =
            parse_apak_toc(toc_bytes, toc_offset, arch.entries_, arch.path_index_, arch.id_index_);
        !pr) {
        return pr.error();
    }
    return arch;
}

const ApakEntryInfo* ApakArchive::find_path(std::string_view virtual_path) const noexcept {
    const auto it = path_index_.find(std::string(virtual_path));
    return it != path_index_.end() ? &entries_[it->second] : nullptr;
}

const ApakEntryInfo* ApakArchive::find_id(core::AssetId id) const noexcept {
    if (!id.is_valid()) {
        return nullptr;
    }
    const auto it = id_index_.find(id.to_string());
    return it != id_index_.end() ? &entries_[it->second] : nullptr;
}

core::Result<std::vector<uint8_t>> ApakArchive::read_entry(const ApakEntryInfo& info) const {
    if (toc_offset_ < 16U || info.offset < 16U || info.offset > toc_offset_ ||
        info.size > toc_offset_ - info.offset) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Invalid .apak entry bounds: " + info.virtual_path);
    }
    std::ifstream ifs(utf8_path(file_path_), std::ios::binary);
    if (!ifs) {
        return core::Error::make(core::ErrorCode::IoError, "Failed opening .apak for read");
    }
    std::vector<uint8_t> out(static_cast<size_t>(info.size));
    if (info.size > 0U) {
        ifs.seekg(static_cast<std::streamoff>(info.offset));
        if (!ifs.read(reinterpret_cast<char*>(out.data()),
                      static_cast<std::streamsize>(info.size))) {
            return core::Error::make(core::ErrorCode::IoError, "Failed reading .apak payload");
        }
    }
    if (crc32_ieee(out) != info.crc32) {
        return core::Error::make(core::ErrorCode::ValidationFailed,
                                 "CRC32 checksum mismatch for .apak entry: " + info.virtual_path);
    }
    return out;
}

} // namespace astral::assets
