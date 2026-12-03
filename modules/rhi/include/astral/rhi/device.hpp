#pragma once

#include "astral/core/result.hpp"
#include "astral/rhi/command_list.hpp"
#include "astral/rhi/types.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace astral::rhi {

// Handle-based RHI Device interface supporting Vulkan 1.3 and Null backends (ADR-006).
class IDevice {
public:
    virtual ~IDevice() = default;

    [[nodiscard]] virtual BackendType backend() const noexcept = 0;
    [[nodiscard]] virtual const DeviceCapabilities& capabilities() const noexcept = 0;
    [[nodiscard]] virtual VramBudget vram_budget() const noexcept = 0;
    [[nodiscard]] virtual uint32_t validation_error_count() const noexcept = 0;
    [[nodiscard]] virtual uint32_t validation_warning_count() const noexcept = 0;

    // Resource management (destruction is deferred until the GPU completes referencing frames).
    [[nodiscard]] virtual core::Result<BufferHandle> create_buffer(const BufferDesc& desc) = 0;
    virtual void destroy_buffer(BufferHandle handle) = 0;
    [[nodiscard]] virtual uint64_t buffer_device_address(BufferHandle handle) const noexcept = 0;
    [[nodiscard]] virtual void* buffer_mapped_ptr(BufferHandle handle) const noexcept = 0;
    [[nodiscard]] virtual uint32_t buffer_bindless_index(BufferHandle handle) const noexcept = 0;

    [[nodiscard]] virtual core::Result<TextureHandle> create_texture(const TextureDesc& desc) = 0;
    virtual void destroy_texture(TextureHandle handle) = 0;
    [[nodiscard]] virtual uint32_t texture_bindless_index(TextureHandle handle) const noexcept = 0;
    [[nodiscard]] virtual uint32_t texture_storage_index(TextureHandle handle) const noexcept = 0;
    [[nodiscard]] virtual std::optional<TextureDesc>
    texture_desc(TextureHandle handle) const noexcept = 0;

    [[nodiscard]] virtual core::Result<SamplerHandle> create_sampler(const SamplerDesc& desc) = 0;
    virtual void destroy_sampler(SamplerHandle handle) = 0;
    [[nodiscard]] virtual uint32_t sampler_bindless_index(SamplerHandle handle) const noexcept = 0;

    [[nodiscard]] virtual core::Result<PipelineHandle>
    create_graphics_pipeline(const GraphicsPipelineDesc& desc) = 0;
    [[nodiscard]] virtual core::Result<PipelineHandle>
    create_compute_pipeline(const ComputePipelineDesc& desc) = 0;
    virtual void destroy_pipeline(PipelineHandle handle) = 0;

    [[nodiscard]] virtual core::Result<QueryPoolHandle> create_query_pool(uint32_t query_count) = 0;
    virtual void destroy_query_pool(QueryPoolHandle handle) = 0;
    [[nodiscard]] virtual core::Result<void> resolve_query_pool_ns(QueryPoolHandle handle,
                                                                   uint32_t first, uint32_t count,
                                                                   std::span<uint64_t> out_ns) = 0;

    // Optional presentation swapchain (unused in headless GPU mode).
    [[nodiscard]] virtual core::Result<SwapchainHandle>
    create_swapchain(uint32_t width, uint32_t height, bool vsync,
                     const SurfaceFactoryFn& surface_factory) = 0;
    [[nodiscard]] virtual core::Result<void> resize_swapchain(SwapchainHandle handle,
                                                              uint32_t width, uint32_t height) = 0;
    virtual void destroy_swapchain(SwapchainHandle handle) = 0;
    // Acquires the next swapchain image and arms swapchain wait/signal semaphores for the next
    // QueueType::Graphics submit() before present(). Call right before the swapchain-writing submit
    // when issuing multiple graphics submits in a frame.
    [[nodiscard]] virtual core::Result<TextureHandle>
    acquire_next_image(SwapchainHandle handle, uint32_t& out_image_index) = 0;
    [[nodiscard]] virtual core::Result<void> present(SwapchainHandle handle,
                                                     uint32_t image_index) = 0;

    // Async TransferEngine (staging ring + SyncToken + UMA fast-path).
    [[nodiscard]] virtual core::Result<SyncToken>
    upload_buffer_async(BufferHandle dst, uint64_t dst_offset, std::span<const uint8_t> data) = 0;
    [[nodiscard]] virtual core::Result<SyncToken>
    upload_texture_async(TextureHandle dst, std::span<const uint8_t> pixels,
                         const BufferTextureCopy& region,
                         BarrierLayout final_layout = BarrierLayout::ShaderReadOnly) = 0;
    [[nodiscard]] virtual bool is_token_complete(SyncToken token) const noexcept = 0;
    virtual void wait_token(SyncToken token) = 0;

    // Frame & command list submission.
    [[nodiscard]] virtual core::Result<uint32_t> begin_frame() = 0;
    [[nodiscard]] virtual core::Result<ICommandList*>
    begin_command_list(QueueType queue = QueueType::Graphics) = 0;
    [[nodiscard]] virtual core::Result<uint64_t> submit(ICommandList& cmd,
                                                        bool wait_complete = false) = 0;
    virtual void end_frame() = 0;
    virtual void wait_idle() = 0;
    // Explicitly tears down GPU device/instance while keeping diagnostic counters readable.
    virtual void shutdown() noexcept {}

    [[nodiscard]] virtual core::Result<void> flush_pipeline_cache(std::string_view cache_path) = 0;
};

[[nodiscard]] core::Result<std::unique_ptr<IDevice>> create_device(const DeviceDesc& desc = {});

} // namespace astral::rhi
