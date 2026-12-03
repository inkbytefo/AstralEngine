#include "astral/core/allocator.hpp"
#include "astral/core/math.hpp"
#include "astral/render/image_io.hpp"
#include "astral/render/pbr_renderer.hpp"
#include "astral/render/render_graph.hpp"
#include "astral/render/render_scene.hpp"
#include "astral/rhi/device.hpp"
#include "astral/shader/compiler.hpp"

#include "astral_test.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct ScopedTempDir {
    fs::path path;
    explicit ScopedTempDir(const char* name)
        : path(fs::temp_directory_path() /
               (std::string("astral_pbr_gpu_") + name + "_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
        fs::create_directories(path);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::pair<std::vector<astral::render::RenderVertex>, std::vector<uint32_t>>
make_sphere(float r, uint32_t segs, uint32_t rings) {
    using namespace astral;
    std::vector<render::RenderVertex> verts;
    std::vector<uint32_t> idx;
    for (uint32_t y = 0U; y <= rings; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(rings);
        const float phi = v * math::kPi;
        for (uint32_t x = 0U; x <= segs; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(segs);
            const float th = u * 2.0f * math::kPi;
            const math::Vec3 n{std::sin(phi) * std::cos(th), std::cos(phi),
                               std::sin(phi) * std::sin(th)};
            verts.push_back({{n.x * r, n.y * r, n.z * r},
                             {n.x, n.y, n.z},
                             {-std::sin(th), 0.0f, std::cos(th), 1.0f},
                             {u, v}});
        }
    }
    const uint32_t stride = segs + 1U;
    for (uint32_t y = 0U; y < rings; ++y) {
        for (uint32_t x = 0U; x < segs; ++x) {
            const uint32_t a = y * stride + x;
            const uint32_t b = (y + 1U) * stride + x;
            const uint32_t c = (y + 1U) * stride + (x + 1U);
            const uint32_t d = y * stride + (x + 1U);
            idx.insert(idx.end(), {a, c, b, a, d, c});
        }
    }
    return {std::move(verts), std::move(idx)};
}

std::pair<std::vector<astral::render::RenderVertex>, std::vector<uint32_t>> make_plane(float w,
                                                                                       float d) {
    using astral::render::RenderVertex;
    const float hx = w * 0.5f;
    const float hz = d * 0.5f;
    std::vector<RenderVertex> v = {
        {{-hx, 0.0f, hz}, {0, 1, 0}, {1, 0, 0, 1}, {0, 1}},
        {{hx, 0.0f, hz}, {0, 1, 0}, {1, 0, 0, 1}, {1, 1}},
        {{hx, 0.0f, -hz}, {0, 1, 0}, {1, 0, 0, 1}, {1, 0}},
        {{-hx, 0.0f, -hz}, {0, 1, 0}, {1, 0, 0, 1}, {0, 0}},
    };
    return {std::move(v), {0U, 1U, 2U, 0U, 2U, 3U}};
}

} // namespace

ASTRAL_TEST(render_pbr_pipeline_ibl_shadows_gtao_bloom_tonemappers_gpu_validation) {
    using namespace astral;
    using namespace astral::render;

    ScopedTempDir tmp("pbr_full");

    rhi::DeviceDesc ddesc{};
    ddesc.backend = rhi::BackendType::Vulkan;
    ddesc.enable_validation = true;
    ddesc.headless = true;
    ddesc.app_name = "AstralPbrRendererGpuTest";
    auto dev_res = rhi::create_device(ddesc);
    ASTRAL_REQUIRE(dev_res.ok());
    rhi::IDevice& dev = *dev_res.value();

    shader::ShaderCompilerConfig sc_cfg{};
    sc_cfg.cache_dir = (tmp.path / "shader_cache").string();
    shader::ShaderCompiler compiler(sc_cfg);
    ASTRAL_REQUIRE(compiler.is_available());

    PbrRenderer renderer(dev, compiler);
    auto init_r = renderer.init();
    ASTRAL_REQUIRE(init_r.ok());

    RenderScene scene(dev);
    const auto [sv, si] = make_sphere(0.65f, 24U, 16U);
    const auto [pv, pi] = make_plane(8.0f, 8.0f);
    auto sphere_m = scene.create_mesh({sv, si, {}, "ChromeSphere"});
    auto plane_m = scene.create_mesh({pv, pi, {}, "MatteFloor"});
    ASTRAL_REQUIRE(sphere_m.ok() && plane_m.ok());

    MaterialDesc chrome{};
    chrome.base_color_factor = {0.95f, 0.95f, 0.97f, 1.0f};
    chrome.metallic_factor = 1.0f;
    chrome.roughness_factor = 0.06f;
    chrome.debug_name = "Chrome";
    const auto chrome_mat = scene.create_material(chrome);

    MaterialDesc lacquer{};
    lacquer.base_color_factor = {0.75f, 0.12f, 0.08f, 1.0f};
    lacquer.metallic_factor = 0.0f;
    lacquer.roughness_factor = 0.35f;
    lacquer.clearcoat_factor = 1.0f;
    lacquer.clearcoat_roughness = 0.05f;
    lacquer.debug_name = "RedLacquer";
    const auto lacquer_mat = scene.create_material(lacquer);

    MaterialDesc floor_desc{};
    floor_desc.base_color_factor = {0.75f, 0.75f, 0.75f, 1.0f};
    floor_desc.roughness_factor = 0.85f;
    floor_desc.double_sided = true;
    const auto floor_mat = scene.create_material(floor_desc);

    (void)scene.create_object({plane_m.value(), floor_mat, math::Mat4::identity(), false, true});
    (void)scene.create_object(
        {sphere_m.value(), chrome_mat, math::Mat4::translation({-0.9f, 0.65f, 0.0f}), true, true});
    (void)scene.create_object(
        {sphere_m.value(), lacquer_mat, math::Mat4::translation({0.9f, 0.65f, 0.0f}), true, true});

    LightDesc spot{};
    spot.type = LightType::Spot;
    spot.position = {0.0f, 2.8f, 2.8f};
    spot.direction = math::normalize(math::Vec3{0.0f, -0.75f, -1.0f});
    spot.color = {1.0f, 0.96f, 0.90f};
    spot.intensity = 70.0f;
    spot.range = 18.0f;
    spot.inner_cone_rad = math::radians(25.0f);
    spot.outer_cone_rad = math::radians(55.0f);
    spot.cast_shadows = true;
    (void)scene.create_light(spot);

    constexpr uint32_t kW = 320U;
    constexpr uint32_t kH = 180U;
    rhi::TextureDesc rt_desc{kW,
                             kH,
                             1U,
                             1U,
                             1U,
                             rhi::Format::RGBA8Unorm,
                             rhi::TextureDimension::Tex2D,
                             rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::TransferSrc,
                             "PbrTestTarget"};
    auto rt = dev.create_texture(rt_desc);
    ASTRAL_REQUIRE(rt.ok());

    const RenderCamera cam = RenderCamera::from_look_at(
        {0.0f, 1.6f, 3.8f}, {0.0f, 0.55f, 0.0f}, {0.0f, 1.0f, 0.0f}, math::radians(45.0f),
        static_cast<float>(kW) / static_cast<float>(kH), 0.05f, 50.0f);

    core::SystemAllocator alloc;
    RenderGraph graph(dev, alloc);

    auto run_frame = [&](const PbrRenderSettings& cfg, const fs::path& out_png,
                         const fs::path& gtao_png, const fs::path& shadow_png = {},
                         const fs::path& normal_png = {}) {
        // Deliberately do NOT call ensure_ibl_ready() here — verify B1: render_frame() bakes IBL
        // inside RenderGraph without nested begin_frame()/submit()!
        ASTRAL_REQUIRE(dev.begin_frame().ok());
        graph.reset();
        std::vector<PassCaptureRequest> caps = {{"TonemapAndGradePass", out_png.string()}};
        if (!gtao_png.empty()) {
            caps.push_back({"GTAODenoisePass", gtao_png.string()});
        }
        if (!shadow_png.empty()) {
            caps.push_back({"ShadowPass", shadow_png.string()});
        }
        if (!normal_png.empty()) {
            caps.push_back({"DepthNormalPrepass", normal_png.string()});
        }
        const RenderTargetSpec spec{rt.value(),
                                    kW,
                                    kH,
                                    rhi::Format::RGBA8Unorm,
                                    rhi::BarrierLayout::Undefined,
                                    rhi::BarrierLayout::TransferSrc};
        ASTRAL_REQUIRE(renderer.render_frame(graph, scene, cam, cfg, spec, caps).ok());
        ASTRAL_REQUIRE(graph.compile().ok());
        auto cmd = dev.begin_command_list(rhi::QueueType::Graphics);
        ASTRAL_REQUIRE(cmd.ok());
        ASTRAL_REQUIRE(graph.execute(*cmd.value(), true).ok());
        ASTRAL_REQUIRE(dev.submit(*cmd.value(), true).ok());
        ASTRAL_REQUIRE(graph.finalize_frame(true).ok());
        dev.end_frame();
    };

    const fs::path agx_png = tmp.path / "pbr_agx.png";
    const fs::path agx_png2 = tmp.path / "pbr_agx_repeat.png";
    const fs::path neutral_png = tmp.path / "pbr_neutral.png";
    const fs::path gtao_png = tmp.path / "pbr_gtao.png";
    const fs::path shadow_png = tmp.path / "pbr_shadow.png";
    const fs::path normal_png = tmp.path / "pbr_normals.png";
    const fs::path no_shadow_png = tmp.path / "pbr_no_shadow.png";
    const fs::path warm_env_png = tmp.path / "pbr_warm_env.png";

    PbrRenderSettings agx_cfg{};
    agx_cfg.tonemap = TonemapMode::AgX;
    run_frame(agx_cfg, agx_png, gtao_png, shadow_png, normal_png);
    run_frame(agx_cfg, agx_png2, {});

    PbrRenderSettings neutral_cfg = agx_cfg;
    neutral_cfg.tonemap = TonemapMode::PbrNeutral;
    run_frame(neutral_cfg, neutral_png, {});

    PbrRenderSettings no_shadow_cfg = agx_cfg;
    no_shadow_cfg.enable_shadows = false;
    run_frame(no_shadow_cfg, no_shadow_png, {});

    // Verify mid-run environment change rebakes IBL cleanly inside RenderGraph (B1).
    EnvironmentDesc warm_env = scene.environment();
    warm_env.sky_zenith = {0.9f, 0.35f, 0.1f};
    warm_env.sky_horizon = {1.0f, 0.7f, 0.3f};
    scene.set_environment(warm_env);
    run_frame(agx_cfg, warm_env_png, {});

    // Verify 0 Vulkan Validation errors & warnings across all passes & in-graph IBL rebakes!
    ASTRAL_CHECK(dev.validation_error_count() == 0U);
    ASTRAL_CHECK(dev.validation_warning_count() == 0U);

    // Verify captured images (final, GTAO, ShadowPass D32F, DepthNormalPrepass) are valid.
    auto img1 = read_png(agx_png.string());
    auto img2 = read_png(agx_png2.string());
    auto img_n = read_png(neutral_png.string());
    auto img_ao = read_png(gtao_png.string());
    auto img_sh = read_png(shadow_png.string());
    auto img_nm = read_png(normal_png.string());
    auto img_ns = read_png(no_shadow_png.string());
    auto img_warm = read_png(warm_env_png.string());
    ASTRAL_REQUIRE(img1.ok() && img2.ok() && img_n.ok() && img_ao.ok() && img_sh.ok() &&
                   img_nm.ok() && img_ns.ok() && img_warm.ok());

    const auto rep = compare_images(img1.value(), img2.value());
    ASTRAL_REQUIRE(rep.ok());
    ASTRAL_CHECK(rep.value().max_channel_delta <= 1U);
    ASTRAL_CHECK(rep.value().ssim > 0.999);

    const auto diff_tm = compare_images(img1.value(), img_n.value());
    ASTRAL_REQUIRE(diff_tm.ok());
    ASTRAL_CHECK(diff_tm.value().max_channel_delta >= 5U);

    // Verify upright orientation (B4): top row is blue sky (B > R), bottom row is neutral floor.
    const auto pixel_at = [](const ImageRGBA8& im, uint32_t x, uint32_t y) {
        const size_t idx = (static_cast<size_t>(y) * im.width + x) * 4U;
        return std::array<uint8_t, 3>{im.pixels[idx], im.pixels[idx + 1U], im.pixels[idx + 2U]};
    };
    const auto top_sky = pixel_at(img1.value(), kW / 2U, 4U);
    const auto bot_floor = pixel_at(img1.value(), kW / 2U, kH - 5U);
    ASTRAL_CHECK(top_sky[2] > top_sky[0] + 8U);
    ASTRAL_CHECK(std::abs(static_cast<int>(bot_floor[0]) - static_cast<int>(bot_floor[2])) < 18);

    // Verify upright DepthNormalPrepass capture (B4): top is sky clear (B > 240), bottom is floor.
    const auto nm_top = pixel_at(img_nm.value(), kW / 2U, 4U);
    const auto nm_bot = pixel_at(img_nm.value(), kW / 2U, kH - 5U);
    ASTRAL_CHECK(nm_top[2] > 240U && nm_bot[1] > 200U);

    // Verify warm skybox & IBL rebake turned top row orange-red (R > B).
    const auto warm_top = pixel_at(img_warm.value(), kW / 2U, 4U);
    ASTRAL_CHECK(warm_top[0] > warm_top[2] + 30U);

    // Verify upright shadow projection (B2): spotlight at z=+1.8 casts shadow BEHIND spheres
    // (smaller screen Y / upper floor) rather than Y-mirrored in front (bottom floor)!
    auto avg_luma_diff = [&](uint32_t y0, uint32_t y1) {
        double sum = 0.0;
        uint32_t count = 0U;
        for (uint32_t y = y0; y < y1; ++y) {
            for (uint32_t x = kW / 5U; x < (kW * 4U) / 5U; ++x) {
                const auto s = pixel_at(img1.value(), x, y);
                const auto ns = pixel_at(img_ns.value(), x, y);
                const double ls = 0.299 * s[0] + 0.587 * s[1] + 0.114 * s[2];
                const double lns = 0.299 * ns[0] + 0.587 * ns[1] + 0.114 * ns[2];
                if (lns > ls) {
                    sum += (lns - ls);
                }
                ++count;
            }
        }
        return count > 0U ? sum / static_cast<double>(count) : 0.0;
    };
    // Back floor directly behind the spheres sits in rows [85..118]; front floor in [138..170].
    const double back_shadow = avg_luma_diff(85U, 118U);
    const double front_shadow = avg_luma_diff(138U, 170U);
    ASTRAL_CHECK(back_shadow > 4.0);
    ASTRAL_CHECK(back_shadow > front_shadow * 2.0);

    // Check non-black shading & GTAO variation (occluded crevices < unoccluded sky/floor).
    uint32_t bright_pixels = 0U;
    uint8_t min_ao = 255U;
    uint8_t max_ao = 0U;
    for (size_t i = 0U; i < img1.value().pixels.size(); i += 4U) {
        if (img1.value().pixels[i] > 40U || img1.value().pixels[i + 1U] > 40U ||
            img1.value().pixels[i + 2U] > 40U) {
            ++bright_pixels;
        }
        const uint8_t ao_v = img_ao.value().pixels[i];
        min_ao = std::min(min_ao, ao_v);
        max_ao = std::max(max_ao, ao_v);
    }
    ASTRAL_CHECK(bright_pixels > (kW * kH) / 4U);
    ASTRAL_CHECK(min_ao < 230U && max_ao > 240U);

    graph.release_transient_pool();
    dev.destroy_texture(rt.value());
    scene.clear();
    renderer.shutdown();
    dev.wait_idle();
}

ASTRAL_TEST_MAIN()
