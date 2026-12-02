#include "astral/assets/apak.hpp"
#include "astral/assets/asset_cache.hpp"
#include "astral/assets/asset_meta.hpp"
#include "astral/assets/importers.hpp"
#include "astral/assets/vfs.hpp"

#include "astral_test.hpp"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct ScopedTempDir {
    fs::path path;
    explicit ScopedTempDir(const char* name)
        : path(fs::temp_directory_path() /
               (std::string("astral_assets_test_") + name + "_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
        fs::create_directories(path);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

// Synthesizes a valid minimal GLB 2.0 with PBR + KHR_materials_clearcoat + KHR_lights_punctual.
std::vector<uint8_t> build_test_glb() {
    struct Vert {
        float px, py, pz, nx, ny, nz, u, v;
    };
    const Vert verts[3] = {
        {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f},
        {0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f},
    };
    const uint16_t indices[3] = {0U, 1U, 2U};

    std::vector<uint8_t> bin(sizeof(verts) + sizeof(indices));
    std::memcpy(bin.data(), verts, sizeof(verts));
    std::memcpy(bin.data() + sizeof(verts), indices, sizeof(indices));
    while ((bin.size() % 4U) != 0U) {
        bin.push_back(0U);
    }

    const std::string json =
        R"({"asset":{"version":"2.0"},)"
        R"("extensionsUsed":["KHR_materials_clearcoat","KHR_lights_punctual"],)"
        R"("extensions":{"KHR_lights_punctual":{"lights":[{"name":"Ceiling","type":"spot","color":[1,0.9,0.8],"intensity":12.0,"spot":{"innerConeAngle":0.2,"outerConeAngle":0.6}}]}},)"
        R"("buffers":[{"byteLength":)" +
        std::to_string(bin.size()) +
        R"(}],)"
        R"("bufferViews":[)"
        R"({"buffer":0,"byteOffset":0,"byteLength":96,"byteStride":32},)"
        R"({"buffer":0,"byteOffset":96,"byteLength":6}],)"
        R"("accessors":[)"
        R"({"bufferView":0,"byteOffset":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
        R"({"bufferView":0,"byteOffset":12,"componentType":5126,"count":3,"type":"VEC3"},)"
        R"({"bufferView":0,"byteOffset":24,"componentType":5126,"count":3,"type":"VEC2"},)"
        R"({"bufferView":1,"byteOffset":0,"componentType":5123,"count":3,"type":"SCALAR"}],)"
        R"("materials":[{"name":"LacqueredWood","pbrMetallicRoughness":{"baseColorFactor":[0.8,0.5,0.2,1],"metallicFactor":0.1,"roughnessFactor":0.25},"extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":0.9,"clearcoatRoughnessFactor":0.08}}}],)"
        R"("meshes":[{"name":"TriMesh","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],)"
        R"("cameras":[{"name":"MainCam","type":"perspective","perspective":{"yfov":0.785,"znear":0.1,"zfar":100.0}}],)"
        R"("nodes":[{"name":"Root","mesh":0,"translation":[1,2,3]},{"name":"LightNode","extensions":{"KHR_lights_punctual":{"light":0}}},{"name":"CamNode","camera":0}],)"
        R"("scenes":[{"nodes":[0,1,2]}],"scene":0})";

    std::vector<uint8_t> jbytes(json.begin(), json.end());
    while ((jbytes.size() % 4U) != 0U) {
        jbytes.push_back(0x20U);
    }

    auto append_u32 = [](std::vector<uint8_t>& out, uint32_t v) {
        out.push_back(static_cast<uint8_t>(v & 0xFFU));
        out.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
        out.push_back(static_cast<uint8_t>((v >> 16U) & 0xFFU));
        out.push_back(static_cast<uint8_t>((v >> 24U) & 0xFFU));
    };

    const uint32_t total =
        12U + 8U + static_cast<uint32_t>(jbytes.size()) + 8U + static_cast<uint32_t>(bin.size());
    std::vector<uint8_t> glb;
    glb.reserve(total);
    append_u32(glb, 0x46546C67U); // "glTF"
    append_u32(glb, 2U);
    append_u32(glb, total);
    append_u32(glb, static_cast<uint32_t>(jbytes.size()));
    append_u32(glb, 0x4E4F534AU); // "JSON"
    glb.insert(glb.end(), jbytes.begin(), jbytes.end());
    append_u32(glb, static_cast<uint32_t>(bin.size()));
    append_u32(glb, 0x004E4942U); // "BIN\0"
    glb.insert(glb.end(), bin.begin(), bin.end());
    return glb;
}

// Synthesizes a valid minimal 2x2 Radiance .hdr (RGBE) image in memory.
std::vector<uint8_t> build_test_hdr() {
    const std::string hdr_header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
    std::vector<uint8_t> out(hdr_header.begin(), hdr_header.end());
    // 4 uncompressed RGBE pixels: (128, 128, 128, 130) => ~2.0 linear radiance!
    for (int i = 0; i < 4; ++i) {
        out.push_back(128U);
        out.push_back(192U);
        out.push_back(64U);
        out.push_back(130U);
    }
    return out;
}

} // namespace

ASTRAL_TEST(assets_vfs_apak_priority_traversal_and_crc_check) {
    using namespace astral::assets;
    using namespace astral::core;

    ScopedTempDir tmp("vfs_apak");
    const fs::path disk_root = tmp.path / "disk";
    fs::create_directories(disk_root / "sub");
    {
        std::ofstream ofs(disk_root / "sub" / "hello.txt", std::ios::binary);
        ofs << "from_disk";
    }

    const AssetId id_override = AssetId::from_path("sub/hello.txt");
    const fs::path pak_path = tmp.path / "patch.apak";
    const std::vector<ApakEntryInput> entries = {
        {.virtual_path = "sub/hello.txt",
         .asset_id = id_override,
         .data = {'f', 'r', 'o', 'm', '_', 'p', 'a', 'k'}},
        {.virtual_path = "only_in_pak.bin", .asset_id = {}, .data = {1U, 2U, 3U, 4U}},
    };
    ASTRAL_REQUIRE(write_apak(pak_path.string(), entries).ok());

    Vfs vfs;
    ASTRAL_REQUIRE(vfs.mount_disk("game", disk_root.string(), 0).ok());
    ASTRAL_REQUIRE(vfs.mount_apak("game", pak_path.string(), 10).ok());

    // Priority: apak (10) overrides disk (0).
    auto b1 = vfs.read_bytes("game/sub/hello.txt");
    ASTRAL_REQUIRE(b1.ok());
    ASTRAL_CHECK(std::string(b1.value().begin(), b1.value().end()) == "from_pak");

    // AssetId O(1) lookup via mounted .apak.
    auto by_id = vfs.read_by_id(id_override);
    ASTRAL_REQUIRE(by_id.ok());
    ASTRAL_CHECK(by_id.value() == b1.value());

    // Path traversal strictly rejected.
    ASTRAL_CHECK(!Vfs::normalize_virtual_path("../secret.txt").ok());
    ASTRAL_CHECK(!Vfs::normalize_virtual_path("game/sub/../../escape").ok());
    ASTRAL_CHECK(!Vfs::normalize_virtual_path("C:/Windows/win.ini").ok());

    // Corrupt a payload byte in .apak -> CRC32 must catch it!
    {
        std::fstream fs_corrupt(pak_path, std::ios::binary | std::ios::in | std::ios::out);
        fs_corrupt.seekp(16);
        const char bad = 'X';
        fs_corrupt.write(&bad, 1);
    }
    auto arch = ApakArchive::open(pak_path.string());
    ASTRAL_REQUIRE(arch.ok());
    const auto* info = arch.value().find_path("sub/hello.txt");
    ASTRAL_REQUIRE(info != nullptr);
    ASTRAL_CHECK(!arch.value().read_entry(*info).ok());
}

ASTRAL_TEST(assets_meta_and_refcounted_lru_cache_eviction) {
    using namespace astral::assets;
    using namespace astral::core;

    ScopedTempDir tmp("meta_cache");
    const fs::path dummy = tmp.path / "crate.glb";
    {
        std::ofstream ofs(dummy, std::ios::binary);
        ofs << "dummy_asset_payload";
    }
    auto m1 = ensure_asset_meta(dummy.string(), "mesh");
    ASTRAL_REQUIRE(m1.ok());
    ASTRAL_CHECK(m1.value().id.is_valid());
    auto m2 = ensure_asset_meta(dummy.string(), "mesh");
    ASTRAL_REQUIRE(m2.ok());
    ASTRAL_CHECK(m1.value().id == m2.value().id);

    // Async load, strong refcount, drop, and LRU eviction (0 leaked bytes!).
    JobSystem jobs({.compute_workers = 1U, .async_workers = 1U, .io_workers = 1U});
    AssetCache cache;
    const AssetId id_a = AssetId::from_path("mesh/a");
    const AssetId id_b = AssetId::from_path("mesh/b");

    {
        auto h_a = cache.load_async<MeshData>(
            id_a,
            []() -> Result<std::pair<std::shared_ptr<MeshData>, size_t>> {
                auto ptr = std::make_shared<MeshData>(make_box_mesh());
                return std::pair<std::shared_ptr<MeshData>, size_t>{ptr, 4096U};
            },
            &jobs);
        auto h_b = cache.insert_ready<MeshData>(
            id_b, std::make_shared<MeshData>(make_sphere_mesh()), 8192U);
        cache.wait_ready(id_a);
        ASTRAL_CHECK(h_a.state() == AssetState::Ready);
        ASTRAL_REQUIRE(h_a.get() != nullptr);
        ASTRAL_CHECK(h_a.get()->vertices.size() == 24U);
        ASTRAL_CHECK(cache.ref_count(id_a) == 1U);
        ASTRAL_CHECK(cache.stats().live_bytes == 12288U);
        // Active referenced asset cannot be unloaded or evicted.
        ASTRAL_CHECK(!cache.unload(id_a));
        ASTRAL_CHECK(cache.evict_unused(0U) == 0U);
    }

    // Both handles dropped -> refcount == 0 -> LRU evicts cleanly to 0 bytes!
    ASTRAL_CHECK(cache.ref_count(id_a) == 0U);
    ASTRAL_CHECK(cache.stats().unreferenced_count == 2U);
    const size_t evicted = cache.evict_unused(0U);
    ASTRAL_CHECK(evicted == 2U);
    ASTRAL_CHECK(cache.stats().live_bytes == 0U);
    ASTRAL_CHECK(cache.state(id_a) == AssetState::Unloaded);
}

ASTRAL_TEST(assets_gltf_glb_hdri_and_procedural_importers) {
    using namespace astral::assets;

    // 1. glTF 2.0 GLB import: mesh, auto tangents, PBR + Clearcoat, punctual spot light, camera.
    const auto glb = build_test_glb();
    auto scene_res = load_gltf_from_memory(glb, "test_scene.glb");
    ASTRAL_REQUIRE(scene_res.ok());
    const auto& sc = scene_res.value();
    ASTRAL_REQUIRE(sc.meshes.size() == 1U);
    ASTRAL_CHECK(sc.meshes[0].vertices.size() == 3U);
    ASTRAL_CHECK(sc.meshes[0].indices.size() == 3U);
    ASTRAL_CHECK(sc.meshes[0].vertices[0].tangent.w == 1.0f ||
                 sc.meshes[0].vertices[0].tangent.w == -1.0f);
    ASTRAL_REQUIRE(sc.materials.size() == 1U);
    ASTRAL_CHECK(sc.materials[0].name == "LacqueredWood");
    ASTRAL_CHECK(sc.materials[0].clearcoat_factor > 0.85f);
    ASTRAL_CHECK(sc.materials[0].clearcoat_roughness < 0.1f);
    ASTRAL_REQUIRE(sc.lights.size() == 1U);
    ASTRAL_CHECK(sc.lights[0].type == SceneLightType::Spot);
    ASTRAL_CHECK(sc.lights[0].intensity > 11.0f);
    ASTRAL_REQUIRE(sc.cameras.size() == 1U);
    ASTRAL_CHECK(sc.nodes.size() == 3U);
    ASTRAL_CHECK(sc.nodes[0].local_transform.position.x == 1.0f);

    // 2. Radiance .hdr (RGBE) linear HDRI float decode.
    const auto hdr = build_test_hdr();
    auto hdr_res = load_image_from_memory(hdr, "studio.hdr", true, false);
    ASTRAL_REQUIRE(hdr_res.ok());
    ASTRAL_CHECK(hdr_res.value().width == 2U && hdr_res.value().height == 2U);
    ASTRAL_CHECK(hdr_res.value().format == TexturePixelFormat::RGBA32Sfloat);
    ASTRAL_CHECK(hdr_res.value().valid());
    float px0[4]{};
    std::memcpy(px0, hdr_res.value().bytes.data(), sizeof(px0));
    ASTRAL_CHECK(px0[0] > 1.5f && px0[1] > px0[0] && px0[2] < px0[0]);

    // 3. Procedural primitives (box, sphere, plane, cylinder) have valid bounds & indices.
    const auto box = make_box_mesh({1.0f, 2.0f, 3.0f});
    ASTRAL_CHECK(box.vertices.size() == 24U && box.indices.size() == 36U);
    ASTRAL_CHECK(box.bounds.max.z == 3.0f && box.bounds.min.z == -3.0f);
    const auto sphere = make_sphere_mesh(0.5f, 16U, 8U);
    ASTRAL_CHECK(!sphere.vertices.empty() && !sphere.indices.empty());
    const auto plane = make_plane_mesh(2.0f, 2.0f);
    ASTRAL_CHECK(plane.vertices.size() == 4U && plane.indices.size() == 6U);
    const auto cyl = make_cylinder_mesh(0.5f, 1.0f, 12U);
    ASTRAL_CHECK(!cyl.vertices.empty() && !cyl.indices.empty());
}

ASTRAL_TEST(assets_cache_lifetime_and_loading_eviction_regressions) {
    using namespace astral::assets;
    using namespace astral::core;

    // 1. AssetHandle outliving AssetCache must not UAF on get()/error_message()/dtor.
    AssetHandle<MeshData> surviving;
    {
        AssetCache cache;
        surviving = cache.insert_ready<MeshData>(
            AssetId::from_path("mesh/outlive"), std::make_shared<MeshData>(make_box_mesh()), 2048U);
        ASTRAL_REQUIRE(surviving.get() != nullptr);
    }
    ASTRAL_CHECK(surviving.state() == AssetState::Ready);
    ASTRAL_REQUIRE(surviving.get() != nullptr);
    ASTRAL_CHECK(surviving.get()->vertices.size() == 24U);
    surviving.reset();

    // 2. Destroying AssetCache while an Io load is in flight must not UAF or deadlock.
    JobSystem jobs({.compute_workers = 1U, .async_workers = 1U, .io_workers = 1U});
    std::promise<void> started_p;
    std::promise<void> unblock_p;
    auto started_f = started_p.get_future();
    auto unblock_f = unblock_p.get_future().share();
    {
        AssetCache cache;
        auto h = cache.load_async<MeshData>(
            AssetId::from_path("mesh/slow"),
            [&started_p, unblock_f]() -> Result<std::pair<std::shared_ptr<MeshData>, size_t>> {
                started_p.set_value();
                unblock_f.wait();
                return std::pair<std::shared_ptr<MeshData>, size_t>{
                    std::make_shared<MeshData>(make_box_mesh()), 1024U};
            },
            &jobs);
        started_f.wait();
        ASTRAL_CHECK(h.valid());
    }
    unblock_p.set_value();

    // 3. Handle dropped while Loading must become evictable once async load finishes.
    std::promise<void> s2_p;
    std::promise<void> u2_p;
    auto s2_f = s2_p.get_future();
    auto u2_f = u2_p.get_future().share();
    AssetCache cache2;
    const AssetId id_drop = AssetId::from_path("mesh/drop_while_loading");
    {
        auto h = cache2.load_async<MeshData>(
            id_drop,
            [&s2_p, u2_f]() -> Result<std::pair<std::shared_ptr<MeshData>, size_t>> {
                s2_p.set_value();
                u2_f.wait();
                return std::pair<std::shared_ptr<MeshData>, size_t>{
                    std::make_shared<MeshData>(make_box_mesh()), 512U};
            },
            &jobs);
        s2_f.wait();
    }
    ASTRAL_CHECK(cache2.evict_unused(0U) == 0U);
    u2_p.set_value();
    cache2.wait_ready(id_drop);
    ASTRAL_CHECK(cache2.stats().unreferenced_count == 1U);
    ASTRAL_CHECK(cache2.evict_unused(0U) == 1U);
    ASTRAL_CHECK(cache2.stats().live_bytes == 0U);
}

ASTRAL_TEST(assets_security_meta_apak_and_gltf_matrix_regressions) {
    using namespace astral::assets;
    using namespace astral::core;

    ScopedTempDir tmp("regressions");

    // 1. ensure_asset_meta rejects missing source file & preserves high-bit uint64 source_hash.
    ASTRAL_CHECK(!ensure_asset_meta((tmp.path / "missing.glb").string(), "mesh").ok());
    const fs::path meta_f = tmp.path / "highbit.ameta";
    AssetMeta orig{};
    orig.id = AssetId::from_path("textures/highbit.png");
    orig.asset_type = "texture";
    orig.source_path = "textures/highbit.png";
    orig.source_hash = 0xFEDCBA9876543210ULL;
    ASTRAL_REQUIRE(write_asset_meta(meta_f.string(), orig).ok());
    auto rd = read_asset_meta(meta_f.string());
    ASTRAL_REQUIRE(rd.ok());
    ASTRAL_CHECK(rd.value().source_hash == orig.source_hash);

    // 2. Corrupt .apak claiming huge entry count in tiny TOC must be rejected without huge alloc.
    const fs::path bad_pak = tmp.path / "bad_count.apak";
    {
        std::ofstream ofs(bad_pak, std::ios::binary);
        const uint32_t hdr[5] = {kApakMagic, kApakVersion, 16U, 0U, 500000U};
        ofs.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
    }
    ASTRAL_CHECK(!ApakArchive::open(bad_pak.string()).ok());

    // 3. glTF with node matrix (column-major T=(4,5,6), S=(2,3,4)) decomposes cleanly.
    const std::string mat_gltf =
        R"({"asset":{"version":"2.0"},)"
        R"("nodes":[{"name":"MatNode","matrix":[2,0,0,0, 0,3,0,0, 0,0,4,0, 4,5,6,1]}],)"
        R"("scenes":[{"nodes":[0]}],"scene":0})";
    const auto gltf_path = tmp.path / "mat.gltf";
    {
        std::ofstream ofs(gltf_path, std::ios::binary);
        ofs << mat_gltf;
    }
    auto mat_res = load_gltf_from_file(gltf_path.string());
    ASTRAL_REQUIRE(mat_res.ok());
    ASTRAL_REQUIRE(mat_res.value().nodes.size() == 1U);
    const auto& tr = mat_res.value().nodes[0].local_transform;
    ASTRAL_CHECK(std::abs(tr.position.x - 4.0f) < 1e-4f && std::abs(tr.position.y - 5.0f) < 1e-4f &&
                 std::abs(tr.position.z - 6.0f) < 1e-4f);
    ASTRAL_CHECK(std::abs(tr.scale.x - 2.0f) < 1e-4f && std::abs(tr.scale.y - 3.0f) < 1e-4f &&
                 std::abs(tr.scale.z - 4.0f) < 1e-4f);

    // 4. glTF external URI traversal ('../secret.bin') must be rejected!
    const fs::path sub_dir = tmp.path / "sub";
    fs::create_directories(sub_dir);
    {
        std::ofstream ofs(tmp.path / "secret.bin", std::ios::binary);
        ofs << "1234";
        std::ofstream gfs(sub_dir / "escape.gltf", std::ios::binary);
        gfs << R"({"asset":{"version":"2.0"},"buffers":[{"uri":"../secret.bin","byteLength":4}]})";
    }
    ASTRAL_CHECK(!load_gltf_from_file((sub_dir / "escape.gltf").string()).ok());
}

ASTRAL_TEST_MAIN()
