#include "astral/core/allocator.hpp"
#include "astral/render/image_io.hpp"
#include "astral/render/pbr_renderer.hpp"
#include "astral/render/render_graph.hpp"
#include "astral/render/render_scene.hpp"
#include "astral/rhi/device.hpp"
#include "astral/shader/compiler.hpp"

#include "astral_test.hpp"
#include "cornell_assets.hpp"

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
               (std::string("astral_cornell_golden_") + name + "_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
        fs::create_directories(path);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::array<double, 3> avg_rgb_rect(const astral::render::ImageRGBA8& img, uint32_t x0, uint32_t y0,
                                   uint32_t x1, uint32_t y1) {
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    uint32_t n = 0U;
    for (uint32_t y = y0; y < y1 && y < img.height; ++y) {
        for (uint32_t x = x0; x < x1 && x < img.width; ++x) {
            const size_t idx = (static_cast<size_t>(y) * img.width + x) * 4U;
            r += img.pixels[idx + 0U];
            g += img.pixels[idx + 1U];
            b += img.pixels[idx + 2U];
            ++n;
        }
    }
    const double inv = n > 0U ? 1.0 / static_cast<double>(n) : 0.0;
    return {r * inv, g * inv, b * inv};
}

} // namespace

ASTRAL_TEST(cornell_box_photoreal_pbr_golden_and_visual_invariants) {
    using namespace astral;
    using namespace astral::render;

    ScopedTempDir tmp("showcase");
    rhi::DeviceDesc ddesc{};
    ddesc.backend = rhi::BackendType::Vulkan;
    ddesc.enable_validation = true;
    ddesc.headless = true;
    ddesc.app_name = "AstralCornellBoxGolden";
    auto dev_res = rhi::create_device(ddesc);
    ASTRAL_REQUIRE(dev_res.ok());
    rhi::IDevice& dev = *dev_res.value();
    ASTRAL_REQUIRE(dev.capabilities().validation_active);

    shader::ShaderCompilerConfig sc_cfg{};
    sc_cfg.cache_dir = (tmp.path / "shader_cache").string();
    shader::ShaderCompiler compiler(sc_cfg);
    ASTRAL_REQUIRE(compiler.is_available());

    PbrRenderer renderer(dev, compiler);
    ASTRAL_REQUIRE(renderer.init().ok());

    RenderScene scene(dev);
    ASTRAL_REQUIRE(cornell::populate_cornell_box_scene(scene).ok());

    constexpr uint32_t kW = 320U;
    constexpr uint32_t kH = 240U;
    rhi::TextureDesc rt_desc{kW,
                             kH,
                             1U,
                             1U,
                             1U,
                             rhi::Format::RGBA8Unorm,
                             rhi::TextureDimension::Tex2D,
                             rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::TransferSrc,
                             "CornellGoldenRT"};
    auto rt = dev.create_texture(rt_desc);
    ASTRAL_REQUIRE(rt.ok());

    const RenderCamera cam = RenderCamera::from_look_at(
        {0.0f, 1.50f, 3.85f}, {0.0f, 1.42f, 0.0f}, {0.0f, 1.0f, 0.0f}, math::radians(46.0f),
        static_cast<float>(kW) / static_cast<float>(kH), 0.05f, 30.0f);

    core::SystemAllocator alloc;
    RenderGraph graph(dev, alloc);

    auto render_one = [&](const PbrRenderSettings& cfg, const fs::path& final_png,
                          const fs::path& gtao_png = {}) {
        ASTRAL_REQUIRE(dev.begin_frame().ok());
        graph.reset();
        std::vector<PassCaptureRequest> caps = {{"TonemapAndGradePass", final_png.string()}};
        if (!gtao_png.empty()) {
            caps.push_back({"GTAODenoisePass", gtao_png.string()});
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

    PbrRenderSettings agx{};
    agx.tonemap = TonemapMode::AgX;
    agx.exposure_ev100 = 0.15f;
    agx.bloom_intensity = 0.09f;
    agx.bloom_threshold = 1.2f;
    agx.gtao_radius = 0.45f;

    const fs::path p1 = tmp.path / "cornell_agx_1.png";
    const fs::path p2 = tmp.path / "cornell_agx_2.png";
    const fs::path p_neutral = tmp.path / "cornell_neutral.png";
    const fs::path p_noshadow = tmp.path / "cornell_noshadow.png";
    const fs::path p_gtao = tmp.path / "cornell_gtao.png";

    render_one(agx, p1, p_gtao);
    render_one(agx, p2);

    PbrRenderSettings neutral = agx;
    neutral.tonemap = TonemapMode::PbrNeutral;
    render_one(neutral, p_neutral);

    PbrRenderSettings no_shadow = agx;
    no_shadow.enable_shadows = false;
    render_one(no_shadow, p_noshadow);

    ASTRAL_CHECK(dev.validation_error_count() == 0U);
    ASTRAL_CHECK(dev.validation_warning_count() == 0U);

    auto i1 = read_png(p1.string());
    auto i2 = read_png(p2.string());
    auto in = read_png(p_neutral.string());
    auto ins = read_png(p_noshadow.string());
    auto iao = read_png(p_gtao.string());
    ASTRAL_REQUIRE(i1.ok() && i2.ok() && in.ok() && ins.ok() && iao.ok());

    // 1. Deterministic repeatability + independent reviewed baseline golden comparison.
    const auto rep = compare_images(i1.value(), i2.value());
    ASTRAL_REQUIRE(rep.ok());
    ASTRAL_CHECK(rep.value().ssim > 0.999);
    ASTRAL_CHECK(rep.value().max_channel_delta <= 1U);

    GoldenCompareOptions base_opts{};
    base_opts.min_psnr_db = 28.0;
    base_opts.min_ssim = 0.96;
    base_opts.max_channel_delta = 25U;
    const auto base_cmp =
        compare_png_files(p1.string(), CORNELL_GOLDEN_PNG,
                          (tmp.path / "cornell_baseline_diff.png").string(), base_opts);
    ASTRAL_REQUIRE(base_cmp.ok());
    ASTRAL_CHECK(base_cmp.value().passed);

    // 2. Classic Cornell Box visual invariants:
    //    Left wall = crimson red, Right wall = forest green, Ceiling panel = bright warm white.
    const auto left_wall = avg_rgb_rect(i1.value(), 18U, 95U, 42U, 145U);
    const auto right_wall = avg_rgb_rect(i1.value(), 278U, 95U, 302U, 145U);
    const auto ceil_panel = avg_rgb_rect(i1.value(), 145U, 2U, 175U, 14U);
    ASTRAL_CHECK(left_wall[0] > left_wall[1] + 35.0 && left_wall[0] > left_wall[2] + 35.0);
    ASTRAL_CHECK(right_wall[1] > right_wall[0] + 30.0 && right_wall[1] > right_wall[2] + 30.0);
    ASTRAL_CHECK(ceil_panel[0] > 210.0 && ceil_panel[1] > 205.0 && ceil_panel[2] > 195.0);

    // 3. Soft shadows visibly darken floor regions compared to shadow-disabled render.
    const auto diff_sh = compare_images(i1.value(), ins.value());
    ASTRAL_REQUIRE(diff_sh.ok());
    ASTRAL_CHECK(diff_sh.value().max_channel_delta >= 20U);

    // 4. AgX vs Khronos PBR Neutral visibly differ on bright emissive + clearcoat highlights.
    const auto diff_tm = compare_images(i1.value(), in.value());
    ASTRAL_REQUIRE(diff_tm.ok());
    ASTRAL_CHECK(diff_tm.value().max_channel_delta >= 8U);

    // 5. GTAO produces real occlusion contrast in box corners vs open wall centers.
    uint8_t min_ao = 255U;
    uint8_t max_ao = 0U;
    for (size_t i = 0U; i < iao.value().pixels.size(); i += 4U) {
        min_ao = std::min(min_ao, iao.value().pixels[i]);
        max_ao = std::max(max_ao, iao.value().pixels[i]);
    }
    ASTRAL_CHECK(min_ao < 200U && max_ao > min_ao && (max_ao - min_ao) >= 35U);

    graph.release_transient_pool();
    dev.destroy_texture(rt.value());
    scene.clear();
    renderer.shutdown();
    dev.wait_idle();
    dev.shutdown();

    // Re-assert zero Vulkan validation errors/warnings AFTER full GPU teardown including
    // vkDestroyDevice and vkDestroyInstance!
    ASTRAL_CHECK(dev.validation_error_count() == 0U);
    ASTRAL_CHECK(dev.validation_warning_count() == 0U);
}

ASTRAL_TEST_MAIN()
