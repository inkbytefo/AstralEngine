#pragma once

#include "astral/core/result.hpp"
#include "astral/rhi/types.hpp"

#include "vulkan/vk_common.hpp"

#include <array>
#include <cstdint>
#include <mutex>
#include <vector>

namespace astral::rhi::vk {

// Type-separated global bindless descriptor sets (Sets 0..3) + universal VkPipelineLayout
// with 128-byte push constants (ADR-006 Section 2.1).
class BindlessHeap {
public:
    static constexpr uint32_t kSetSampledImages = 0U;
    static constexpr uint32_t kSetStorageImages = 1U;
    static constexpr uint32_t kSetStorageBuffers = 2U;
    static constexpr uint32_t kSetSamplers = 3U;
    static constexpr uint32_t kSetCount = 4U;

    BindlessHeap() = default;
    ~BindlessHeap();

    BindlessHeap(const BindlessHeap&) = delete;
    BindlessHeap& operator=(const BindlessHeap&) = delete;

    [[nodiscard]] core::Result<void> init(VkDevice device, uint32_t max_sampled,
                                          uint32_t max_storage_img, uint32_t max_storage_buf,
                                          uint32_t max_samplers);
    void destroy() noexcept;

    [[nodiscard]] uint32_t register_sampled_image(VkImageView view);
    [[nodiscard]] uint32_t register_storage_image(VkImageView view);
    [[nodiscard]] uint32_t register_storage_buffer(VkBuffer buffer, uint64_t size);
    [[nodiscard]] uint32_t register_sampler(VkSampler sampler);

    void free_sampled_image(uint32_t index);
    void free_storage_image(uint32_t index);
    void free_storage_buffer(uint32_t index);
    void free_sampler(uint32_t index);

    void bind(VkCommandBuffer cmd, VkPipelineBindPoint bind_point) const noexcept;

    [[nodiscard]] VkPipelineLayout pipeline_layout() const noexcept { return pipeline_layout_; }

private:
    struct SlotAllocator {
        uint32_t capacity = 0U;
        uint32_t next = 0U;
        std::vector<uint32_t> free_list;

        [[nodiscard]] uint32_t allocate();
        void release(uint32_t idx);
    };

    [[nodiscard]] core::Result<void> create_set_layout(uint32_t set_idx, VkDescriptorType type,
                                                       uint32_t count);

    VkDevice device_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSetLayout, kSetCount> layouts_{};
    std::array<VkDescriptorSet, kSetCount> sets_{};
    std::array<SlotAllocator, kSetCount> allocators_{};
    mutable std::mutex mutex_;
};

} // namespace astral::rhi::vk
