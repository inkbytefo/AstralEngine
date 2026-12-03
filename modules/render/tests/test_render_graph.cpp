#include "astral/render/image_io.hpp"
#include "astral/render/render_graph.hpp"

#include "astral_test.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>

namespace {

namespace fs = std::filesystem;

struct ScopedTempDir {
    fs::path path;
    explicit ScopedTempDir(const char* name)
        : path(fs::temp_directory_path() /
               (std::string("astral_render_test_") + name + "_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
        fs::create_directories(path);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

} // namespace

ASTRAL_TEST(render_graph_ssa_culling_transient_reuse_and_barriers) {
    using namespace astral;
    using namespace astral::render;

    core::SystemAllocator alloc;
    rhi::DeviceDesc ddesc{};
    ddesc.backend = rhi::BackendType::Null;
    ddesc.headless = true;
    auto dev_res = rhi::create_device(ddesc);
    ASTRAL_REQUIRE(dev_res.ok());
    rhi::IDevice& dev = *dev_res.value();

    RenderGraph rg(dev, alloc);

    rhi::TextureDesc rt_desc{};
    rt_desc.width = 64U;
    rt_desc.height = 64U;
    rt_desc.format = rhi::Format::RGBA8Unorm;
    rt_desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;

    bool pass_a_ran = false;
    bool pass_dead_ran = false;
    bool pass_b_ran = false;
    bool pass_c_ran = false;

    RGTextureHandle tex_a{};
    RGTextureHandle tex_b{};
    RGTextureHandle tex_c{};
    rhi::TextureHandle phys_a{};
    rhi::TextureHandle phys_c{};

    rg.reset();
    rg.add_pass(
        "PassA", rhi::QueueType::Graphics,
        [&](RGPassBuilder& b) {
            tex_a = b.create_texture(rt_desc);
            tex_a = b.write(tex_a, RGResourceUsage::ColorAttachment);
        },
        [&](rhi::ICommandList&, const RGPassResources& res) {
            pass_a_ran = true;
            phys_a = res.texture(tex_a);
        });

    // Dead pass writing an unread transient texture -> MUST be culled!
    rg.add_pass(
        "DeadPass", rhi::QueueType::Graphics,
        [&](RGPassBuilder& b) {
            RGTextureHandle dead = b.create_texture(rt_desc);
            (void)b.write(dead, RGResourceUsage::ColorAttachment);
        },
        [&](rhi::ICommandList&, const RGPassResources&) { pass_dead_ran = true; });

    // PassB reads tex_a (ends tex_a's lifetime at pass 2) and writes tex_b.
    rg.add_pass(
        "PassB", rhi::QueueType::Graphics,
        [&](RGPassBuilder& b) {
            b.read(tex_a, RGResourceUsage::ShaderRead);
            tex_b = b.create_texture(rt_desc);
            tex_b = b.write(tex_b, RGResourceUsage::ColorAttachment);
        },
        [&](rhi::ICommandList&, const RGPassResources&) { pass_b_ran = true; });

    // PassC (pass 3) creates tex_c with identical desc; its lifetime [3,3] is disjoint from tex_a
    // [0,2] so TransientPool MUST reuse tex_a's physical handle!
    rg.add_pass(
        "PassC", rhi::QueueType::Graphics,
        [&](RGPassBuilder& b) {
            b.read(tex_b, RGResourceUsage::ShaderRead);
            tex_c = b.create_texture(rt_desc);
            tex_c = b.write(tex_c, RGResourceUsage::ColorAttachment);
            b.mark_side_effect();
        },
        [&](rhi::ICommandList&, const RGPassResources& res) {
            pass_c_ran = true;
            phys_c = res.texture(tex_c);
        });

    ASTRAL_REQUIRE(rg.compile().ok());
    ASTRAL_REQUIRE(dev.begin_frame().ok());
    auto cmd = dev.begin_command_list();
    ASTRAL_REQUIRE(cmd.ok());
    ASTRAL_REQUIRE(rg.execute(*cmd.value(), true).ok());
    ASTRAL_REQUIRE(dev.submit(*cmd.value(), true).ok());
    ASTRAL_REQUIRE(rg.finalize_frame(true).ok());
    dev.end_frame();

    ASTRAL_CHECK(pass_a_ran);
    ASTRAL_CHECK(!pass_dead_ran);
    ASTRAL_CHECK(pass_b_ran);
    ASTRAL_CHECK(pass_c_ran);
    ASTRAL_CHECK(phys_a.is_valid() && phys_c.is_valid() && phys_a == phys_c);

    const RGStats& st = rg.last_stats();
    ASTRAL_CHECK(st.total_passes == 4U);
    ASTRAL_CHECK(st.executed_passes == 3U);
    ASTRAL_CHECK(st.culled_passes == 1U);
    ASTRAL_CHECK(st.transient_textures_allocated == 2U);
    ASTRAL_CHECK(st.transient_textures_reused == 1U);
    ASTRAL_CHECK(st.barrier_count >= 4U);
    ASTRAL_CHECK(st.arena_used_bytes > 0U);
    rg.release_transient_pool();
}

ASTRAL_TEST(image_io_png_roundtrip_and_golden_comparator) {
    using namespace astral::render;

    ScopedTempDir tmp("png_golden");
    ImageRGBA8 img{};
    img.width = 32U;
    img.height = 24U;
    img.pixels.resize(32U * 24U * 4U);
    for (uint32_t y = 0U; y < img.height; ++y) {
        for (uint32_t x = 0U; x < img.width; ++x) {
            const size_t o = (static_cast<size_t>(y) * img.width + x) * 4U;
            img.pixels[o + 0U] = static_cast<uint8_t>(x * 8U);
            img.pixels[o + 1U] = static_cast<uint8_t>(y * 10U);
            img.pixels[o + 2U] = static_cast<uint8_t>((x + y) * 4U);
            img.pixels[o + 3U] = 255U;
        }
    }

    const fs::path p1 = tmp.path / "expected.png";
    const fs::path p2 = tmp.path / "actual.png";
    const fs::path pdiff = tmp.path / "diff.png";
    ASTRAL_REQUIRE(write_png(p1.string(), img).ok());
    auto loaded = read_png(p1.string());
    ASTRAL_REQUIRE(loaded.ok());
    ASTRAL_CHECK(loaded.value().width == img.width);
    ASTRAL_CHECK(loaded.value().height == img.height);
    ASTRAL_CHECK(loaded.value().pixels == img.pixels);

    // Identical comparison passes with SSIM == 1.0 and delta == 0.
    auto same = compare_png_files(p1.string(), p1.string());
    ASTRAL_REQUIRE(same.ok());
    ASTRAL_CHECK(same.value().passed);
    ASTRAL_CHECK(same.value().max_channel_delta == 0U);
    ASTRAL_CHECK(same.value().ssim > 0.9999);

    // Perturbed image fails and writes amplified diff PNG.
    ImageRGBA8 shifted = img;
    for (size_t i = 0U; i < shifted.pixels.size(); i += 4U) {
        shifted.pixels[i] = static_cast<uint8_t>(255U - shifted.pixels[i]);
    }
    ASTRAL_REQUIRE(write_png(p2.string(), shifted).ok());
    auto diff = compare_png_files(p2.string(), p1.string(), pdiff.string());
    ASTRAL_REQUIRE(diff.ok());
    ASTRAL_CHECK(!diff.value().passed);
    ASTRAL_CHECK(diff.value().max_channel_delta > 4U);
    ASTRAL_CHECK(fs::exists(pdiff));
    auto diff_loaded = read_png(pdiff.string());
    ASTRAL_REQUIRE(diff_loaded.ok());
    ASTRAL_CHECK(diff_loaded.value().width == img.width);

    // B5: Invalid GoldenCompareOptions rejected.
    ASTRAL_CHECK(!compare_images(img, img, {.min_psnr_db = -1.0}).ok());
    ASTRAL_CHECK(!compare_images(img, img, {.min_ssim = 1.5}).ok());
}

ASTRAL_TEST(render_graph_cross_frame_pool_capture_and_ssa_validation) {
    using namespace astral;
    using namespace astral::render;

    core::SystemAllocator alloc;
    rhi::DeviceDesc ddesc{};
    ddesc.backend = rhi::BackendType::Null;
    ddesc.headless = true;
    auto dev_res = rhi::create_device(ddesc);
    ASTRAL_REQUIRE(dev_res.ok());
    rhi::IDevice& dev = *dev_res.value();
    RenderGraph rg(dev, alloc);

    rhi::TextureDesc col{};
    col.width = 16U;
    col.height = 16U;
    col.format = rhi::Format::RGBA8Unorm;
    col.usage = rhi::TextureUsage::ColorAttachment;

    // B1: Adjacent frames (frame 0 & frame 1) must NOT share the same physical transient texture
    // while in flight, whereas frame 2 (after kFramesInFlight == 2) DOES reuse frame 0's texture!
    std::array<rhi::TextureHandle, 3> frame_phys{};
    for (size_t f = 0U; f < 3U; ++f) {
        rg.reset();
        RGTextureHandle rt{};
        rg.add_pass(
            "P", rhi::QueueType::Graphics,
            [&](RGPassBuilder& b) {
                rt = b.write(b.create_texture(col), RGResourceUsage::ColorAttachment);
                b.mark_side_effect();
            },
            [&](rhi::ICommandList&, const RGPassResources& res) {
                frame_phys[f] = res.texture(rt);
            });
        ASTRAL_REQUIRE(rg.compile().ok());
        ASTRAL_REQUIRE(dev.begin_frame().ok());
        auto cmd = dev.begin_command_list();
        ASTRAL_REQUIRE(cmd.ok());
        ASTRAL_REQUIRE(rg.execute(*cmd.value(), false).ok());
        ASTRAL_REQUIRE(dev.submit(*cmd.value(), true).ok());
        dev.end_frame();
    }
    ASTRAL_CHECK(frame_phys[0] != frame_phys[1]);
    ASTRAL_CHECK(frame_phys[2] == frame_phys[0]);

    // B2: Unknown capture pass & non-RGBA8 capture format rejected at compile().
    rg.reset();
    RGTextureHandle depth_rt{};
    rg.add_pass(
        "DepthPass", rhi::QueueType::Graphics,
        [&](RGPassBuilder& b) {
            rhi::TextureDesc d = col;
            d.format = rhi::Format::D32Sfloat;
            d.usage = rhi::TextureUsage::DepthStencilAttachment;
            depth_rt = b.write(b.create_texture(d), RGResourceUsage::DepthStencilWrite);
            b.mark_side_effect();
        },
        [](rhi::ICommandList&, const RGPassResources&) {});
    rg.request_capture("MissingPass", depth_rt, "x.png");
    ASTRAL_CHECK(!rg.compile().ok());

    // D32Sfloat depth capture is supported; compressed BC7Unorm is rejected.
    rg.reset();
    rg.add_pass(
        "DepthPass", rhi::QueueType::Graphics,
        [&](RGPassBuilder& b) {
            rhi::TextureDesc d = col;
            d.format = rhi::Format::D32Sfloat;
            d.usage = rhi::TextureUsage::DepthStencilAttachment;
            depth_rt = b.write(b.create_texture(d), RGResourceUsage::DepthStencilWrite);
            b.mark_side_effect();
        },
        [](rhi::ICommandList&, const RGPassResources&) {});
    rg.request_capture("DepthPass", depth_rt, "x.png");
    ASTRAL_CHECK(rg.compile().ok());

    rg.reset();
    RGTextureHandle bc7_rt{};
    rg.add_pass(
        "CompressedPass", rhi::QueueType::Graphics,
        [&](RGPassBuilder& b) {
            rhi::TextureDesc d = col;
            d.format = rhi::Format::BC7Unorm;
            d.usage = rhi::TextureUsage::Sampled;
            bc7_rt = b.write(b.create_texture(d), RGResourceUsage::TransferDst);
            b.mark_side_effect();
        },
        [](rhi::ICommandList&, const RGPassResources&) {});
    rg.request_capture("CompressedPass", bc7_rt, "x.png");
    ASTRAL_CHECK(!rg.compile().ok());

    // B3: Superseded SSA version read rejected at compile().
    rg.reset();
    RGTextureHandle v1{};
    rg.add_pass(
        "A", rhi::QueueType::Graphics,
        [&](RGPassBuilder& b) {
            v1 = b.write(b.create_texture(col), RGResourceUsage::ColorAttachment);
        },
        [](rhi::ICommandList&, const RGPassResources&) {});
    rg.add_pass(
        "B", rhi::QueueType::Graphics,
        [&](RGPassBuilder& b) {
            (void)b.write(v1, RGResourceUsage::ColorAttachment);
            b.mark_side_effect();
        },
        [](rhi::ICommandList&, const RGPassResources&) {});
    rg.add_pass(
        "C", rhi::QueueType::Graphics,
        [&](RGPassBuilder& b) {
            b.read(v1, RGResourceUsage::ShaderRead);
            b.mark_side_effect();
        },
        [](rhi::ICommandList&, const RGPassResources&) {});
    ASTRAL_CHECK(!rg.compile().ok());
    rg.release_transient_pool();
}

ASTRAL_TEST_MAIN()
