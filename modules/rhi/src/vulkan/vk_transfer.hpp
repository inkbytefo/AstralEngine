#pragma once

#include "astral/core/result.hpp"
#include "astral/rhi/types.hpp"

#include "vulkan/vk_common.hpp"
#include "vulkan/vk_types.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <span>
#include <vector>

namespace astral::rhi::vk {

// Non-blocking staged GPU uploader with double-buffered staging ring, overflow transient buffers,
// UMA fast-path, and Vulkan 1.3 timeline-semaphore SyncTokens (ADR-006 Section 2.3).
class TransferEngine {
public:
    TransferEngine() = default;
    ~TransferEngine();

    TransferEngine(const TransferEngine&) = delete;
    TransferEngine& operator=(const TransferEngine&) = delete;

    [[nodiscard]] core::Result<void> init(VkDevice device, VmaAllocator allocator,
                                          VkQueue graphics_queue, uint32_t graphics_family,
                                          std::mutex* queue_mutex, uint64_t ring_bytes);
    void destroy() noexcept;

    [[nodiscard]] core::Result<SyncToken>
    upload_buffer(const BufferResource& dst, uint64_t dst_offset, std::span<const uint8_t> data);

    [[nodiscard]] core::Result<SyncToken> upload_texture(const TextureResource& dst,
                                                         std::span<const uint8_t> pixels,
                                                         const BufferTextureCopy& region,
                                                         BarrierLayout final_layout);

    [[nodiscard]] bool is_complete(SyncToken token) const noexcept;
    [[nodiscard]] SyncToken latest_submitted_token() const noexcept {
        return SyncToken{last_submitted_token_.load(std::memory_order_acquire)};
    }
    void wait(SyncToken token) const noexcept;
    void reap_completed();

private:
    struct RingSlot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkBuffer staging_buf = VK_NULL_HANDLE;
        VmaAllocation staging_alloc = VK_NULL_HANDLE;
        uint8_t* mapped = nullptr;
        uint64_t last_token = 0U;
    };

    struct OverflowBuffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        uint64_t retire_token = 0U;
    };

    [[nodiscard]] core::Result<uint32_t> acquire_slot();
    [[nodiscard]] core::Result<VkBuffer>
    prepare_staging(uint32_t slot_idx, std::span<const uint8_t> data, uint64_t retire_token);
    [[nodiscard]] core::Result<SyncToken> submit_slot(uint32_t slot_idx, uint64_t token);

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    std::mutex* queue_mutex_ = nullptr;
    VkSemaphore timeline_sem_ = VK_NULL_HANDLE;
    uint64_t ring_bytes_ = 0U;
    uint64_t next_token_ = 0U;
    std::atomic<uint64_t> last_submitted_token_{0U};
    uint32_t next_slot_ = 0U;
    std::array<RingSlot, kFramesInFlight> slots_{};
    std::vector<OverflowBuffer> overflows_;
    mutable std::mutex mutex_;
};

} // namespace astral::rhi::vk
