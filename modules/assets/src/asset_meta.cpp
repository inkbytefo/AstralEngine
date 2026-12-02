#include "astral/assets/asset_meta.hpp"

#include "astral/core/visitor.hpp"

#include <filesystem>
#include <fstream>

namespace astral::assets {

namespace {

[[nodiscard]] std::filesystem::path utf8_path(std::string_view s) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] uint64_t hash_file_fnv64(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        return 0U;
    }
    uint64_t h = 14695981039346656037ULL;
    char buf[4096]{};
    while (ifs.read(buf, sizeof(buf)) || ifs.gcount() > 0) {
        const auto n = static_cast<size_t>(ifs.gcount());
        h = core::fnv1a_64(std::string_view(buf, n), h);
    }
    return h;
}

[[nodiscard]] std::string u64_to_hex(uint64_t v) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16U, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<size_t>(i)] = kHex[v & 0xFU];
        v >>= 4U;
    }
    return out;
}

[[nodiscard]] bool parse_hex_u64(std::string_view s, uint64_t& out) noexcept {
    if (s.empty() || s.size() > 16U) {
        return false;
    }
    uint64_t val = 0U;
    for (char ch : s) {
        uint64_t nib = 0U;
        if (ch >= '0' && ch <= '9') {
            nib = static_cast<uint64_t>(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            nib = static_cast<uint64_t>(10 + (ch - 'a'));
        } else if (ch >= 'A' && ch <= 'F') {
            nib = static_cast<uint64_t>(10 + (ch - 'A'));
        } else {
            return false;
        }
        val = (val << 4U) | nib;
    }
    out = val;
    return true;
}

} // namespace

core::Result<AssetMeta> read_asset_meta(std::string_view meta_path) {
    std::error_code ec;
    const auto p = utf8_path(meta_path);
    if (!std::filesystem::is_regular_file(p, ec)) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 ".ameta file not found: " + std::string(meta_path));
    }
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    const auto sz = ifs ? ifs.tellg() : std::streampos(-1);
    if (sz <= 0) {
        return core::Error::make(core::ErrorCode::ParseError, "Empty .ameta file");
    }
    std::string text(static_cast<size_t>(sz), '\0');
    ifs.seekg(0);
    if (!ifs.read(text.data(), sz)) {
        return core::Error::make(core::ErrorCode::IoError, "Failed reading .ameta file");
    }
    auto parsed = core::parse_json(text);
    if (!parsed || !parsed.value().is_object()) {
        return core::Error::make(core::ErrorCode::ParseError, "Invalid .ameta JSON");
    }
    const auto& obj = parsed.value();
    const auto* guid_v = obj.find("guid");
    if (!guid_v || !guid_v->is_string()) {
        return core::Error::make(core::ErrorCode::ParseError, "Missing 'guid' in .ameta");
    }
    auto uuid = core::Uuid128::parse(guid_v->as_string());
    if (!uuid) {
        return uuid.error();
    }

    AssetMeta meta{};
    meta.id.guid = uuid.value();
    if (const auto* sub = obj.find("sub_id"); sub && sub->is_int()) {
        meta.id.sub_id = static_cast<uint32_t>(std::max<int64_t>(0, sub->as_int()));
    }
    if (const auto* ty = obj.find("asset_type"); ty && ty->is_string()) {
        meta.asset_type = std::string(ty->as_string());
    }
    if (const auto* src = obj.find("source_path"); src && src->is_string()) {
        meta.source_path = std::string(src->as_string());
    }
    if (const auto* h = obj.find("source_hash"); h != nullptr) {
        if (h->is_string()) {
            uint64_t parsed_hash = 0U;
            if (!parse_hex_u64(h->as_string(), parsed_hash)) {
                return core::Error::make(core::ErrorCode::ParseError,
                                         "Invalid hex 'source_hash' in .ameta");
            }
            meta.source_hash = parsed_hash;
        } else if (h->is_int()) {
            meta.source_hash = static_cast<uint64_t>(h->as_int());
        }
    }
    if (const auto* srgb = obj.find("srgb"); srgb && srgb->is_bool()) {
        meta.srgb = srgb->as_bool();
    }
    if (const auto* mips = obj.find("generate_mips"); mips && mips->is_bool()) {
        meta.generate_mips = mips->as_bool();
    }
    return meta;
}

core::Result<void> write_asset_meta(std::string_view meta_path, const AssetMeta& meta) {
    if (!meta.id.is_valid()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "AssetMeta requires valid AssetId");
    }
    core::JsonValue::Object obj;
    obj.emplace("version", core::JsonValue(1));
    obj.emplace("guid", core::JsonValue(meta.id.guid.to_string()));
    obj.emplace("sub_id", core::JsonValue(meta.id.sub_id));
    obj.emplace("asset_type", core::JsonValue(meta.asset_type));
    obj.emplace("source_path", core::JsonValue(meta.source_path));
    obj.emplace("source_hash", core::JsonValue(u64_to_hex(meta.source_hash)));
    obj.emplace("srgb", core::JsonValue(meta.srgb));
    obj.emplace("generate_mips", core::JsonValue(meta.generate_mips));

    const std::string text = core::dump_json(core::JsonValue(std::move(obj)), true);
    const auto p = utf8_path(meta_path);
    std::error_code ec;
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed opening .ameta for write: " + std::string(meta_path));
    }
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!ofs) {
        return core::Error::make(core::ErrorCode::IoError, "Failed writing .ameta");
    }
    return core::Result<void>::success();
}

core::Result<AssetMeta> ensure_asset_meta(std::string_view asset_path,
                                          std::string_view asset_type) {
    std::error_code ec;
    const auto ap = utf8_path(asset_path);
    if (!std::filesystem::is_regular_file(ap, ec)) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "Source asset not found: " + std::string(asset_path));
    }
    const std::string meta_path = std::string(asset_path) + ".ameta";
    auto existing = read_asset_meta(meta_path);
    if (existing.ok()) {
        return existing;
    }
    if (existing.error().code != core::ErrorCode::NotFound) {
        return existing.error();
    }
    AssetMeta meta{};
    meta.id = core::AssetId::from_path(asset_path, 0U);
    meta.asset_type = std::string(asset_type);
    meta.source_path = std::string(asset_path);
    meta.source_hash = hash_file_fnv64(ap);
    if (auto w = write_asset_meta(meta_path, meta); !w) {
        return w.error();
    }
    return meta;
}

} // namespace astral::assets
