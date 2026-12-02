#include "astral/rhi/device.hpp"

#include "astral_test.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <vector>

ASTRAL_TEST(rhi_vulkan_headless_clear_transfer_readback_and_zero_validation) {
    using namespace astral::rhi;

    const std::string cache_path = "test_rhi_pipeline.cache";
    {
        DeviceDesc desc;
        desc.backend = BackendType::Vulkan;
        desc.enable_validation = true;
        desc.headless = true;
        desc.app_name = "AstralRhiGpuValidationTest";
        desc.pipeline_cache_path = cache_path;
        desc.staging_ring_bytes = 64U * 1024U; // Small ring to also exercise overflow staging!

        auto dev_res = create_device(desc);
        ASTRAL_REQUIRE(dev_res.ok());
        IDevice& dev = *dev_res.value();

        ASTRAL_CHECK(dev.backend() == BackendType::Vulkan);
        ASTRAL_CHECK(!dev.capabilities().device_name.empty());
        ASTRAL_CHECK(dev.capabilities().supports_bda);
        ASTRAL_CHECK(dev.capabilities().max_bindless_sampled_images >= 1024U);

        // 1. Async TransferEngine buffer upload (regular + oversized overflow staging) + BDA check.
        BufferDesc gpu_buf_desc{};
        gpu_buf_desc.size = 128U * 1024U; // 128 KiB > 64 KiB ring -> exercises overflow path!
        gpu_buf_desc.usage = BufferUsage::Storage | BufferUsage::TransferSrc |
                             BufferUsage::TransferDst | BufferUsage::ShaderDeviceAddress;
        gpu_buf_desc.memory = MemoryUsage::GpuOnly;
        gpu_buf_desc.debug_name = "TestGpuStorageBuffer";
        auto gpu_buf = dev.create_buffer(gpu_buf_desc);
        ASTRAL_REQUIRE(gpu_buf.ok());
        ASTRAL_CHECK(dev.buffer_device_address(gpu_buf.value()) != 0U);
        ASTRAL_CHECK(dev.buffer_bindless_index(gpu_buf.value()) != kInvalidBindlessIndex);

        std::vector<uint8_t> upload_bytes(128U * 1024U);
        for (size_t i = 0U; i < upload_bytes.size(); ++i) {
            upload_bytes[i] = static_cast<uint8_t>((i * 31U + 7U) & 0xFFU);
        }
        auto tok_buf = dev.upload_buffer_async(gpu_buf.value(), 0U, upload_bytes);
        ASTRAL_REQUIRE(tok_buf.ok());
        dev.wait_token(tok_buf.value());
        ASTRAL_CHECK(dev.is_token_complete(tok_buf.value()));

        // Read back uploaded GPU buffer via GpuToCpu staging buffer.
        BufferDesc rb_buf_desc{};
        rb_buf_desc.size = upload_bytes.size();
        rb_buf_desc.usage = BufferUsage::TransferDst;
        rb_buf_desc.memory = MemoryUsage::GpuToCpu;
        rb_buf_desc.debug_name = "TestReadbackBuffer";
        auto rb_buf = dev.create_buffer(rb_buf_desc);
        ASTRAL_REQUIRE(rb_buf.ok());

        // 2. Async texture upload + sampler + offscreen Dynamic Rendering clear + pixel readback.
        TextureDesc tex_desc{};
        tex_desc.width = 16U;
        tex_desc.height = 16U;
        tex_desc.format = Format::RGBA8Unorm;
        tex_desc.usage = TextureUsage::Sampled | TextureUsage::ColorAttachment |
                         TextureUsage::TransferSrc | TextureUsage::TransferDst;
        tex_desc.debug_name = "TestOffscreenColor";
        auto color_tex = dev.create_texture(tex_desc);
        ASTRAL_REQUIRE(color_tex.ok());
        ASTRAL_CHECK(dev.texture_bindless_index(color_tex.value()) != kInvalidBindlessIndex);

        std::vector<uint8_t> seed_pixels(16U * 16U * 4U, 0x33U);
        BufferTextureCopy tex_region{};
        tex_region.width = 16U;
        tex_region.height = 16U;
        auto tok_tex = dev.upload_texture_async(color_tex.value(), seed_pixels, tex_region,
                                                BarrierLayout::ShaderReadOnly);
        ASTRAL_REQUIRE(tok_tex.ok());
        dev.wait_token(tok_tex.value());

        auto sampler = dev.create_sampler(SamplerDesc{.debug_name = "TestLinearSampler"});
        ASTRAL_REQUIRE(sampler.ok());
        ASTRAL_CHECK(dev.sampler_bindless_index(sampler.value()) != kInvalidBindlessIndex);

        auto qp = dev.create_query_pool(2U);
        ASTRAL_REQUIRE(qp.ok());

        BufferDesc img_rb_desc{};
        img_rb_desc.size = 16U * 16U * 4U;
        img_rb_desc.usage = BufferUsage::TransferDst;
        img_rb_desc.memory = MemoryUsage::GpuToCpu;
        img_rb_desc.debug_name = "TestImageReadback";
        auto img_rb = dev.create_buffer(img_rb_desc);
        ASTRAL_REQUIRE(img_rb.ok());

        // Record Dynamic Rendering clear to known RGBA (0.25, 0.50, 0.75, 1.0) + copy to readback.
        ASTRAL_REQUIRE(dev.begin_frame().ok());
        auto cmd_res = dev.begin_command_list(QueueType::Graphics);
        ASTRAL_REQUIRE(cmd_res.ok());
        ICommandList& cmd = *cmd_res.value();

        cmd.begin_debug_label("HeadlessValidationPass");
        cmd.reset_query_pool(qp.value(), 0U, 2U);
        cmd.write_timestamp(qp.value(), 0U, BarrierSync::AllCommands);

        cmd.copy_buffer(gpu_buf.value(), 0U, rb_buf.value(), 0U, upload_bytes.size());

        const TextureBarrier to_color{
            .texture = color_tex.value(),
            .src_sync = BarrierSync::AllCommands,
            .src_access = BarrierAccess::ShaderRead,
            .dst_sync = BarrierSync::ColorAttachmentOutput,
            .dst_access = BarrierAccess::ColorAttachmentWrite,
            .old_layout = BarrierLayout::ShaderReadOnly,
            .new_layout = BarrierLayout::ColorAttachment,
        };
        cmd.barrier({}, std::span(&to_color, 1U));

        RenderingInfo rinfo{};
        rinfo.width = 16U;
        rinfo.height = 16U;
        rinfo.color_attachments.push_back(ColorAttachmentDesc{
            .texture = color_tex.value(),
            .load_op = LoadOp::Clear,
            .store_op = StoreOp::Store,
            .clear_color = {0.25f, 0.5f, 0.75f, 1.0f},
        });
        cmd.begin_rendering(rinfo);
        cmd.end_rendering();

        const TextureBarrier to_src{
            .texture = color_tex.value(),
            .src_sync = BarrierSync::ColorAttachmentOutput,
            .src_access = BarrierAccess::ColorAttachmentWrite,
            .dst_sync = BarrierSync::Transfer,
            .dst_access = BarrierAccess::TransferRead,
            .old_layout = BarrierLayout::ColorAttachment,
            .new_layout = BarrierLayout::TransferSrc,
        };
        cmd.barrier({}, std::span(&to_src, 1U));
        cmd.copy_texture_to_buffer(color_tex.value(), img_rb.value(), tex_region);

        const BufferBarrier to_host{
            .buffer = img_rb.value(),
            .src_sync = BarrierSync::Transfer,
            .src_access = BarrierAccess::TransferWrite,
            .dst_sync = BarrierSync::Host,
            .dst_access = BarrierAccess::HostRead,
        };
        cmd.barrier(std::span(&to_host, 1U), {});
        cmd.write_timestamp(qp.value(), 1U, BarrierSync::AllCommands);
        cmd.end_debug_label();

        ASTRAL_REQUIRE(dev.submit(cmd, true).ok());
        dev.end_frame();

        // Verify readback buffer contents match uploaded 128 KiB pattern byte-for-byte!
        const auto* rb_ptr = static_cast<const uint8_t*>(dev.buffer_mapped_ptr(rb_buf.value()));
        ASTRAL_REQUIRE(rb_ptr != nullptr);
        ASTRAL_CHECK(std::memcmp(rb_ptr, upload_bytes.data(), upload_bytes.size()) == 0);

        // Verify offscreen clear pixel matches (64, 128, 191, 255) within +/- 1 LSB!
        const auto* px = static_cast<const uint8_t*>(dev.buffer_mapped_ptr(img_rb.value()));
        ASTRAL_REQUIRE(px != nullptr);
        ASTRAL_CHECK(px[0] >= 63U && px[0] <= 65U);
        ASTRAL_CHECK(px[1] >= 127U && px[1] <= 129U);
        ASTRAL_CHECK(px[2] >= 190U && px[2] <= 192U);
        ASTRAL_CHECK(px[3] == 255U);

        std::array<uint64_t, 2> ts{};
        ASTRAL_REQUIRE(dev.resolve_query_pool_ns(qp.value(), 0U, 2U, ts).ok());
        ASTRAL_CHECK(ts[1] >= ts[0]);

        const VramBudget budget = dev.vram_budget();
        ASTRAL_CHECK(budget.budget_bytes > 0U);

        // Exercise deferred destruction & clean shutdown.
        dev.destroy_query_pool(qp.value());
        dev.destroy_sampler(sampler.value());
        dev.destroy_texture(color_tex.value());
        dev.destroy_buffer(img_rb.value());
        dev.destroy_buffer(rb_buf.value());
        dev.destroy_buffer(gpu_buf.value());
        dev.wait_idle();

        // Hard CI gate: ZERO Vulkan Validation Layer errors or warnings (ADR-006)!
        ASTRAL_CHECK(dev.validation_error_count() == 0U);
        ASTRAL_CHECK(dev.validation_warning_count() == 0U);
    }
    std::remove(cache_path.c_str());
}

ASTRAL_TEST(rhi_vulkan_deferred_release_multi_cmd_and_edge_validation) {
    using namespace astral::rhi;

    DeviceDesc desc;
    desc.backend = BackendType::Vulkan;
    desc.enable_validation = true;
    desc.headless = true;
    desc.app_name = "AstralRhiEdgeTest";

    auto dev_res = create_device(desc);
    ASTRAL_REQUIRE(dev_res.ok());
    IDevice& dev = *dev_res.value();

    // B9: Reject TextureUsage::None and verify D32SfloatS8Uint creation & barrier transition.
    TextureDesc bad_tex{};
    bad_tex.width = 8U;
    bad_tex.height = 8U;
    bad_tex.format = Format::RGBA8Unorm;
    bad_tex.usage = TextureUsage::None;
    ASTRAL_CHECK(!dev.create_texture(bad_tex).ok());

    TextureDesc ds_desc{};
    ds_desc.width = 16U;
    ds_desc.height = 16U;
    ds_desc.format = Format::D32SfloatS8Uint;
    ds_desc.usage = TextureUsage::DepthStencilAttachment;
    auto ds_tex = dev.create_texture(ds_desc);
    ASTRAL_REQUIRE(ds_tex.ok());

    // B11: Overflow-safe query pool resolution.
    auto qp = dev.create_query_pool(4U);
    ASTRAL_REQUIRE(qp.ok());
    std::array<uint64_t, 4> ts{};
    ASTRAL_CHECK(!dev.resolve_query_pool_ns(qp.value(), 0xFFFFFFFFU, 1U, ts).ok());
    ASTRAL_CHECK(!dev.resolve_query_pool_ns(qp.value(), 3U, 2U, ts).ok());

    // B1 & B10: Multiple command lists in one frame + destroy before submit + double-submit reject.
    BufferDesc bdesc{};
    bdesc.size = 256U;
    bdesc.usage = BufferUsage::TransferSrc | BufferUsage::TransferDst;
    bdesc.memory = MemoryUsage::GpuOnly;
    auto src = dev.create_buffer(bdesc);
    auto dst = dev.create_buffer(bdesc);
    ASTRAL_REQUIRE(src.ok() && dst.ok());

    ASTRAL_REQUIRE(dev.begin_frame().ok());
    auto c1_res = dev.begin_command_list(QueueType::Graphics);
    auto c2_res = dev.begin_command_list(QueueType::Graphics);
    auto c3_res = dev.begin_command_list(QueueType::Compute);
    ASTRAL_REQUIRE(c1_res.ok() && c2_res.ok() && c3_res.ok());
    ASTRAL_CHECK(c1_res.value() != c2_res.value());

    c1_res.value()->copy_buffer(src.value(), 0U, dst.value(), 0U, 256U);
    const TextureBarrier ds_bar{
        .texture = ds_tex.value(),
        .src_sync = BarrierSync::None,
        .src_access = BarrierAccess::None,
        .dst_sync = BarrierSync::EarlyFragmentTests,
        .dst_access = BarrierAccess::DepthStencilWrite,
        .old_layout = BarrierLayout::Undefined,
        .new_layout = BarrierLayout::DepthStencilAttachment,
    };
    c2_res.value()->barrier({}, std::span(&ds_bar, 1U));
    c2_res.value()->copy_buffer(dst.value(), 0U, src.value(), 0U, 256U);
    c3_res.value()->begin_debug_label("AsyncComputeQueueTimelineCheck");
    c3_res.value()->end_debug_label();

    // Destroy buffers BEFORE either command list is submitted (regression test for B1/R1).
    dev.destroy_buffer(src.value());
    dev.destroy_buffer(dst.value());
    dev.destroy_texture(ds_tex.value());
    dev.destroy_query_pool(qp.value());

    ASTRAL_REQUIRE(dev.submit(*c1_res.value(), false).ok());
    // Double submit must be rejected (B10).
    ASTRAL_CHECK(!dev.submit(*c1_res.value(), false).ok());
    ASTRAL_REQUIRE(dev.submit(*c3_res.value(), false).ok());
    ASTRAL_REQUIRE(dev.submit(*c2_res.value(), false).ok());
    dev.end_frame();
    // Advance frames to exercise per-queue timeline waits & command pool reset (R1).
    ASTRAL_REQUIRE(dev.begin_frame().ok());
    dev.end_frame();
    ASTRAL_REQUIRE(dev.begin_frame().ok());
    dev.end_frame();
    dev.wait_idle();

    ASTRAL_CHECK(dev.validation_error_count() == 0U);
    ASTRAL_CHECK(dev.validation_warning_count() == 0U);
}

ASTRAL_TEST_MAIN()
