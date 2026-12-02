#pragma once

#include "astral/core/handle.hpp"
#include "astral/core/result.hpp"

#include "vulkan/vk_common.hpp"
#include "vulkan/vk_types.hpp"

#include <cstdint>

namespace astral::rhi::vk {

[[nodiscard]] core::Result<void>
create_swapchain_images(VkPhysicalDevice phys, VkDevice device, SwapchainResource& sc,
                        core::HandlePool<TextureResource, TextureTag>& textures);

void destroy_swapchain_images(VkDevice device, SwapchainResource& sc,
                              core::HandlePool<TextureResource, TextureTag>& textures) noexcept;

} // namespace astral::rhi::vk
