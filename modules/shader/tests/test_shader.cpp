#include "astral/shader/compiler.hpp"
#include "astral/shader/hot_reload.hpp"
#include "astral/shader/shader_binary.hpp"

#include "astral_test.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace {

namespace fs = std::filesystem;

struct ScopedTempDir {
    fs::path path;
    explicit ScopedTempDir(const char* name)
        : path(fs::temp_directory_path() /
               (std::string("astral_shader_test_") + name + "_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
        fs::create_directories(path);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void write_file(const fs::path& path, std::string_view text) {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
}

} // namespace

ASTRAL_TEST(shader_compile_reflect_cache_and_import_invalidation) {
    using namespace astral::shader;

    ScopedTempDir tmp("reflect_cache");
    const fs::path cache_dir = tmp.path / "cache";
    const fs::path inc_dir = tmp.path / "shaders";
    fs::create_directories(inc_dir);

    const fs::path common_path = inc_dir / "common_math.slang";
    write_file(common_path, R"(
module common_math;
public float4 tint_color(float4 c) { return c * float4(1.0, 0.5, 0.25, 1.0); }
)");

    const fs::path main_path = inc_dir / "lit_sample.slang";
    write_file(main_path, R"(
import common_math;

struct PushData {
    float4 base_color;
    uint texture_index;
    uint sampler_index;
};
[[vk::push_constant]] PushData pc;
[[vk::binding(0, 0)]] Texture2D bindless_textures[];
[[vk::binding(0, 3)]] SamplerState bindless_samplers[];

[shader("fragment")]
float4 fs_main() : SV_Target {
    float4 tex = bindless_textures[NonUniformResourceIndex(pc.texture_index)]
                     .Sample(bindless_samplers[NonUniformResourceIndex(pc.sampler_index)], float2(0.5, 0.5));
    return tint_color(tex * pc.base_color);
}
)");

    ShaderCompilerConfig cfg{};
    cfg.cache_dir = cache_dir.string();
    cfg.default_include_dirs = {inc_dir.string()};
    ShaderCompiler compiler(cfg);
    ASTRAL_REQUIRE(compiler.is_available());
    ASTRAL_REQUIRE(compiler.has_validator());

    ShaderCompileRequest fs_req{};
    fs_req.source_path = main_path.string();
    fs_req.entry_point = "fs_main";
    fs_req.stage = ShaderStage::Fragment;
    fs_req.validate_spirv = true;

    bool hit = true;
    auto res1 = compiler.compile(fs_req, &hit);
    ASTRAL_REQUIRE(res1.ok());
    ASTRAL_CHECK(!hit);
    ASTRAL_CHECK(res1.value().content_sha256.size() == 64U);
    ASTRAL_CHECK(res1.value().spirv.size() >= 5U && res1.value().spirv[0] == 0x07230203U);
    ASTRAL_CHECK(res1.value().reflection.push_constant_bytes >= 24U);
    ASTRAL_CHECK(res1.value().reflection.bindings.size() >= 2U);
    ASTRAL_CHECK(res1.value().dependencies.size() >= 2U);

    // Memory cache hit
    auto res2 = compiler.compile(fs_req, &hit);
    ASTRAL_REQUIRE(res2.ok());
    ASTRAL_CHECK(hit);
    ASTRAL_CHECK(res2.value().content_sha256 == res1.value().content_sha256);

    // Disk cache hit after clearing memory cache
    compiler.clear_memory_cache();
    auto res3 = compiler.compile(fs_req, &hit);
    ASTRAL_REQUIRE(res3.ok());
    ASTRAL_CHECK(hit);
    ASTRAL_CHECK(res3.value().spirv == res1.value().spirv);

    // Imported module edit invalidates both memory and disk cache
    write_file(common_path, R"(
module common_math;
public float4 tint_color(float4 c) { return c * float4(0.25, 0.75, 1.0, 1.0); }
)");
    auto res4 = compiler.compile(fs_req, &hit);
    ASTRAL_REQUIRE(res4.ok());
    ASTRAL_CHECK(!hit);
    ASTRAL_CHECK(res4.value().content_sha256 != res1.value().content_sha256);
}

ASTRAL_TEST(shader_reflection_parameter_block_struct_and_entrypoint_uniforms) {
    using namespace astral::shader;

    ShaderCompiler compiler;
    ASTRAL_REQUIRE(compiler.is_available());

    // B1 & N1: ParameterBlock<T>, resource struct, RWTexture2D/RWStructuredBuffer, entry-point
    // uniform
    ShaderCompileRequest req{};
    req.source_code = R"(
struct PBData {
    float4 tint;
    Texture2D albedo;
    SamplerState smp;
};
ParameterBlock<PBData> g_mat;

struct ResGroup {
    RWTexture2D<float4> out_img;
    RWStructuredBuffer<uint> out_buf;
};
[[vk::binding(0, 1)]] ResGroup g_rw;

[shader("compute")]
[numthreads(8, 4, 1)]
void cs_main(uint3 tid : SV_DispatchThreadID, uniform uint count) {
    if (tid.x < count) {
        float4 c = g_mat.albedo.SampleLevel(g_mat.smp, float2(0.5, 0.5), 0.0) * g_mat.tint;
        g_rw.out_img[tid.xy] = c;
        g_rw.out_buf[tid.x] = tid.x;
    }
}
)";
    req.entry_point = "cs_main";
    req.stage = ShaderStage::Compute;
    req.validate_spirv = true;

    bool hit = false;
    auto res = compiler.compile(req, &hit);
    ASTRAL_REQUIRE(res.ok());
    ASTRAL_CHECK(!hit);
    const auto& refl = res.value().reflection;
    ASTRAL_CHECK(refl.workgroup_size[0] == 8U && refl.workgroup_size[1] == 4U &&
                 refl.workgroup_size[2] == 1U);
    ASTRAL_CHECK(refl.push_constant_bytes >= 4U);
    ASTRAL_CHECK(refl.bindings.size() >= 4U);

    // Verify RW resources are distinguished from read-only resources (N1)
    const bool has_rw =
        std::any_of(refl.bindings.begin(), refl.bindings.end(),
                    [](const ShaderBindingReflection& b) { return b.kind.rfind("rw_", 0) == 0; });
    ASTRAL_CHECK(has_rw);

    // Inline shader MUST hit memory cache on second compile (regression for B6)
    auto res2 = compiler.compile(req, &hit);
    ASTRAL_REQUIRE(res2.ok());
    ASTRAL_CHECK(hit);
}

ASTRAL_TEST(shader_binary_validation_and_concurrent_batch_cache) {
    using namespace astral::shader;

    ScopedTempDir tmp("bin_batch");
    ShaderCompilerConfig cfg{};
    cfg.cache_dir = (tmp.path / "cache").string();
    ShaderCompiler compiler(cfg);
    ASTRAL_REQUIRE(compiler.is_available());

    ShaderCompileRequest vs_req{};
    vs_req.source_code = R"(
[shader("vertex")]
float4 vs_main(uint vid : SV_VertexID) : SV_Position {
    return float4(0.0, 0.0, 0.0, 1.0);
}
)";
    vs_req.entry_point = "vs_main";
    vs_req.stage = ShaderStage::Vertex;

    // Stress duplicate concurrent compile_batch sharing disk cache_dir (regression for B4/B5)
    astral::core::JobSystem jobs({.compute_workers = 2U, .async_workers = 4U, .io_workers = 1U});
    const std::vector<ShaderCompileRequest> batch(4U, vs_req);
    auto batch_res = compiler.compile_batch(batch, &jobs);
    ASTRAL_REQUIRE(batch_res.size() == 4U);
    for (const auto& r : batch_res) {
        ASTRAL_REQUIRE(r.ok());
        ASTRAL_CHECK(r.value().content_sha256 == batch_res[0].value().content_sha256);
    }

    // .ashaderbin round-trip + B7 strict validation (trailing bytes, 1-word SPIR-V, bad stage)
    const fs::path bin_path = tmp.path / "vs.ashaderbin";
    ASTRAL_REQUIRE(write_shader_binary_file(bin_path.string(), batch_res[0].value()).ok());
    auto loaded = read_shader_binary_file(bin_path.string());
    ASTRAL_REQUIRE(loaded.ok());
    ASTRAL_CHECK(loaded.value().spirv == batch_res[0].value().spirv);
    ASTRAL_CHECK(loaded.value().content_sha256 == batch_res[0].value().content_sha256);

    // Trailing garbage rejected (B7)
    std::vector<uint8_t> with_trailing = serialize_shader_binary(batch_res[0].value());
    with_trailing.push_back(0xAAU);
    ASTRAL_CHECK(!deserialize_shader_binary(with_trailing).ok());

    // Invalid stage rejected
    std::vector<uint8_t> bad_stage = serialize_shader_binary(batch_res[0].value());
    bad_stage[8] = 9U;
    ASTRAL_CHECK(!deserialize_shader_binary(bad_stage).ok());

    // 1-word SPIR-V rejected (B7)
    CompiledShader short_spv = batch_res[0].value();
    short_spv.spirv = {0x07230203U};
    ASTRAL_CHECK(!deserialize_shader_binary(serialize_shader_binary(short_spv)).ok());

    // Invalid syntax returns clean error message
    ShaderCompileRequest bad_req{};
    bad_req.source_code = "invalid slang {{{;";
    bad_req.entry_point = "vs_main";
    bad_req.stage = ShaderStage::Vertex;
    auto bad_res = compiler.compile(bad_req);
    ASTRAL_CHECK(!bad_res.ok());
    ASTRAL_CHECK(!bad_res.error().message.empty());
}

ASTRAL_TEST(shader_hot_reloader_dependency_and_error_debounce) {
    using namespace astral::shader;

    ScopedTempDir tmp("hot_reload");
    const fs::path dep_path = tmp.path / "palette.slang";
    const fs::path shader_path = tmp.path / "solid.slang";
    write_file(dep_path, "module palette;\npublic float4 get_col() { return float4(1,0,0,1); }\n");
    write_file(shader_path, R"(
import palette;
[shader("fragment")]
float4 fs_main() : SV_Target { return get_col(); }
)");

    ShaderCompilerConfig cfg{};
    cfg.default_include_dirs = {tmp.path.string()};
    ShaderCompiler compiler(cfg);
    ASTRAL_REQUIRE(compiler.is_available());

    ShaderCompileRequest req{};
    req.source_path = shader_path.string();
    req.entry_point = "fs_main";
    req.stage = ShaderStage::Fragment;

    auto initial = compiler.compile(req);
    ASTRAL_REQUIRE(initial.ok());

    ShaderHotReloader reloader;
    reloader.watch("solid_fs", req, initial.value());
    ASTRAL_CHECK(reloader.poll_modified().empty());

    // Broken edit -> fails compile once, then debounces (doesn't re-trigger until edited again)
    write_file(dep_path, "module palette;\nbroken syntax {{{");
    fs::last_write_time(dep_path, fs::last_write_time(dep_path) + std::chrono::seconds(2));
    auto failed = reloader.recompile_modified(compiler);
    ASTRAL_REQUIRE(failed.size() == 1U);
    ASTRAL_CHECK(!failed[0].second.ok());
    ASTRAL_CHECK(reloader.poll_modified().empty());

    // Fix edit -> succeeds and updates hash
    write_file(dep_path, "module palette;\npublic float4 get_col() { return float4(0,1,0,1); }\n");
    fs::last_write_time(dep_path, fs::last_write_time(dep_path) + std::chrono::seconds(4));
    auto fixed = reloader.recompile_modified(compiler);
    ASTRAL_REQUIRE(fixed.size() == 1U);
    ASTRAL_REQUIRE(fixed[0].second.ok());
    ASTRAL_CHECK(fixed[0].second.value().content_sha256 != initial.value().content_sha256);
    ASTRAL_CHECK(reloader.poll_modified().empty());
}

ASTRAL_TEST_MAIN()
