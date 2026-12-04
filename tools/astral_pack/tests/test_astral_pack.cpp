#include "astral/assets/apak.hpp"
#include "astral/assets/vfs.hpp"
#include "astral/core/visitor.hpp"

#include "pack_lib.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

void check(int& failures, bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] test_astral_pack.cpp:%d: %s\n", line, expr);
        ++failures;
    }
}

#define CHECK(expr) check(failures, (expr), #expr, __LINE__)

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view name) {
        dir = std::filesystem::temp_directory_path() / name;
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_text_file(const std::filesystem::path& p, std::string_view text) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
}

void test_pack_standalone_distribution(int& failures) {
    TempDirGuard tmp("astral_pack_unit_test");
    const auto game_assets = tmp.dir / "game_assets";
    const auto dist_dir = tmp.dir / "dist";
    const auto cache_dir = tmp.dir / "cache";

    write_text_file(game_assets / "config" / "game.json", "{\"title\":\"SandboxGame\"}\n");
    write_text_file(game_assets / "features" / "hud" / "init.luau", "return {}\n");

    astral::tools::PackOptions opts{};
    opts.game_name = "sandbox_dist";
    opts.executable_path = ASTRAL_SAMPLE_GAME_EXE;
    opts.game_assets_dir = game_assets.string();
    opts.engine_assets_dir = ASTRAL_ENGINE_SHADERS_DIR;
    opts.output_dir = dist_dir.string();
    opts.cache_dir = cache_dir.string();
    opts.version = "1.2.3";
    opts.compile_shaders = true;

    auto res = astral::tools::pack_standalone_game(opts);
    CHECK(res.ok());
    if (!res.ok()) {
        return;
    }
    const auto& rep = res.value();
    CHECK(std::filesystem::is_regular_file(rep.executable_path));
    CHECK(std::filesystem::is_regular_file(rep.engine_apak_path));
    CHECK(std::filesystem::is_regular_file(rep.game_apak_path));
    CHECK(std::filesystem::is_regular_file(rep.manifest_path));
    CHECK(rep.compiled_shaders >= 14U);
    CHECK(rep.game_entries == 3U); // game.json + init.luau + AssetCatalog.json

    // Mount engine.apak (priority 0) + game.apak (priority 10) in layered VFS.
    astral::assets::Vfs vfs;
    CHECK(vfs.mount_apak("", rep.engine_apak_path, 0).ok());
    CHECK(vfs.mount_apak("", rep.game_apak_path, 10).ok());
    CHECK(vfs.exists("config/game.json"));
    CHECK(vfs.exists("features/hud/init.luau"));
    CHECK(vfs.exists("tonemap.slang.fs_tonemap.spv"));

    auto spv = vfs.read_bytes("tonemap.slang.fs_tonemap.spv");
    CHECK(spv.ok() && spv.value().size() >= 16U);
    if (spv.ok() && spv.value().size() >= 4U) {
        uint32_t magic = 0U;
        std::memcpy(&magic, spv.value().data(), sizeof(magic));
        CHECK(magic == 0x07230203U);
    }

    // Parse and verify manifest.json.
    std::string mtext;
    {
        std::ifstream mfs(rep.manifest_path, std::ios::binary);
        mtext.assign((std::istreambuf_iterator<char>(mfs)), std::istreambuf_iterator<char>());
    }
    auto mjson = astral::core::parse_json(mtext);
    CHECK(mjson.ok() && mjson.value().is_object());
    if (mjson.ok()) {
        const auto* gn = mjson.value().find("game_name");
        const auto* iso = mjson.value().find("editor_isolated");
        const auto* archs = mjson.value().find("archives");
        CHECK(gn && gn->as_string() == "sandbox_dist");
        CHECK(iso && iso->is_bool() && iso->as_bool());
        CHECK(archs && archs->is_array() && archs->as_array()->size() == 2U);
    }

    // Re-packing into the same destination directory must cleanly replace all existing outputs.
    auto res2 = astral::tools::pack_standalone_game(opts);
    if (!res2.ok()) {
        std::fprintf(stderr, "repack error: %s\n", res2.error().message.c_str());
    }
    CHECK(res2.ok());
}

void test_pack_rejects_unsafe_name(int& failures) {
    TempDirGuard tmp("astral_pack_bad_name_test");
    for (const char* bad : {"../escape", "CON", "nul", "COM1", "lpt9", "con.test", "trailing."}) {
        astral::tools::PackOptions opts{};
        opts.game_name = bad;
        opts.executable_path = ASTRAL_SAMPLE_GAME_EXE;
        opts.output_dir = (tmp.dir / "dist").string();
        auto r = astral::tools::pack_standalone_game(opts);
        CHECK(!r.ok());
    }
}

} // namespace

int main() {
    int failures = 0;
    test_pack_standalone_distribution(failures);
    test_pack_rejects_unsafe_name(failures);
    if (failures > 0) {
        std::fprintf(stderr, "astral_pack_unit_tests: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("astral_pack_unit_tests: ALL PASSED\n");
    return 0;
}
