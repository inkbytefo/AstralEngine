#pragma once

#include "astral/core/handle.hpp"
#include "astral/rhi/device.hpp"

#include "vulkan/vk_bindless.hpp"
#include "vulkan/vk_command_list.hpp"
#include "vulkan/vk_common.hpp"
#include "vulkan/vk_transfer.hpp"
#include "vulkan/vk_types.hpp"

#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace astral::rhi::detail {

[[nodiscard]] core::Result<std::unique_ptr<IDevice>> create_vulkan_device(const DeviceDesc& desc);

} // namespace astral::rhi::detail

namespace astral::rhi::vk {

struct CoreHandles {
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debug_messenger = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VmaAllocator allocator = VK_NULL_HANDLE;
    VkPipelineCache pipeline_cache = VK_NULL_HANDLE;
    std::string pipeline_cache_path;
    float max_sampler_anisotropy = 1.0f;
};

struct QueueState {
    uint32_t graphics_family = 0xFFFFFFFFU;
    uint32_t compute_family = 0xFFFFFFFFU;
    uint32_t transfer_family = 0xFFFFFFFFU;
    VkQueue graphics = VK_NULL_HANDLE;
    VkQueue compute = VK_NULL_HANDLE;
    VkQueue transfer = VK_NULL_HANDLE;
    std::mutex graphics_mutex;
    std::mutex compute_mutex;
    std::mutex transfer_mutex;
};

struct QueueCmdPool {
    VkCommandPool pool = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> buffers;
    std::vector<std::unique_ptr<VulkanCommandList>> lists;
    uint32_t used = 0U;
    uint64_t timeline_value = 0U;
};

struct FrameSlot {
    std::array<QueueCmdPool, kQueueTypeCount> queues{};
};

struct FrameSyncState {
    std::array<VkSemaphore, kQueueTypeCount> timeline_sems{};
    std::array<std::atomic<uint64_t>, kQueueTypeCount> next_timelines{};
    std::array<std::atomic<uint32_t>, kQueueTypeCount> active_cmd_lists{};
    uint32_t current_slot = 0U;
    std::array<FrameSlot, kFramesInFlight> slots{};
    VkSemaphore pending_wait_sem = VK_NULL_HANDLE;
    VkSemaphore pending_signal_sem = VK_NULL_HANDLE;
};

struct ValidationCounters {
    std::atomic<uint32_t> errors{0U};
    std::atomic<uint32_t> warnings{0U};
};

struct ResourcePools {
    core::HandlePool<BufferResource, BufferTag> buffers;
    core::HandlePool<TextureResource, TextureTag> textures;
    core::HandlePool<SamplerResource, SamplerTag> samplers;
    core::HandlePool<PipelineResource, PipelineTag> pipelines;
    core::HandlePool<QueryPoolResource, QueryPoolTag> query_pools;
    core::HandlePool<SwapchainResource, SwapchainTag> swapchains;
    std::deque<DeferredReleaseItem> deferred_releases;
    mutable std::mutex mutex;
};

class VulkanDevice final : public IDevice {
public:
    VulkanDevice() = default;
    ~VulkanDevice() override;

    VulkanDevice(const VulkanDevice&) = delete;
    VulkanDevice& operator=(const VulkanDevice&) = delete;

    [[nodiscard]] core::Result<void> init(const DeviceDesc& desc);
    void shutdown() noexcept override;

    [[nodiscard]] BackendType backend() const noexcept override { return BackendType::Vulkan; }
    [[nodiscard]] const DeviceCapabilities& capabilities() const noexcept override { return caps_; }
    [[nodiscard]] VramBudget vram_budget() const noexcept override;
    [[nodiscard]] uint32_t validation_error_count() const noexcept override {
        return validation_.errors.load(std::memory_order_acquire);
    }
    [[nodiscard]] uint32_t validation_warning_count() const noexcept override {
        return validation_.warnings.load(std::memory_order_acquire);
    }

    core::Result<BufferHandle> create_buffer(const BufferDesc& desc) override;
    void destroy_buffer(BufferHandle handle) override;
    uint64_t buffer_device_address(BufferHandle handle) const noexcept override;
    void* buffer_mapped_ptr(BufferHandle handle) const noexcept override;
    uint32_t buffer_bindless_index(BufferHandle handle) const noexcept override;

    core::Result<TextureHandle> create_texture(const TextureDesc& desc) override;
    void destroy_texture(TextureHandle handle) override;
    uint32_t texture_bindless_index(TextureHandle handle) const noexcept override;
    uint32_t texture_storage_index(TextureHandle handle) const noexcept override;
    std::optional<TextureDesc> texture_desc(TextureHandle handle) const noexcept override;

    core::Result<SamplerHandle> create_sampler(const SamplerDesc& desc) override;
    void destroy_sampler(SamplerHandle handle) override;
    uint32_t sampler_bindless_index(SamplerHandle handle) const noexcept override;

    core::Result<PipelineHandle>
    create_graphics_pipeline(const GraphicsPipelineDesc& desc) override;
    core::Result<PipelineHandle> create_compute_pipeline(const ComputePipelineDesc& desc) override;
    void destroy_pipeline(PipelineHandle handle) override;

    core::Result<QueryPoolHandle> create_query_pool(uint32_t query_count) override;
    void destroy_query_pool(QueryPoolHandle handle) override;
    core::Result<void> resolve_query_pool_ns(QueryPoolHandle handle, uint32_t first, uint32_t count,
                                             std::span<uint64_t> out_ns) override;

    core::Result<SwapchainHandle>
    create_swapchain(uint32_t width, uint32_t height, bool vsync,
                     const SurfaceFactoryFn& surface_factory) override;
    core::Result<void> resize_swapchain(SwapchainHandle handle, uint32_t width,
                                        uint32_t height) override;
    void destroy_swapchain(SwapchainHandle handle) override;
    core::Result<TextureHandle> acquire_next_image(SwapchainHandle handle,
                                                   uint32_t& out_image_index) override;
    core::Result<void> present(SwapchainHandle handle, uint32_t image_index) override;

    core::Result<SyncToken> upload_buffer_async(BufferHandle dst, uint64_t dst_offset,
                                                std::span<const uint8_t> data) override;
    core::Result<SyncToken> upload_texture_async(TextureHandle dst, std::span<const uint8_t> pixels,
                                                 const BufferTextureCopy& region,
                                                 BarrierLayout final_layout) override;
    bool is_token_complete(SyncToken token) const noexcept override {
        return transfer_.is_complete(token);
    }
    void wait_token(SyncToken token) override { transfer_.wait(token); }

    core::Result<uint32_t> begin_frame() override;
    core::Result<ICommandList*> begin_command_list(QueueType queue) override;
    core::Result<uint64_t> submit(ICommandList& cmd, bool wait_complete) override;
    void end_frame() override;
    void wait_idle() override;

    core::Result<void> flush_pipeline_cache(std::string_view cache_path) override;

private:
    [[nodiscard]] core::Result<void> create_instance(const DeviceDesc& desc);
    [[nodiscard]] core::Result<void> select_physical_device(bool headless);
    [[nodiscard]] core::Result<void> create_logical_device(const DeviceDesc& desc);
    [[nodiscard]] core::Result<void> create_allocator();
    [[nodiscard]] core::Result<void> create_frame_sync();
    void load_pipeline_cache(std::string_view path);
    void flush_deferred_releases(const std::array<uint64_t, kQueueTypeCount>& completed,
                                 bool force_all = false) noexcept;
    void destroy_all_live_resources() noexcept;
    [[nodiscard]] std::array<uint64_t, kQueueTypeCount> completed_timeline_values() const noexcept;
    [[nodiscard]] std::array<uint64_t, kQueueTypeCount> compute_retire_timelines() const noexcept;
    [[nodiscard]] uint32_t queue_family_for(QueueType q) const noexcept;
    [[nodiscard]] VkQueue vk_queue_for(QueueType q) const noexcept;
    [[nodiscard]] std::mutex& queue_mutex_for(QueueType q) noexcept;
    void clear_swapchain_pending_sems(const SwapchainResource& sc) noexcept;

    CoreHandles vk_{};
    QueueState queues_{};
    FrameSyncState frames_{};
    ValidationCounters validation_{};
    DeviceCapabilities caps_{};
    BindlessHeap bindless_;
    TransferEngine transfer_;
    ResourcePools pools_;
    ResourceLookup lookup_;
    bool headless_ = true;
};

} // namespace astral::rhi::vk
