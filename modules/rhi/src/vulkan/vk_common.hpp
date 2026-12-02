#pragma once

#include "astral/core/result.hpp"
#include "astral/rhi/types.hpp"

#include <string_view>
#include <vk_mem_alloc.h>
#include <volk.h>

namespace astral::rhi::vk {

template <typename T>
[[nodiscard]] constexpr T vk_init(VkStructureType s_type) noexcept {
    T obj{};
    obj.sType = s_type;
    return obj;
}

[[nodiscard]] VkFormat to_vk_format(Format fmt) noexcept;
[[nodiscard]] VkImageAspectFlags to_vk_aspect(Format fmt) noexcept;
[[nodiscard]] VkImageAspectFlags to_vk_copy_aspect(Format fmt) noexcept;
[[nodiscard]] VkBufferUsageFlags to_vk_buffer_usage(BufferUsage usage) noexcept;
[[nodiscard]] VkImageUsageFlags to_vk_texture_usage(TextureUsage usage) noexcept;
[[nodiscard]] VkFilter to_vk_filter(Filter f) noexcept;
[[nodiscard]] VkSamplerMipmapMode to_vk_mip_mode(Filter f) noexcept;
[[nodiscard]] VkSamplerAddressMode to_vk_address_mode(AddressMode m) noexcept;
[[nodiscard]] VkCompareOp to_vk_compare_op(CompareOp op) noexcept;
[[nodiscard]] VkShaderStageFlags to_vk_shader_stages(ShaderStage stages) noexcept;
[[nodiscard]] VkCullModeFlags to_vk_cull_mode(CullMode mode) noexcept;
[[nodiscard]] VkFrontFace to_vk_front_face(FrontFace face) noexcept;
[[nodiscard]] VkPrimitiveTopology to_vk_topology(PrimitiveTopology topo) noexcept;
[[nodiscard]] VkAttachmentLoadOp to_vk_load_op(LoadOp op) noexcept;
[[nodiscard]] VkAttachmentStoreOp to_vk_store_op(StoreOp op) noexcept;

[[nodiscard]] VkPipelineStageFlags2 to_vk_stage2(BarrierSync sync) noexcept;
[[nodiscard]] VkAccessFlags2 to_vk_access2(BarrierAccess access) noexcept;
[[nodiscard]] VkImageLayout to_vk_layout(BarrierLayout layout) noexcept;

[[nodiscard]] core::Error make_vk_error(VkResult res, std::string_view context);
void set_debug_name(VkDevice device, VkObjectType type, uint64_t handle,
                    std::string_view name) noexcept;

} // namespace astral::rhi::vk
