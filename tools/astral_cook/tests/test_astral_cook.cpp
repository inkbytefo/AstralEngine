#include "astral/assets/apak.hpp"
#include "astral/assets/asset_meta.hpp"
#include "astral/assets/vfs.hpp"
#include "astral/core/visitor.hpp"

#include "cook_lib.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

void check(int& failures, bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] test_astral_cook.cpp:%d: %s\n", line, expr);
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

void test_discover_slang_entrypoints(int& failures) {
    const std::string src = R"(
        // [shader("vertex")]
        // void ignored_comment() {}
        /* [shader("fragment")] void ignored_block() {} */
        [shader("compute")]
        [numthreads(8, 8, 1)]
        void cs_pass(uint3 tid : SV_DispatchThreadID) {}

        [shader("vertex")]
        VsOut vs_main(uint vid : SV_VertexID) {}

        [shader("fragment")]
        float4 fs_main(VsOut inp) : SV_Target { return float4(1); }
    )";
    const auto eps = astral::tools::discover_slang_entrypoints(src);
    CHECK(eps.size() == 3U);
    if (eps.size() == 3U) {
        CHECK(eps[0].name == "cs_pass" && eps[0].stage == astral::shader::ShaderStage::Compute);
        CHECK(eps[1].name == "vs_main" && eps[1].stage == astral::shader::ShaderStage::Vertex);
        CHECK(eps[2].name == "fs_main" && eps[2].stage == astral::shader::ShaderStage::Fragment);
    }
}

void test_cook_assets_and_shaders_roundtrip(int& failures) {
    TempDirGuard tmp("astral_cook_unit_test");
    const auto src_dir = tmp.dir / "assets";
    const auto out_apak = tmp.dir / "cooked.apak";
    const auto cat_path = tmp.dir / "catalog.json";
    const auto cache_dir = tmp.dir / "cache";

    write_text_file(src_dir / "scenes" / "level1.json", "{\"name\":\"level1\",\"version\":1}\n");
    write_text_file(src_dir / "scripts" / "score.luau", "return { points = 100 }\n");
    write_text_file(src_dir / "shaders" / "simple.slang", R"(
        [shader("vertex")]
        float4 vs_tri(uint vid : SV_VertexID) : SV_Position {
            return float4(0.0, 0.0, 0.0, 1.0);
        }
        [shader("fragment")]
        float4 fs_tri() : SV_Target {
            return float4(1.0, 0.5, 0.25, 1.0);
        }
    )");

    astral::tools::CookOptions opts{};
    opts.input_dir = src_dir.string();
    opts.output_apak = out_apak.string();
    opts.cache_dir = cache_dir.string();
    opts.catalog_out = cat_path.string();
    opts.write_ameta = true;
    opts.compile_shaders = true;
    opts.validate_assets = true;

    auto r1 = astral::tools::cook_assets(opts);
    CHECK(r1.ok());
    if (!r1.ok()) {
        return;
    }
    CHECK(r1.value().source_files == 3U);
    CHECK(r1.value().compiled_shaders == 2U);
    CHECK(r1.value().packed_entries == 6U); // 3 sources + 2 .spv + AssetCatalog.json
    CHECK(std::filesystem::exists(src_dir / "scenes" / "level1.json.ameta"));
    CHECK(std::filesystem::exists(cat_path));

    // Re-cook with warm disk cache hits both compiled shaders.
    auto r2 = astral::tools::cook_assets(opts);
    CHECK(r2.ok());
    if (r2.ok()) {
        CHECK(r2.value().shader_cache_hits == 2U);
    }

    // Mount cooked .apak in VFS and verify CRC32-verified reads & AssetId resolution.
    astral::assets::Vfs vfs;
    CHECK(vfs.mount_apak("", out_apak.string(), 10).ok());
    CHECK(vfs.exists("AssetCatalog.json"));
    CHECK(vfs.exists("scenes/level1.json"));
    CHECK(vfs.exists("shaders/simple.slang.vs_tri.spv"));
    CHECK(vfs.exists("shaders/simple.slang.fs_tri.spv"));

    auto spv = vfs.read_bytes("shaders/simple.slang.vs_tri.spv");
    CHECK(spv.ok() && spv.value().size() >= 16U);
    if (spv.ok() && spv.value().size() >= 4U) {
        uint32_t magic = 0U;
        std::memcpy(&magic, spv.value().data(), sizeof(magic));
        CHECK(magic == 0x07230203U);
    }

    auto meta =
        astral::assets::read_asset_meta((src_dir / "scenes" / "level1.json.ameta").string());
    CHECK(meta.ok());
    if (meta.ok()) {
        auto by_id = vfs.read_by_id(meta.value().id);
        CHECK(by_id.ok());
    }
}

void test_cook_rejects_invalid_json(int& failures) {
    TempDirGuard tmp("astral_cook_bad_json_test");
    const auto src_dir = tmp.dir / "bad_assets";
    write_text_file(src_dir / "broken.json", "{ not valid json ");

    astral::tools::CookOptions opts{};
    opts.input_dir = src_dir.string();
    opts.output_apak = (tmp.dir / "bad.apak").string();
    opts.compile_shaders = false;
    opts.validate_assets = true;

    auto r = astral::tools::cook_assets(opts);
    CHECK(!r.ok());
    CHECK(!std::filesystem::exists(tmp.dir / "bad.apak"));
}

void test_cook_real_engine_shaders(int& failures) {
    TempDirGuard tmp("astral_cook_engine_shaders_test");
    const auto out_apak = tmp.dir / "engine.apak";
    astral::tools::CookOptions opts{};
    opts.input_dir = ASTRAL_ENGINE_SHADERS_DIR;
    opts.output_apak = out_apak.string();
    opts.cache_dir = (tmp.dir / "shader_cache").string();
    opts.write_ameta = false;
    opts.compile_shaders = true;
    opts.validate_assets = true;

    auto r = astral::tools::cook_assets(opts);
    CHECK(r.ok());
    if (r.ok()) {
        CHECK(r.value().compiled_shaders >= 14U);
        auto arch = astral::assets::ApakArchive::open(out_apak.string());
        CHECK(arch.ok());
        if (arch.ok()) {
            CHECK(arch.value().find_path("tonemap.slang.fs_tonemap.spv") != nullptr);
            CHECK(arch.value().find_path("pbr_forward.slang.fs_pbr.spv") != nullptr);
            CHECK(arch.value().find_path("AssetCatalog.json") != nullptr);
        }
    }
}

} // namespace

int main() {
    int failures = 0;
    test_discover_slang_entrypoints(failures);
    test_cook_assets_and_shaders_roundtrip(failures);
    test_cook_rejects_invalid_json(failures);
    test_cook_real_engine_shaders(failures);
    if (failures > 0) {
        std::fprintf(stderr, "astral_cook_unit_tests: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("astral_cook_unit_tests: ALL PASSED\n");
    return 0;
}
