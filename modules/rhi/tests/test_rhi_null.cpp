#include "astral/rhi/device.hpp"

#include "astral_test.hpp"

#include <array>
#include <cstdint>
#include <cstring>

ASTRAL_TEST(rhi_null_backend_resources_transfers_and_queries) {
    using namespace astral::rhi;

    DeviceDesc desc;
    desc.backend = BackendType::Null;
    desc.headless = true;
    auto dev_res = create_device(desc);
    ASTRAL_REQUIRE(dev_res.ok());
    IDevice& dev = *dev_res.value();

    ASTRAL_CHECK(dev.backend() == BackendType::Null);
    ASTRAL_CHECK(dev.validation_error_count() == 0U);
    ASTRAL_CHECK(dev.validation_warning_count() == 0U);
    ASTRAL_CHECK(dev.capabilities().supports_bda);

    // Buffer create, upload, copy, readback
    BufferDesc bdesc{};
    bdesc.size = 256U;
    bdesc.usage = BufferUsage::Storage | BufferUsage::TransferSrc | BufferUsage::TransferDst |
                  BufferUsage::ShaderDeviceAddress;
    bdesc.memory = MemoryUsage::GpuToCpu;
    auto b1 = dev.create_buffer(bdesc);
    auto b2 = dev.create_buffer(bdesc);
    ASTRAL_REQUIRE(b1.ok() && b2.ok());
    ASTRAL_CHECK(dev.buffer_device_address(b1.value()) != 0U);
    ASTRAL_CHECK(dev.buffer_bindless_index(b1.value()) != kInvalidBindlessIndex);

    std::array<uint8_t, 16> payload{};
    for (uint8_t i = 0U; i < 16U; ++i) {
        payload[i] = static_cast<uint8_t>(i + 10U);
    }
    auto tok = dev.upload_buffer_async(b1.value(), 32U, payload);
    ASTRAL_REQUIRE(tok.ok());
    dev.wait_token(tok.value());
    ASTRAL_CHECK(dev.is_token_complete(tok.value()));

    // Texture + sampler + query pool + command recording
    TextureDesc tdesc{};
    tdesc.width = 8U;
    tdesc.height = 8U;
    tdesc.format = Format::RGBA8Unorm;
    tdesc.usage = TextureUsage::Sampled | TextureUsage::Storage | TextureUsage::ColorAttachment |
                  TextureUsage::TransferSrc | TextureUsage::TransferDst;
    auto tex = dev.create_texture(tdesc);
    ASTRAL_REQUIRE(tex.ok());
    ASTRAL_CHECK(dev.texture_bindless_index(tex.value()) != kInvalidBindlessIndex);
    ASTRAL_CHECK(dev.texture_storage_index(tex.value()) != kInvalidBindlessIndex);

    auto samp = dev.create_sampler(SamplerDesc{});
    ASTRAL_REQUIRE(samp.ok());
    ASTRAL_CHECK(dev.sampler_bindless_index(samp.value()) != kInvalidBindlessIndex);

    auto qp = dev.create_query_pool(2U);
    ASTRAL_REQUIRE(qp.ok());

    ASTRAL_REQUIRE(dev.begin_frame().ok());
    auto cmd_res = dev.begin_command_list();
    ASTRAL_REQUIRE(cmd_res.ok());
    ICommandList& cmd = *cmd_res.value();
    cmd.reset_query_pool(qp.value(), 0U, 2U);
    cmd.write_timestamp(qp.value(), 0U, BarrierSync::AllCommands);
    cmd.copy_buffer(b1.value(), 32U, b2.value(), 0U, 16U);
    cmd.write_timestamp(qp.value(), 1U, BarrierSync::AllCommands);
    ASTRAL_REQUIRE(dev.submit(cmd, true).ok());
    dev.end_frame();

    const auto* dst_ptr = static_cast<const uint8_t*>(dev.buffer_mapped_ptr(b2.value()));
    ASTRAL_REQUIRE(dst_ptr != nullptr);
    ASTRAL_CHECK(std::memcmp(dst_ptr, payload.data(), payload.size()) == 0);

    std::array<uint64_t, 2> ts{};
    ASTRAL_REQUIRE(dev.resolve_query_pool_ns(qp.value(), 0U, 2U, ts).ok());
    ASTRAL_CHECK(ts[1] > ts[0]);

    dev.destroy_query_pool(qp.value());
    dev.destroy_sampler(samp.value());
    dev.destroy_texture(tex.value());
    dev.destroy_buffer(b2.value());
    dev.destroy_buffer(b1.value());
}

ASTRAL_TEST(rhi_null_edge_cases_and_multi_cmd) {
    using namespace astral::rhi;

    DeviceDesc desc;
    desc.backend = BackendType::Null;
    auto dev_res = create_device(desc);
    ASTRAL_REQUIRE(dev_res.ok());
    IDevice& dev = *dev_res.value();

    // Reject TextureUsage::None and zero-layer clamping / overflow cap.
    TextureDesc bad{};
    bad.width = 4U;
    bad.height = 4U;
    bad.format = Format::RGBA8Unorm;
    bad.usage = TextureUsage::None;
    ASTRAL_CHECK(!dev.create_texture(bad).ok());

    TextureDesc huge{};
    huge.width = 0x10000U;
    huge.height = 0x10000U;
    huge.format = Format::RGBA8Unorm;
    huge.usage = TextureUsage::Sampled;
    ASTRAL_CHECK(!dev.create_texture(huge).ok());

    // Overflow-safe query pool resolution.
    auto qp = dev.create_query_pool(4U);
    ASTRAL_REQUIRE(qp.ok());
    std::array<uint64_t, 4> ts{};
    ASTRAL_CHECK(!dev.resolve_query_pool_ns(qp.value(), 0xFFFFFFFFU, 1U, ts).ok());

    // Multi command list & double submit rejection.
    ASTRAL_REQUIRE(dev.begin_frame().ok());
    auto c1 = dev.begin_command_list();
    auto c2 = dev.begin_command_list();
    ASTRAL_REQUIRE(c1.ok() && c2.ok());
    ASTRAL_CHECK(c1.value() != c2.value());
    ASTRAL_REQUIRE(dev.submit(*c1.value(), false).ok());
    ASTRAL_CHECK(!dev.submit(*c1.value(), false).ok());
    ASTRAL_REQUIRE(dev.submit(*c2.value(), true).ok());
    dev.end_frame();
    dev.destroy_query_pool(qp.value());
}

ASTRAL_TEST_MAIN()
