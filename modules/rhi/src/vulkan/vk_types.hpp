#pragma once

#include "astral/core/handle.hpp"
#include "astral/rhi/types.hpp"

#include "vulkan/vk_common.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace astral::rhi::vk {

constexpr uint32_t kQueueTypeCount = 3U;

struct BufferResource {
    BufferDesc desc;
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkDeviceAddress device_address = 0U;
    void* mapped_ptr = nullptr;
    uint32_t bindless_index = kInvalidBindlessIndex;
};

struct TextureResource {
    TextureDesc desc;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    uint32_t sampled_index = kInvalidBindlessIndex;
    uint32_t storage_index = kInvalidBindlessIndex;
    bool owns_image = true; // False for swapchain-owned images.
};

struct SamplerResource {
    SamplerDesc desc;
    VkSampler sampler = VK_NULL_HANDLE;
    uint32_t bindless_index = kInvalidBindlessIndex;
};

struct PipelineResource {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineBindPoint bind_point = VK_PIPELINE_BIND_POINT_GRAPHICS;
    uint32_t push_constant_size = 0U;
};

struct QueryPoolResource {
    VkQueryPool pool = VK_NULL_HANDLE;
    uint32_t count = 0U;
};

struct SwapchainResource {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_B8G8R8A8_SRGB;
    uint32_t width = 0U;
    uint32_t height = 0U;
    bool vsync = true;
    std::vector<TextureHandle> image_handles;
    std::vector<VkSemaphore> acquire_semaphores;
    std::vector<VkSemaphore> render_done_semaphores;
    uint32_t sync_cursor = 0U;
    uint32_t active_image_index = 0U;
    bool image_acquired = false;
};

struct DeferredReleaseItem {
    std::array<uint64_t, kQueueTypeCount> retire_timelines{};
    SyncToken transfer_token{};
    enum class Kind : uint8_t { Buffer, Texture, Sampler, Pipeline, QueryPool } kind = Kind::Buffer;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkQueryPool query_pool = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    uint32_t bindless_a = kInvalidBindlessIndex;
    uint32_t bindless_b = kInvalidBindlessIndex;
};

} // namespace astral::rhi::vk
