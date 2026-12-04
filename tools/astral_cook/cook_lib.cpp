#include "cook_lib.hpp"

#include "astral/assets/apak.hpp"
#include "astral/assets/asset_meta.hpp"
#include "astral/assets/vfs.hpp"
#include "astral/core/fs.hpp"
#include "astral/core/visitor.hpp"
#include "astral/shader/compiler.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <unordered_set>

namespace astral::tools {

namespace {

[[nodiscard]] std::filesystem::path utf8_path(std::string_view s) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::string path_to_generic_utf8(const std::filesystem::path& p) {
    const auto u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

[[nodiscard]] std::string u64_hex(uint64_t v) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16U, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<size_t>(i)] = kHex[v & 0xFU];
        v >>= 4U;
    }
    return out;
}

[[nodiscard]] std::string make_temp_suffix(const void* tag) {
    std::random_device rd;
    uint64_t x = (static_cast<uint64_t>(rd()) << 32U) ^ static_cast<uint64_t>(rd());
    x ^= static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    x ^= reinterpret_cast<uintptr_t>(tag);
    return ".tmp_" + u64_hex(x);
}

[[nodiscard]] core::Result<std::vector<uint8_t>>
read_file_bytes(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed opening file for read: " + path_to_utf8(path));
    }
    const auto end_pos = ifs.tellg();
    if (end_pos < 0) {
        return core::Error::make(core::ErrorCode::IoError, "Failed measuring file size");
    }
    std::vector<uint8_t> out(static_cast<size_t>(end_pos));
    if (!out.empty()) {
        ifs.seekg(0);
        if (!ifs.read(reinterpret_cast<char*>(out.data()),
                      static_cast<std::streamsize>(out.size()))) {
            return core::Error::make(core::ErrorCode::IoError, "Failed reading file bytes");
        }
    }
    return out;
}

[[nodiscard]] core::Result<void> replace_file_safely(const std::filesystem::path& tmp,
                                                     const std::filesystem::path& dst) {
    auto rr = core::atomic_replace_file(path_to_utf8(tmp), path_to_utf8(dst));
    if (!rr) {
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        return rr.error();
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> write_file_atomic(const std::filesystem::path& dst,
                                                   std::span<const uint8_t> bytes) {
    std::error_code ec;
    if (dst.has_parent_path()) {
        std::filesystem::create_directories(dst.parent_path(), ec);
    }
    std::filesystem::path tmp = dst;
    tmp += make_temp_suffix(&dst);
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            return core::Error::make(core::ErrorCode::IoError,
                                     "Failed creating temporary file: " + path_to_utf8(tmp));
        }
        if (!bytes.empty()) {
            ofs.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        }
        ofs.flush();
        if (!ofs) {
            ofs.close();
            std::filesystem::remove(tmp, ec);
            return core::Error::make(core::ErrorCode::IoError, "Failed writing temporary file");
        }
    }
    return replace_file_safely(tmp, dst);
}

[[nodiscard]] bool is_ident_char(char c) noexcept {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

[[nodiscard]] std::string strip_slang_comments(std::string_view src) {
    std::string out;
    out.reserve(src.size());
    bool in_str = false;
    for (size_t i = 0U; i < src.size(); ++i) {
        if (in_str) {
            out.push_back(src[i]);
            if (src[i] == '\\' && i + 1U < src.size()) {
                out.push_back(src[++i]);
            } else if (src[i] == '"') {
                in_str = false;
            }
            continue;
        }
        if (src[i] == '"') {
            in_str = true;
            out.push_back(src[i]);
        } else if (src[i] == '/' && i + 1U < src.size() && src[i + 1U] == '/') {
            while (i < src.size() && src[i] != '\n') {
                ++i;
            }
            out.push_back('\n');
        } else if (src[i] == '/' && i + 1U < src.size() && src[i + 1U] == '*') {
            i += 2U;
            while (i + 1U < src.size() && !(src[i] == '*' && src[i + 1U] == '/')) {
                ++i;
            }
            ++i;
            out.push_back(' ');
        } else {
            out.push_back(src[i]);
        }
    }
    return out;
}

[[nodiscard]] bool parse_stage_attr(std::string_view text, size_t& pos,
                                    shader::ShaderStage& out_stage) noexcept {
    const size_t n = text.size();
    auto skip_ws = [&]() {
        while (pos < n && std::isspace(static_cast<unsigned char>(text[pos])) != 0) {
            ++pos;
        }
    };
    if (pos >= n || text[pos] != '[') {
        return false;
    }
    ++pos;
    skip_ws();
    if (text.substr(pos, 6U) != "shader") {
        return false;
    }
    pos += 6U;
    skip_ws();
    if (pos >= n || text[pos] != '(') {
        return false;
    }
    ++pos;
    skip_ws();
    if (pos >= n || text[pos] != '"') {
        return false;
    }
    ++pos;
    const size_t s_begin = pos;
    while (pos < n && text[pos] != '"') {
        ++pos;
    }
    if (pos >= n) {
        return false;
    }
    const std::string_view stage_sv = text.substr(s_begin, pos - s_begin);
    ++pos;
    skip_ws();
    if (pos >= n || text[pos] != ')') {
        return false;
    }
    ++pos;
    skip_ws();
    if (pos >= n || text[pos] != ']') {
        return false;
    }
    ++pos;

    if (stage_sv == "vertex") {
        out_stage = shader::ShaderStage::Vertex;
        return true;
    }
    if (stage_sv == "fragment") {
        out_stage = shader::ShaderStage::Fragment;
        return true;
    }
    if (stage_sv == "compute") {
        out_stage = shader::ShaderStage::Compute;
        return true;
    }
    return false;
}

[[nodiscard]] std::string parse_following_func_name(std::string_view text, size_t pos) {
    const size_t n = text.size();
    while (pos < n) {
        while (pos < n && std::isspace(static_cast<unsigned char>(text[pos])) != 0) {
            ++pos;
        }
        if (pos < n && text[pos] == '[') {
            int depth = 1;
            ++pos;
            while (pos < n && depth > 0) {
                if (text[pos] == '[') {
                    ++depth;
                } else if (text[pos] == ']') {
                    --depth;
                }
                ++pos;
            }
            continue;
        }
        break;
    }
    std::string last_ident;
    while (pos < n) {
        if (std::isspace(static_cast<unsigned char>(text[pos])) != 0) {
            ++pos;
            continue;
        }
        if (text[pos] == '(') {
            return last_ident;
        }
        if (text[pos] == ';' || text[pos] == '{') {
            return {};
        }
        if (is_ident_char(text[pos])) {
            const size_t start = pos;
            while (pos < n && is_ident_char(text[pos])) {
                ++pos;
            }
            last_ident.assign(text.substr(start, pos - start));
            continue;
        }
        ++pos;
    }
    return {};
}

struct DiscoveredFile {
    std::filesystem::path host_path;
    std::string virtual_path;
};

[[nodiscard]] core::Result<std::vector<DiscoveredFile>>
collect_source_files(const std::filesystem::path& root) {
    std::error_code ec;
    if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec)) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "Cook input directory not found: " + path_to_utf8(root));
    }
    std::vector<DiscoveredFile> out;
    auto it = std::filesystem::recursive_directory_iterator(
        root, std::filesystem::directory_options::none, ec);
    if (ec) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed enumerating cook input directory: " + path_to_utf8(root));
    }
    for (; it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            return core::Error::make(core::ErrorCode::IoError,
                                     "Directory traversal error in cook input");
        }
        const auto st = it->symlink_status(ec);
        if (ec || std::filesystem::is_symlink(st)) {
            if (it->is_directory(ec)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        const std::string fname = path_to_utf8(it->path().filename());
        if (!fname.empty() && fname[0] == '.') {
            if (std::filesystem::is_directory(st)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!std::filesystem::is_regular_file(st)) {
            continue;
        }
        if (to_lower_ascii(path_to_utf8(it->path().extension())) == ".ameta") {
            continue;
        }
        const std::filesystem::path rel = std::filesystem::relative(it->path(), root, ec);
        if (ec) {
            return core::Error::make(core::ErrorCode::IoError, "Failed computing relative path");
        }
        const std::string rel_utf8 = path_to_generic_utf8(rel);
        auto vp = assets::Vfs::normalize_virtual_path(rel_utf8);
        if (!vp || vp.value().empty()) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Invalid asset virtual path: " + rel_utf8);
        }
        if (vp.value() == "AssetCatalog.json") {
            return core::Error::make(core::ErrorCode::AlreadyExists,
                                     "Reserved asset path 'AssetCatalog.json' found in source dir");
        }
        out.push_back(DiscoveredFile{it->path(), std::move(vp.value())});
    }
    std::sort(out.begin(), out.end(), [](const DiscoveredFile& a, const DiscoveredFile& b) {
        return a.virtual_path < b.virtual_path;
    });
    return out;
}

[[nodiscard]] core::Result<core::AssetId>
resolve_file_asset_id(const DiscoveredFile& df, std::string_view asset_type, bool write_ameta) {
    const std::string host_utf8 = path_to_utf8(df.host_path);
    const std::string meta_path = host_utf8 + ".ameta";
    auto existing = assets::read_asset_meta(meta_path);
    if (existing.ok()) {
        return existing.value().id;
    }
    if (existing.error().code != core::ErrorCode::NotFound) {
        return existing.error();
    }
    if (write_ameta) {
        auto created = assets::ensure_asset_meta(host_utf8, asset_type);
        if (!created) {
            return created.error();
        }
        return created.value().id;
    }
    return core::AssetId::from_path(df.virtual_path, 0U);
}

[[nodiscard]] core::Result<void>
cook_slang_file(const DiscoveredFile& df, const std::filesystem::path& input_root,
                const std::vector<uint8_t>& raw_bytes, shader::ShaderCompiler& compiler,
                const CookOptions& options, std::vector<assets::ApakEntryInput>& entries,
                CookCatalogRecord& record, CookReport& report) {
    const std::string_view src(reinterpret_cast<const char*>(raw_bytes.data()), raw_bytes.size());
    const std::vector<SlangEntryPoint> eps = discover_slang_entrypoints(src);
    if (eps.empty()) {
        return core::Result<void>::success();
    }
    if (!compiler.is_available()) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "slangc compiler not found while cooking shader: " +
                                     df.virtual_path);
    }
    for (const SlangEntryPoint& ep : eps) {
        shader::ShaderCompileRequest req{};
        req.source_path = path_to_utf8(df.host_path);
        req.entry_point = ep.name;
        req.stage = ep.stage;
        req.include_dirs.push_back(path_to_utf8(input_root));
        if (df.host_path.has_parent_path()) {
            req.include_dirs.push_back(path_to_utf8(df.host_path.parent_path()));
        }
        req.optimize = options.optimize_shaders;
        req.validate_spirv = options.validate_assets;

        bool hit = false;
        auto compiled = compiler.compile(req, &hit);
        if (!compiled) {
            return compiled.error();
        }
        if (hit) {
            ++report.shader_cache_hits;
        }
        ++report.compiled_shaders;

        const std::string spv_vpath = df.virtual_path + "." + ep.name + ".spv";
        const auto& words = compiled.value().spirv;
        std::vector<uint8_t> spv_bytes(words.size() * sizeof(uint32_t));
        if (!spv_bytes.empty()) {
            std::memcpy(spv_bytes.data(), words.data(), spv_bytes.size());
        }
        entries.push_back(assets::ApakEntryInput{spv_vpath, core::AssetId::from_path(spv_vpath, 0U),
                                                 std::move(spv_bytes)});
        record.cooked_artifacts.push_back(spv_vpath);
    }
    return core::Result<void>::success();
}

[[nodiscard]] std::string build_catalog_json(const CookReport& report) {
    core::JsonValue::Array arr;
    for (const CookCatalogRecord& rec : report.catalog) {
        core::JsonValue::Array arts;
        for (const std::string& a : rec.cooked_artifacts) {
            arts.emplace_back(a);
        }
        core::JsonValue::Object o;
        o.emplace("virtual_path", core::JsonValue(rec.virtual_path));
        o.emplace("asset_id", core::JsonValue(rec.asset_id.to_string()));
        o.emplace("asset_type", core::JsonValue(rec.asset_type));
        o.emplace("size_bytes", core::JsonValue(static_cast<int64_t>(rec.size_bytes)));
        o.emplace("content_hash", core::JsonValue(u64_hex(rec.content_hash)));
        o.emplace("cooked_artifacts", core::JsonValue(std::move(arts)));
        arr.emplace_back(std::move(o));
    }
    core::JsonValue::Object root;
    root.emplace("schema_version", core::JsonValue(1));
    root.emplace("source_files", core::JsonValue(report.source_files));
    root.emplace("compiled_shaders", core::JsonValue(report.compiled_shaders));
    root.emplace("entries", core::JsonValue(std::move(arr)));
    return core::dump_json(core::JsonValue(std::move(root)), true);
}

[[nodiscard]] core::Result<uint64_t>
write_and_verify_apak_atomic(const std::filesystem::path& output_path,
                             std::span<const assets::ApakEntryInput> entries) {
    std::filesystem::path tmp = output_path;
    tmp += make_temp_suffix(&output_path);
    const std::string tmp_utf8 = path_to_utf8(tmp);
    std::error_code ec;
    if (auto wr = assets::write_apak(tmp_utf8, entries); !wr) {
        std::filesystem::remove(tmp, ec);
        return wr.error();
    }
    auto verify = assets::ApakArchive::open(tmp_utf8);
    if (!verify) {
        std::filesystem::remove(tmp, ec);
        return verify.error();
    }
    if (auto rr = replace_file_safely(tmp, output_path); !rr) {
        return rr.error();
    }
    const uint64_t sz = std::filesystem::file_size(output_path, ec);
    return ec ? 0ULL : sz;
}

} // namespace

std::vector<SlangEntryPoint> discover_slang_entrypoints(std::string_view source) {
    const std::string cleaned = strip_slang_comments(source);
    std::vector<SlangEntryPoint> out;
    std::unordered_set<std::string> seen;
    for (size_t i = 0U; i < cleaned.size(); ++i) {
        if (cleaned[i] != '[') {
            continue;
        }
        size_t cursor = i;
        shader::ShaderStage stage = shader::ShaderStage::Vertex;
        if (!parse_stage_attr(cleaned, cursor, stage)) {
            continue;
        }
        std::string fn = parse_following_func_name(cleaned, cursor);
        if (!fn.empty() && seen.insert(fn).second) {
            out.push_back(SlangEntryPoint{std::move(fn), stage});
        }
        i = cursor > 0U ? (cursor - 1U) : i;
    }
    return out;
}

std::string infer_asset_type(std::string_view virtual_path) {
    const std::filesystem::path p(virtual_path);
    const std::string ext = to_lower_ascii(p.extension().string());
    if (ext == ".slang" || ext == ".spv") {
        return "shader";
    }
    if (ext == ".gltf" || ext == ".glb") {
        return "mesh";
    }
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".ktx2") {
        return "texture";
    }
    if (ext == ".hdr" || ext == ".exr") {
        return "hdri";
    }
    if (ext == ".wav" || ext == ".ogg" || ext == ".mp3") {
        return "audio";
    }
    if (ext == ".luau" || ext == ".lua") {
        return "script";
    }
    if (ext == ".json") {
        return "json";
    }
    return "generic";
}

core::Result<CookReport> cook_assets(const CookOptions& options) {
    if (options.input_dir.empty() || options.output_apak.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "cook_assets requires non-empty input_dir and output_apak");
    }
    const std::filesystem::path input_root = utf8_path(options.input_dir);
    auto files = collect_source_files(input_root);
    if (!files) {
        return files.error();
    }

    shader::ShaderCompilerConfig scfg{};
    scfg.cache_dir = options.cache_dir;
    shader::ShaderCompiler compiler(std::move(scfg));

    CookReport report{};
    std::vector<assets::ApakEntryInput> entries;
    entries.reserve(files.value().size() + 1U);

    for (const DiscoveredFile& df : files.value()) {
        auto bytes = read_file_bytes(df.host_path);
        if (!bytes) {
            return bytes.error();
        }
        const std::string asset_type = infer_asset_type(df.virtual_path);
        if (options.validate_assets && asset_type == "json") {
            const std::string_view jsv(reinterpret_cast<const char*>(bytes.value().data()),
                                       bytes.value().size());
            if (auto pj = core::parse_json(jsv); !pj) {
                return core::Error::make(core::ErrorCode::ParseError,
                                         "Invalid JSON asset '" + df.virtual_path +
                                             "': " + pj.error().message);
            }
        }
        auto aid = resolve_file_asset_id(df, asset_type, options.write_ameta);
        if (!aid) {
            return aid.error();
        }

        CookCatalogRecord rec{};
        rec.virtual_path = df.virtual_path;
        rec.asset_id = aid.value();
        rec.asset_type = asset_type;
        rec.size_bytes = bytes.value().size();
        rec.content_hash = core::fnv1a_64(std::string_view(
            reinterpret_cast<const char*>(bytes.value().data()), bytes.value().size()));

        if (options.compile_shaders && asset_type == "shader" &&
            to_lower_ascii(path_to_utf8(df.host_path.extension())) == ".slang") {
            if (auto sr = cook_slang_file(df, input_root, bytes.value(), compiler, options, entries,
                                          rec, report);
                !sr) {
                return sr.error();
            }
        }

        entries.push_back(
            assets::ApakEntryInput{df.virtual_path, aid.value(), std::move(bytes.value())});
        report.catalog.push_back(std::move(rec));
        ++report.source_files;
    }

    const std::string catalog_text = build_catalog_json(report);
    std::vector<uint8_t> cat_bytes(catalog_text.begin(), catalog_text.end());
    entries.push_back(assets::ApakEntryInput{
        "AssetCatalog.json", core::AssetId::from_path("AssetCatalog.json", 0U), cat_bytes});

    auto out_sz = write_and_verify_apak_atomic(utf8_path(options.output_apak), entries);
    if (!out_sz) {
        return out_sz.error();
    }
    report.packed_entries = static_cast<uint32_t>(entries.size());
    report.output_bytes = out_sz.value();

    if (!options.catalog_out.empty()) {
        if (auto wr = write_file_atomic(utf8_path(options.catalog_out), cat_bytes); !wr) {
            return wr.error();
        }
    }
    return report;
}

} // namespace astral::tools
