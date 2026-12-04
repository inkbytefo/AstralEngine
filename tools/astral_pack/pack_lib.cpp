#include "pack_lib.hpp"

#include "astral/assets/apak.hpp"
#include "astral/core/fs.hpp"
#include "astral/core/visitor.hpp"

#include "cook_lib.hpp"

#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <span>
#include <string_view>
#include <vector>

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

[[nodiscard]] bool is_windows_reserved_device_name(std::string_view name) noexcept {
    const size_t dot = name.find('.');
    const std::string_view stem = (dot == std::string_view::npos) ? name : name.substr(0U, dot);
    if (stem.size() < 3U || stem.size() > 4U) {
        return false;
    }
    char up[4]{};
    for (size_t i = 0U; i < stem.size(); ++i) {
        const char c = stem[i];
        up[i] = (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
    }
    const std::string_view s(up, stem.size());
    if (s == "CON" || s == "PRN" || s == "AUX" || s == "NUL") {
        return true;
    }
    if (s.size() == 4U && (s.starts_with("COM") || s.starts_with("LPT")) && s[3] >= '1' &&
        s[3] <= '9') {
        return true;
    }
    return false;
}

[[nodiscard]] bool is_safe_game_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 64U || name == "." || name == ".." || name.back() == '.' ||
        name.back() == ' ') {
        return false;
    }
    for (char c : name) {
        const bool ok =
            std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-' || c == '.';
        if (!ok) {
            return false;
        }
    }
    return !is_windows_reserved_device_name(name);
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

[[nodiscard]] core::Result<uint64_t> hash_file_fnv64(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed opening file for hashing: " + path_to_utf8(path));
    }
    uint64_t h = 14695981039346656037ULL;
    char buf[8192]{};
    while (ifs.read(buf, sizeof(buf)) || ifs.gcount() > 0) {
        h = core::fnv1a_64(std::string_view(buf, static_cast<size_t>(ifs.gcount())), h);
    }
    if (ifs.bad()) {
        return core::Error::make(core::ErrorCode::IoError, "Read error while hashing file");
    }
    return h;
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

[[nodiscard]] core::Result<void> write_text_atomic(const std::filesystem::path& dst,
                                                   std::string_view text) {
    std::error_code ec;
    std::filesystem::path tmp = dst;
    tmp += make_temp_suffix(&dst);
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            return core::Error::make(core::ErrorCode::IoError,
                                     "Failed creating temporary file: " + path_to_utf8(tmp));
        }
        ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
        ofs.flush();
        if (!ofs) {
            ofs.close();
            std::filesystem::remove(tmp, ec);
            return core::Error::make(core::ErrorCode::IoError, "Failed writing temporary file");
        }
    }
    return replace_file_safely(tmp, dst);
}

[[nodiscard]] core::Result<uint64_t> copy_executable_atomic(const std::filesystem::path& src,
                                                            const std::filesystem::path& dst) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(src, ec)) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "Game executable not found: " + path_to_utf8(src));
    }
    if (std::filesystem::exists(dst, ec) && std::filesystem::equivalent(src, dst, ec)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Destination executable path resolves to source executable");
    }
    std::filesystem::path tmp = dst;
    tmp += make_temp_suffix(&dst);
    std::filesystem::copy_file(src, tmp, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed copying executable to: " + path_to_utf8(dst));
    }
    const auto src_perms = std::filesystem::status(src, ec).permissions();
    if (!ec) {
        std::filesystem::permissions(tmp, src_perms, ec);
    }
    if (auto rr = replace_file_safely(tmp, dst); !rr) {
        return rr.error();
    }
    const uint64_t sz = std::filesystem::file_size(dst, ec);
    return ec ? 0ULL : sz;
}

[[nodiscard]] core::Result<CookReport> cook_or_create_empty_apak(const std::string& input_dir,
                                                                 const std::filesystem::path& out,
                                                                 const PackOptions& options) {
    if (!input_dir.empty()) {
        CookOptions copts{};
        copts.input_dir = input_dir;
        copts.output_apak = path_to_utf8(out);
        copts.cache_dir = options.cache_dir;
        copts.write_ameta = false;
        copts.compile_shaders = options.compile_shaders;
        copts.validate_assets = options.validate_assets;
        return cook_assets(copts);
    }

    const std::string empty_cat =
        "{\n  \"compiled_shaders\": 0,\n  \"entries\": [],\n  \"schema_version\": 1,\n"
        "  \"source_files\": 0\n}\n";
    assets::ApakEntryInput cat{};
    cat.virtual_path = "AssetCatalog.json";
    cat.asset_id = core::AssetId::from_path("AssetCatalog.json", 0U);
    cat.data.assign(empty_cat.begin(), empty_cat.end());

    std::filesystem::path tmp = out;
    tmp += make_temp_suffix(&out);
    const std::string tmp_utf8 = path_to_utf8(tmp);
    std::error_code ec;
    if (auto wr = assets::write_apak(tmp_utf8, std::span(&cat, 1U)); !wr) {
        std::filesystem::remove(tmp, ec);
        return wr.error();
    }
    if (auto op = assets::ApakArchive::open(tmp_utf8); !op) {
        std::filesystem::remove(tmp, ec);
        return op.error();
    }
    if (auto rr = replace_file_safely(tmp, out); !rr) {
        return rr.error();
    }
    CookReport rep{};
    rep.packed_entries = 1U;
    rep.output_bytes = std::filesystem::file_size(out, ec);
    return rep;
}

[[nodiscard]] std::string build_manifest_json(const PackOptions& opts, const PackReport& report,
                                              std::string_view exe_filename, uint64_t exe_hash,
                                              uint32_t engine_shaders, uint32_t game_shaders) {
    auto make_arch_obj = [](std::string name, int32_t priority, uint32_t entries, uint64_t bytes,
                            uint32_t shaders) {
        core::JsonValue::Object a;
        a.emplace("path", core::JsonValue(std::move(name)));
        a.emplace("priority", core::JsonValue(priority));
        a.emplace("entries", core::JsonValue(entries));
        a.emplace("size_bytes", core::JsonValue(static_cast<int64_t>(bytes)));
        a.emplace("compiled_shaders", core::JsonValue(shaders));
        return core::JsonValue(std::move(a));
    };

    core::JsonValue::Array archives;
    archives.push_back(make_arch_obj("engine.apak", 0, report.engine_entries,
                                     report.engine_apak_bytes, engine_shaders));
    archives.push_back(
        make_arch_obj("game.apak", 10, report.game_entries, report.game_apak_bytes, game_shaders));

    core::JsonValue::Object root;
    root.emplace("schema_version", core::JsonValue(1));
    root.emplace("game_name", core::JsonValue(opts.game_name));
    root.emplace("version", core::JsonValue(opts.version));
    root.emplace("executable", core::JsonValue(std::string(exe_filename)));
    root.emplace("executable_size_bytes",
                 core::JsonValue(static_cast<int64_t>(report.executable_bytes)));
    root.emplace("executable_hash", core::JsonValue(u64_hex(exe_hash)));
    root.emplace("editor_isolated", core::JsonValue(true));
    root.emplace("archives", core::JsonValue(std::move(archives)));
    return core::dump_json(core::JsonValue(std::move(root)), true);
}

} // namespace

core::Result<PackReport> pack_standalone_game(const PackOptions& options) {
    if (!is_safe_game_name(options.game_name)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Invalid game_name (use [A-Za-z0-9._-]): " + options.game_name);
    }
    if (options.executable_path.empty() || options.output_dir.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "pack_standalone_game requires executable_path and output_dir");
    }

    const std::filesystem::path out_dir = utf8_path(options.output_dir);
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    if (ec) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed creating package output directory: " +
                                     path_to_utf8(out_dir));
    }

    const std::filesystem::path src_exe = utf8_path(options.executable_path);
    const std::string exe_ext = path_to_utf8(src_exe.extension());
    const std::string dst_exe_name = options.game_name + exe_ext;
    const std::filesystem::path dst_exe = out_dir / utf8_path(dst_exe_name);
    auto exe_sz = copy_executable_atomic(src_exe, dst_exe);
    if (!exe_sz) {
        return exe_sz.error();
    }
    auto exe_hash = hash_file_fnv64(dst_exe);
    if (!exe_hash) {
        return exe_hash.error();
    }

    const std::filesystem::path engine_apak = out_dir / "engine.apak";
    auto eng_res = cook_or_create_empty_apak(options.engine_assets_dir, engine_apak, options);
    if (!eng_res) {
        return eng_res.error();
    }

    const std::filesystem::path game_apak = out_dir / "game.apak";
    auto game_res = cook_or_create_empty_apak(options.game_assets_dir, game_apak, options);
    if (!game_res) {
        return game_res.error();
    }

    PackReport report{};
    report.output_dir = path_to_utf8(out_dir);
    report.executable_path = path_to_utf8(dst_exe);
    report.engine_apak_path = path_to_utf8(engine_apak);
    report.game_apak_path = path_to_utf8(game_apak);
    report.manifest_path = path_to_utf8(out_dir / "manifest.json");
    report.executable_bytes = exe_sz.value();
    report.engine_entries = eng_res.value().packed_entries;
    report.engine_apak_bytes = eng_res.value().output_bytes;
    report.game_entries = game_res.value().packed_entries;
    report.game_apak_bytes = game_res.value().output_bytes;
    report.compiled_shaders = eng_res.value().compiled_shaders + game_res.value().compiled_shaders;

    const std::string manifest_text =
        build_manifest_json(options, report, dst_exe_name, exe_hash.value(),
                            eng_res.value().compiled_shaders, game_res.value().compiled_shaders);
    if (auto mr = write_text_atomic(out_dir / "manifest.json", manifest_text); !mr) {
        return mr.error();
    }
    return report;
}

} // namespace astral::tools
