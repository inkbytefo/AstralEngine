#include "astral/app/app.hpp"
#include "astral/app/asset_render_bridge.hpp"
#include "astral/core/reflect.hpp"
#include "astral/world/components.hpp"

#include "astral_test.hpp"

#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>

struct TestActor {
    float speed = 10.0f;
    int32_t jumps = 0;
};

ASTRAL_REFLECT_STRUCT(TestActor, "TestActor", ASTRAL_FIELD(TestActor, speed),
                      ASTRAL_FIELD(TestActor, jumps));

namespace {

class TestGame final : public astral::app::IGame {
public:
    astral::world::Entity player{};
    uint32_t fixed_ticks = 0U;
    uint32_t update_ticks = 0U;
    bool init_called = false;
    bool shutdown_called = false;
    bool throw_on_init = false;

    void on_init(astral::app::EngineServices& s) override {
        init_called = true;
        if (throw_on_init) {
            throw std::runtime_error("simulated init failure");
        }
        s.types().register_reflected<TestActor>();
        s.input_map().bind("move_right",
                           astral::platform::InputBinding::key(astral::platform::KeyCode::D));
        s.input_map().bind("jump",
                           astral::platform::InputBinding::key(astral::platform::KeyCode::Space));

        player = s.world().spawn();
        s.world().add<astral::world::Name>(player, astral::world::Name{"player"});
        s.world().add<astral::world::LocalTransform>(player);
        s.world().add<astral::world::WorldTransform>(player);
        s.world().add<TestActor>(player, TestActor{10.0f, 0});
    }

    void on_fixed_update(astral::app::EngineServices& s, double fixed_dt) override {
        ++fixed_ticks;
        auto* lt = s.world().get_mut<astral::world::LocalTransform>(player);
        auto* actor = s.world().get_mut<TestActor>(player);
        if (!lt || !actor) {
            return;
        }
        const float move = s.input().action_value("move_right", s.input_map());
        lt->value.position.x += move * actor->speed * static_cast<float>(fixed_dt);
        if (s.input().consume_buffered_action("jump", s.elapsed_seconds())) {
            ++actor->jumps;
        }
    }

    void on_update(astral::app::EngineServices&, double) override { ++update_ticks; }

    void on_shutdown(astral::app::EngineServices&) override { shutdown_called = true; }
};

} // namespace

ASTRAL_TEST(app_cli_arg_parsing_and_config_validation) {
    using namespace astral::app;

    AppConfig cfg;
    const char* argv[] = {
        "sandbox",         "--headless",  "--mcp-port=47888", "--max-frames",   "30",
        "--fixed-dt=0.01", "--width=800", "--height=600",     "--agent-script", "demo.jsonl"};
    ASTRAL_REQUIRE(parse_cli_args(10, argv, cfg).ok());
    ASTRAL_CHECK(cfg.headless);
    ASTRAL_CHECK(cfg.enable_mcp_tcp);
    ASTRAL_CHECK(cfg.mcp_port == 47888U);
    ASTRAL_CHECK(cfg.max_frames == 30U);
    ASTRAL_CHECK_NEAR(cfg.fixed_dt, 0.01, 1.0e-9);
    ASTRAL_CHECK(cfg.width == 800U && cfg.height == 600U);
    ASTRAL_CHECK(cfg.agent_script_path == "demo.jsonl");

    AppConfig bad;
    const char* bad_port[] = {"sandbox", "--mcp-port=70000"};
    ASTRAL_CHECK(!parse_cli_args(2, bad_port, bad).ok());
    const char* ws_dt[] = {"sandbox", "--fixed-dt= 0.05"};
    ASTRAL_CHECK(!parse_cli_args(2, ws_dt, bad).ok());
    const char* unknown[] = {"sandbox", "--bogus-flag"};
    ASTRAL_CHECK(!parse_cli_args(2, unknown, bad).ok());

    // Invalid AppConfig fields rejected in initialize().
    AppConfig invalid_cfg;
    invalid_cfg.headless = true;
    invalid_cfg.max_frame_dt = -1.0;
    TestGame g;
    App bad_app(invalid_cfg);
    ASTRAL_CHECK(!bad_app.initialize(g).ok());

    // Combining --mcp-stdio and --agent-script is rejected.
    AppConfig conflict_cfg;
    conflict_cfg.headless = true;
    conflict_cfg.enable_mcp_stdio = true;
    conflict_cfg.agent_script_path = "smoke.jsonl";
    App conflict_app(conflict_cfg);
    ASTRAL_CHECK(!conflict_app.initialize(g).ok());
}

ASTRAL_TEST(app_on_init_exception_does_not_uaf_or_call_shutdown) {
    using namespace astral::app;

    AppConfig cfg;
    cfg.headless = true;
    App app(cfg);
    bool caught = false;
    bool shutdown_invoked = false;
    {
        TestGame game;
        game.throw_on_init = true;
        try {
            (void)app.initialize(game);
        } catch (const std::runtime_error&) {
            caught = true;
        }
        shutdown_invoked = game.shutdown_called;
    }
    // `game` is now destroyed; `app` destructor/shutdown must NOT touch it!
    ASTRAL_CHECK(caught);
    ASTRAL_CHECK(!shutdown_invoked);
    ASTRAL_CHECK(!app.is_initialized());
    app.shutdown();
}

#if ASTRAL_ENABLE_AGENT_CONTROL
ASTRAL_TEST(app_headless_deterministic_step_override_and_action_release) {
    using namespace astral::app;

    const std::string script_path = "test_app_smoke_script.jsonl";
    {
        std::ofstream ofs(script_path, std::ios::binary | std::ios::trunc);
        ofs << R"({"jsonrpc":"2.0","id":1,"method":"engine.ping"})" << "\n";
        ofs << R"({"jsonrpc":"2.0","id":2,"method":"input.inject_action","params":{"action":"move_right","pressed":true}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":3,"method":"input.inject_key","params":{"key":"Space","pressed":true}})"
            << "\n";
        // Config uses default fixed_dt = 1/120, but engine.step overrides fixed_dt = 0.1!
        ofs << R"({"jsonrpc":"2.0","id":4,"method":"engine.step","params":{"frames":10,"fixed_dt":0.1}})"
            << "\n";
        // Release action with omitted 'value' must actually release (value defaults to 0.0).
        ofs << R"({"jsonrpc":"2.0","id":5,"method":"input.inject_action","params":{"action":"move_right","pressed":false}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":6,"method":"engine.step","params":{"frames":5,"fixed_dt":0.1}})"
            << "\n";
        ofs << R"({"jsonrpc":"2.0","id":7,"method":"input.clear"})" << "\n";
        ofs << R"({"jsonrpc":"2.0","id":8,"method":"engine.quit"})" << "\n";
    }

    AppConfig cfg;
    cfg.headless = true;
    // Deliberately keep default fixed_dt = 1/120 to verify engine.step fixed_dt=0.1 override!
    cfg.agent_script_path = script_path;

    TestGame game;
    App app(cfg);
    const int rc = app.run(game);
    std::remove(script_path.c_str());

    ASTRAL_CHECK(rc == 0);
    ASTRAL_CHECK(game.init_called && game.shutdown_called);
    ASTRAL_CHECK(game.fixed_ticks == 15U);
    ASTRAL_CHECK(app.frame_index() == 15U);
    ASTRAL_REQUIRE(app.last_script_responses().size() == 8U);

    // Moved 10 * 0.1s * 10.0 = 10.0 during first 10 frames, then 0.0 during next 5 frames!
    const auto* wt = app.services().world().get<astral::world::WorldTransform>(game.player);
    ASTRAL_REQUIRE(wt != nullptr);
    const auto world_pos = wt->matrix.transform_point(astral::math::Vec3::zero());
    ASTRAL_CHECK_NEAR(world_pos.x, 10.0f, 1.0e-3f);
    ASTRAL_CHECK(app.services().world().get<TestActor>(game.player)->jumps == 1);
}
#endif

ASTRAL_TEST(app_manual_frame_stepping_and_max_frames) {
    using namespace astral::app;

    AppConfig cfg;
    cfg.headless = true;
    cfg.fixed_dt = 1.0 / 60.0;
    cfg.max_frames = 5U;
#if ASTRAL_ENABLE_AGENT_CONTROL
    cfg.enable_mcp_tcp = true;
    cfg.mcp_port = 0U;
#endif

    TestGame game;
    App app(cfg);
    ASTRAL_REQUIRE(app.initialize(game).ok());
#if ASTRAL_ENABLE_AGENT_CONTROL
    ASTRAL_CHECK(app.bound_mcp_port() != 0U);
#endif

    uint32_t frames = 0U;
    while (app.run_frame(cfg.fixed_dt)) {
        ++frames;
    }
    ++frames;
    ASTRAL_CHECK(frames == 5U);
    ASTRAL_CHECK(app.frame_index() == 5U);
    ASTRAL_CHECK(game.fixed_ticks == 5U);
    app.shutdown();
    ASTRAL_CHECK(!app.is_initialized());
    ASTRAL_CHECK(game.shutdown_called);
}

ASTRAL_TEST(app_asset_render_bridge_validation_rollback_submesh_and_linear_slots) {
    using namespace astral;
    using namespace astral::app;

    rhi::DeviceDesc ddesc{};
    ddesc.backend = rhi::BackendType::Null;
    auto dev_res = rhi::create_device(ddesc);
    ASTRAL_REQUIRE(dev_res.ok());
    rhi::IDevice& dev = *dev_res.value();

    render::RenderScene scene(dev);

    // 1. Out-of-bounds vertex index must be rejected before GPU allocation.
    assets::MeshData bad_mesh{};
    bad_mesh.vertices.resize(3U);
    bad_mesh.indices = {0U, 1U, 3U};
    ASTRAL_CHECK(!upload_mesh_to_scene(scene, bad_mesh).ok());

    // 2. Parent cycle must be rejected iteratively (leaving scene untouched).
    assets::SceneAssetData cyclic{};
    cyclic.nodes.resize(2U);
    cyclic.nodes[0].parent_index = 1;
    cyclic.nodes[1].parent_index = 0;
    ASTRAL_CHECK(!upload_scene_asset(scene, cyclic).ok());

    // 3. Multi-submesh + shared texture across color (sRGB) & normal (linear) slots + lights.
    assets::SceneAssetData valid{};
    assets::TextureData tex{};
    tex.name = "shared_tex";
    tex.width = 2U;
    tex.height = 2U;
    tex.format = assets::TexturePixelFormat::RGBA8Srgb;
    tex.bytes.assign(16U, 128U);
    valid.textures.push_back(tex);

    assets::MaterialData m_red{};
    m_red.name = "Red";
    m_red.base_color_texture = 0;
    m_red.normal_texture = 0;
    assets::MaterialData m_blue{};
    m_blue.name = "Blue";
    m_blue.alpha_mode = assets::AlphaMode::Blend;
    valid.materials = {m_red, m_blue};

    assets::MeshData multi{};
    multi.name = "MultiPrim";
    multi.vertices.resize(4U);
    multi.indices = {0U, 1U, 2U, 0U, 2U, 3U};
    multi.submeshes = {
        {.first_index = 0U, .index_count = 3U, .material_index = 0},
        {.first_index = 3U, .index_count = 3U, .material_index = 1},
    };
    valid.meshes.push_back(multi);
    valid.lights.push_back(assets::SceneLightData{.name = "Lamp", .intensity = 5.0f});
    valid.nodes.push_back(assets::SceneNodeData{.name = "Root", .mesh_index = 0, .light_index = 0});

    auto up = upload_scene_asset(scene, valid);
    ASTRAL_REQUIRE(up.ok());
    // Shared image uploaded as BOTH sRGB (color slot) and linear RGBA8Unorm (normal slot).
    ASTRAL_CHECK(up.value().textures.size() == 2U);
    const auto* mat0 = scene.get_material(up.value().materials[0]);
    ASTRAL_REQUIRE(mat0 != nullptr);
    const auto* col_tp = scene.get_texture(mat0->base_color_tex);
    const auto* nrm_tp = scene.get_texture(mat0->normal_tex);
    ASTRAL_REQUIRE(col_tp != nullptr && nrm_tp != nullptr);
    ASTRAL_CHECK(col_tp->format == rhi::Format::RGBA8Srgb);
    ASTRAL_CHECK(nrm_tp->format == rhi::Format::RGBA8Unorm);
    // 2 submeshes => 2 GPU meshes (each compacted to only its 3 referenced vertices) + 1 unbounded
    // punctual light (range == 0.0f preserved).
    ASTRAL_CHECK(up.value().meshes.size() == 2U);
    ASTRAL_CHECK(up.value().objects.size() == 2U);
    ASTRAL_CHECK(up.value().lights.size() == 1U);
    const auto* m0 = scene.get_mesh(up.value().meshes[0]);
    const auto* m1 = scene.get_mesh(up.value().meshes[1]);
    ASTRAL_REQUIRE(m0 != nullptr && m1 != nullptr);
    ASTRAL_CHECK(m0->vertex_count == 3U && m0->index_count == 3U);
    ASTRAL_CHECK(m1->vertex_count == 3U && m1->index_count == 3U);
    const auto* l0 = scene.get_light(up.value().lights[0]);
    ASTRAL_REQUIRE(l0 != nullptr);
    ASTRAL_CHECK(l0->range == 0.0f);
    const auto* obj0 = scene.get_object(up.value().objects[0]);
    const auto* obj1 = scene.get_object(up.value().objects[1]);
    ASTRAL_REQUIRE(obj0 != nullptr && obj1 != nullptr);
    ASTRAL_CHECK(obj0->material == up.value().materials[0]);
    ASTRAL_CHECK(obj1->material == up.value().materials[1]);

    // 4. Single submesh with non-zero first_index / partial index_count honors its slice,
    //    and a full-range submesh still compacts away unused vertices.
    assets::SceneAssetData single_slice{};
    assets::MeshData sliced{};
    sliced.name = "SlicedSingle";
    sliced.vertices.resize(6U);
    sliced.indices = {0U, 1U, 2U, 3U, 4U, 5U};
    sliced.submeshes = {{.first_index = 3U, .index_count = 3U, .material_index = -1}};
    assets::MeshData sparse_full{};
    sparse_full.name = "SparseFullRange";
    sparse_full.vertices.resize(10U);
    sparse_full.indices = {0U, 2U, 3U};
    sparse_full.submeshes = {{.first_index = 0U, .index_count = 3U, .material_index = -1}};
    single_slice.meshes = {sliced, sparse_full};
    single_slice.nodes = {
        assets::SceneNodeData{.name = "SlicedNode", .mesh_index = 0},
        assets::SceneNodeData{.name = "SparseNode", .mesh_index = 1},
    };
    auto up_slice = upload_scene_asset(scene, single_slice);
    ASTRAL_REQUIRE(up_slice.ok());
    ASTRAL_REQUIRE(up_slice.value().meshes.size() == 2U);
    const auto* sm = scene.get_mesh(up_slice.value().meshes[0]);
    const auto* sp = scene.get_mesh(up_slice.value().meshes[1]);
    ASTRAL_REQUIRE(sm != nullptr && sp != nullptr);
    ASTRAL_CHECK(sm->vertex_count == 3U && sm->index_count == 3U);
    ASTRAL_CHECK(sp->vertex_count == 3U && sp->index_count == 3U);
}

namespace {

class FailNthTextureDevice final : public astral::rhi::IDevice {
public:
    explicit FailNthTextureDevice(astral::rhi::IDevice& inner, uint32_t fail_on_call)
        : inner_(inner), fail_on_(fail_on_call) {}

    [[nodiscard]] uint32_t live_textures() const noexcept { return live_textures_; }

    astral::rhi::BackendType backend() const noexcept override { return inner_.backend(); }
    const astral::rhi::DeviceCapabilities& capabilities() const noexcept override {
        return inner_.capabilities();
    }
    astral::rhi::VramBudget vram_budget() const noexcept override { return inner_.vram_budget(); }
    uint32_t validation_error_count() const noexcept override {
        return inner_.validation_error_count();
    }
    uint32_t validation_warning_count() const noexcept override {
        return inner_.validation_warning_count();
    }
    astral::core::Result<astral::rhi::BufferHandle>
    create_buffer(const astral::rhi::BufferDesc& d) override {
        return inner_.create_buffer(d);
    }
    void destroy_buffer(astral::rhi::BufferHandle h) override { inner_.destroy_buffer(h); }
    uint64_t buffer_device_address(astral::rhi::BufferHandle h) const noexcept override {
        return inner_.buffer_device_address(h);
    }
    void* buffer_mapped_ptr(astral::rhi::BufferHandle h) const noexcept override {
        return inner_.buffer_mapped_ptr(h);
    }
    uint32_t buffer_bindless_index(astral::rhi::BufferHandle h) const noexcept override {
        return inner_.buffer_bindless_index(h);
    }
    astral::core::Result<astral::rhi::TextureHandle>
    create_texture(const astral::rhi::TextureDesc& d) override {
        if (++tex_calls_ == fail_on_) {
            return astral::core::Error::make(astral::core::ErrorCode::OutOfMemory,
                                             "Injected bindless/texture exhaustion");
        }
        auto r = inner_.create_texture(d);
        if (r) {
            ++live_textures_;
        }
        return r;
    }
    void destroy_texture(astral::rhi::TextureHandle h) override {
        if (live_textures_ > 0U) {
            --live_textures_;
        }
        inner_.destroy_texture(h);
    }
    uint32_t texture_bindless_index(astral::rhi::TextureHandle h) const noexcept override {
        return inner_.texture_bindless_index(h);
    }
    uint32_t texture_storage_index(astral::rhi::TextureHandle h) const noexcept override {
        return inner_.texture_storage_index(h);
    }
    std::optional<astral::rhi::TextureDesc>
    texture_desc(astral::rhi::TextureHandle h) const noexcept override {
        return inner_.texture_desc(h);
    }
    astral::core::Result<astral::rhi::SamplerHandle>
    create_sampler(const astral::rhi::SamplerDesc& d) override {
        return inner_.create_sampler(d);
    }
    void destroy_sampler(astral::rhi::SamplerHandle h) override { inner_.destroy_sampler(h); }
    uint32_t sampler_bindless_index(astral::rhi::SamplerHandle h) const noexcept override {
        return inner_.sampler_bindless_index(h);
    }
    astral::core::Result<astral::rhi::PipelineHandle>
    create_graphics_pipeline(const astral::rhi::GraphicsPipelineDesc& d) override {
        return inner_.create_graphics_pipeline(d);
    }
    astral::core::Result<astral::rhi::PipelineHandle>
    create_compute_pipeline(const astral::rhi::ComputePipelineDesc& d) override {
        return inner_.create_compute_pipeline(d);
    }
    void destroy_pipeline(astral::rhi::PipelineHandle h) override { inner_.destroy_pipeline(h); }
    astral::core::Result<astral::rhi::QueryPoolHandle> create_query_pool(uint32_t c) override {
        return inner_.create_query_pool(c);
    }
    void destroy_query_pool(astral::rhi::QueryPoolHandle h) override {
        inner_.destroy_query_pool(h);
    }
    astral::core::Result<void> resolve_query_pool_ns(astral::rhi::QueryPoolHandle h, uint32_t f,
                                                     uint32_t c, std::span<uint64_t> out) override {
        return inner_.resolve_query_pool_ns(h, f, c, out);
    }
    astral::core::Result<astral::rhi::SwapchainHandle>
    create_swapchain(uint32_t w, uint32_t h, bool v,
                     const astral::rhi::SurfaceFactoryFn& f) override {
        return inner_.create_swapchain(w, h, v, f);
    }
    astral::core::Result<void> resize_swapchain(astral::rhi::SwapchainHandle h, uint32_t w,
                                                uint32_t ht) override {
        return inner_.resize_swapchain(h, w, ht);
    }
    void destroy_swapchain(astral::rhi::SwapchainHandle h) override { inner_.destroy_swapchain(h); }
    astral::core::Result<astral::rhi::TextureHandle>
    acquire_next_image(astral::rhi::SwapchainHandle h, uint32_t& idx) override {
        return inner_.acquire_next_image(h, idx);
    }
    astral::core::Result<void> present(astral::rhi::SwapchainHandle h, uint32_t idx) override {
        return inner_.present(h, idx);
    }
    astral::core::Result<astral::rhi::SyncToken>
    upload_buffer_async(astral::rhi::BufferHandle dst, uint64_t off,
                        std::span<const uint8_t> d) override {
        return inner_.upload_buffer_async(dst, off, d);
    }
    astral::core::Result<astral::rhi::SyncToken>
    upload_texture_async(astral::rhi::TextureHandle dst, std::span<const uint8_t> px,
                         const astral::rhi::BufferTextureCopy& reg,
                         astral::rhi::BarrierLayout lay) override {
        return inner_.upload_texture_async(dst, px, reg, lay);
    }
    bool is_token_complete(astral::rhi::SyncToken t) const noexcept override {
        return inner_.is_token_complete(t);
    }
    void wait_token(astral::rhi::SyncToken t) override { inner_.wait_token(t); }
    astral::core::Result<uint32_t> begin_frame() override { return inner_.begin_frame(); }
    astral::core::Result<astral::rhi::ICommandList*>
    begin_command_list(astral::rhi::QueueType q) override {
        return inner_.begin_command_list(q);
    }
    astral::core::Result<uint64_t> submit(astral::rhi::ICommandList& cmd, bool w) override {
        return inner_.submit(cmd, w);
    }
    void end_frame() override { inner_.end_frame(); }
    void wait_idle() override { inner_.wait_idle(); }
    astral::core::Result<void> flush_pipeline_cache(std::string_view p) override {
        return inner_.flush_pipeline_cache(p);
    }

private:
    astral::rhi::IDevice& inner_;
    uint32_t fail_on_ = 0U;
    uint32_t tex_calls_ = 0U;
    uint32_t live_textures_ = 0U;
};

} // namespace

ASTRAL_TEST(asset_bridge_rolls_back_first_texture_when_second_upload_fails) {
    using namespace astral;
    using namespace astral::app;
    rhi::DeviceDesc ddesc{};
    ddesc.backend = rhi::BackendType::Null;
    ddesc.headless = true;
    auto base = rhi::create_device(ddesc);
    ASTRAL_REQUIRE(base.ok());
    // Fail the 2nd create_texture() call (the linear copy of a shared color+normal image).
    FailNthTextureDevice dev(*base.value(), 2U);
    render::RenderScene scene(dev);

    assets::SceneAssetData asset{};
    assets::TextureData tex{};
    tex.name = "Shared";
    tex.width = 2U;
    tex.height = 2U;
    tex.format = assets::TexturePixelFormat::RGBA8Srgb;
    tex.bytes.assign(16U, 200U);
    asset.textures.push_back(tex);
    assets::MaterialData mat{};
    mat.name = "DualUse";
    mat.base_color_texture = 0;
    mat.normal_texture = 0;
    asset.materials.push_back(mat);

    const auto res = upload_scene_asset(scene, asset);
    ASTRAL_CHECK(!res.ok());
    // First sRGB texture was acquired and then cleanly rolled back on 2nd upload failure!
    ASTRAL_CHECK(dev.live_textures() == 0U);
    ASTRAL_CHECK(scene.materials().size() == 0U);
    ASTRAL_CHECK(scene.objects().size() == 0U);
}

ASTRAL_TEST_MAIN()
