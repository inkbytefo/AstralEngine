#include "vulkan/vk_common.hpp"

#include <string>

namespace astral::rhi::vk {

VkFormat to_vk_format(Format fmt) noexcept {
    switch (fmt) {
    case Format::Undefined:
        return VK_FORMAT_UNDEFINED;
    case Format::R8Unorm:
        return VK_FORMAT_R8_UNORM;
    case Format::RG8Unorm:
        return VK_FORMAT_R8G8_UNORM;
    case Format::RGBA8Unorm:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case Format::RGBA8Srgb:
        return VK_FORMAT_R8G8B8A8_SRGB;
    case Format::BGRA8Unorm:
        return VK_FORMAT_B8G8R8A8_UNORM;
    case Format::BGRA8Srgb:
        return VK_FORMAT_B8G8R8A8_SRGB;
    case Format::R16Sfloat:
        return VK_FORMAT_R16_SFLOAT;
    case Format::RG16Sfloat:
        return VK_FORMAT_R16G16_SFLOAT;
    case Format::RGBA16Sfloat:
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    case Format::R32Sfloat:
        return VK_FORMAT_R32_SFLOAT;
    case Format::RG32Sfloat:
        return VK_FORMAT_R32G32_SFLOAT;
    case Format::RGB32Sfloat:
        return VK_FORMAT_R32G32B32_SFLOAT;
    case Format::RGBA32Sfloat:
        return VK_FORMAT_R32G32B32A32_SFLOAT;
    case Format::RGB10A2Unorm:
        return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case Format::D32Sfloat:
        return VK_FORMAT_D32_SFLOAT;
    case Format::D32SfloatS8Uint:
        return VK_FORMAT_D32_SFLOAT_S8_UINT;
    case Format::BC7Unorm:
        return VK_FORMAT_BC7_UNORM_BLOCK;
    case Format::BC7Srgb:
        return VK_FORMAT_BC7_SRGB_BLOCK;
    }
    return VK_FORMAT_UNDEFINED;
}

VkImageAspectFlags to_vk_aspect(Format fmt) noexcept {
    if (fmt == Format::D32Sfloat) {
        return VK_IMAGE_ASPECT_DEPTH_BIT;
    }
    if (fmt == Format::D32SfloatS8Uint) {
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    }
    return VK_IMAGE_ASPECT_COLOR_BIT;
}

VkImageAspectFlags to_vk_copy_aspect(Format fmt) noexcept {
    return is_depth_format(fmt) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
}

VkBufferUsageFlags to_vk_buffer_usage(BufferUsage usage) noexcept {
    VkBufferUsageFlags out = 0U;
    if (has_flag(usage, BufferUsage::Vertex)) {
        out |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    }
    if (has_flag(usage, BufferUsage::Index)) {
        out |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    }
    if (has_flag(usage, BufferUsage::Uniform)) {
        out |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    }
    if (has_flag(usage, BufferUsage::Storage)) {
        out |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    }
    if (has_flag(usage, BufferUsage::Indirect)) {
        out |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    }
    if (has_flag(usage, BufferUsage::TransferSrc)) {
        out |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    }
    if (has_flag(usage, BufferUsage::TransferDst)) {
        out |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    }
    if (has_flag(usage, BufferUsage::ShaderDeviceAddress)) {
        out |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    }
    return out;
}

VkImageUsageFlags to_vk_texture_usage(TextureUsage usage) noexcept {
    VkImageUsageFlags out = 0U;
    if (has_flag(usage, TextureUsage::Sampled)) {
        out |= VK_IMAGE_USAGE_SAMPLED_BIT;
    }
    if (has_flag(usage, TextureUsage::Storage)) {
        out |= VK_IMAGE_USAGE_STORAGE_BIT;
    }
    if (has_flag(usage, TextureUsage::ColorAttachment)) {
        out |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    if (has_flag(usage, TextureUsage::DepthStencilAttachment)) {
        out |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    }
    if (has_flag(usage, TextureUsage::TransferSrc)) {
        out |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    if (has_flag(usage, TextureUsage::TransferDst)) {
        out |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }
    return out;
}

VkFilter to_vk_filter(Filter f) noexcept {
    return f == Filter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

VkSamplerMipmapMode to_vk_mip_mode(Filter f) noexcept {
    return f == Filter::Nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
}

VkSamplerAddressMode to_vk_address_mode(AddressMode m) noexcept {
    switch (m) {
    case AddressMode::Repeat:
        return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case AddressMode::MirroredRepeat:
        return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case AddressMode::ClampToEdge:
        return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case AddressMode::ClampToBorder:
        return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    }
    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

VkCompareOp to_vk_compare_op(CompareOp op) noexcept {
    switch (op) {
    case CompareOp::Never:
        return VK_COMPARE_OP_NEVER;
    case CompareOp::Less:
        return VK_COMPARE_OP_LESS;
    case CompareOp::Equal:
        return VK_COMPARE_OP_EQUAL;
    case CompareOp::LessOrEqual:
        return VK_COMPARE_OP_LESS_OR_EQUAL;
    case CompareOp::Greater:
        return VK_COMPARE_OP_GREATER;
    case CompareOp::NotEqual:
        return VK_COMPARE_OP_NOT_EQUAL;
    case CompareOp::GreaterOrEqual:
        return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case CompareOp::Always:
        return VK_COMPARE_OP_ALWAYS;
    }
    return VK_COMPARE_OP_GREATER_OR_EQUAL;
}

VkShaderStageFlags to_vk_shader_stages(ShaderStage stages) noexcept {
    VkShaderStageFlags out = 0U;
    if (has_flag(stages, ShaderStage::Vertex)) {
        out |= VK_SHADER_STAGE_VERTEX_BIT;
    }
    if (has_flag(stages, ShaderStage::Fragment)) {
        out |= VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    if (has_flag(stages, ShaderStage::Compute)) {
        out |= VK_SHADER_STAGE_COMPUTE_BIT;
    }
    return out;
}

VkCullModeFlags to_vk_cull_mode(CullMode mode) noexcept {
    switch (mode) {
    case CullMode::None:
        return VK_CULL_MODE_NONE;
    case CullMode::Front:
        return VK_CULL_MODE_FRONT_BIT;
    case CullMode::Back:
        return VK_CULL_MODE_BACK_BIT;
    }
    return VK_CULL_MODE_BACK_BIT;
}

VkFrontFace to_vk_front_face(FrontFace face) noexcept {
    return face == FrontFace::Clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
}

VkPrimitiveTopology to_vk_topology(PrimitiveTopology topo) noexcept {
    switch (topo) {
    case PrimitiveTopology::TriangleList:
        return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case PrimitiveTopology::LineList:
        return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case PrimitiveTopology::PointList:
        return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    }
    return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

VkAttachmentLoadOp to_vk_load_op(LoadOp op) noexcept {
    switch (op) {
    case LoadOp::Load:
        return VK_ATTACHMENT_LOAD_OP_LOAD;
    case LoadOp::Clear:
        return VK_ATTACHMENT_LOAD_OP_CLEAR;
    case LoadOp::DontCare:
        return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    }
    return VK_ATTACHMENT_LOAD_OP_CLEAR;
}

VkAttachmentStoreOp to_vk_store_op(StoreOp op) noexcept {
    return op == StoreOp::DontCare ? VK_ATTACHMENT_STORE_OP_DONT_CARE
                                   : VK_ATTACHMENT_STORE_OP_STORE;
}

VkPipelineStageFlags2 to_vk_stage2(BarrierSync sync) noexcept {
    VkPipelineStageFlags2 out = VK_PIPELINE_STAGE_2_NONE;
    if (has_flag(sync, BarrierSync::AllCommands)) {
        out |= VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    }
    if (has_flag(sync, BarrierSync::DrawIndirect)) {
        out |= VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
    }
    if (has_flag(sync, BarrierSync::VertexInput)) {
        out |= VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
    }
    if (has_flag(sync, BarrierSync::VertexShader)) {
        out |= VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
    }
    if (has_flag(sync, BarrierSync::FragmentShader)) {
        out |= VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    }
    if (has_flag(sync, BarrierSync::EarlyFragmentTests)) {
        out |= VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT;
    }
    if (has_flag(sync, BarrierSync::LateFragmentTests)) {
        out |= VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    }
    if (has_flag(sync, BarrierSync::ColorAttachmentOutput)) {
        out |= VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    }
    if (has_flag(sync, BarrierSync::ComputeShader)) {
        out |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    }
    if (has_flag(sync, BarrierSync::Transfer)) {
        out |= VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    }
    if (has_flag(sync, BarrierSync::Host)) {
        out |= VK_PIPELINE_STAGE_2_HOST_BIT;
    }
    return out;
}

VkAccessFlags2 to_vk_access2(BarrierAccess access) noexcept {
    VkAccessFlags2 out = VK_ACCESS_2_NONE;
    if (has_flag(access, BarrierAccess::IndirectRead)) {
        out |= VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
    }
    if (has_flag(access, BarrierAccess::IndexRead)) {
        out |= VK_ACCESS_2_INDEX_READ_BIT;
    }
    if (has_flag(access, BarrierAccess::VertexRead)) {
        out |= VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
    }
    if (has_flag(access, BarrierAccess::UniformRead)) {
        out |= VK_ACCESS_2_UNIFORM_READ_BIT;
    }
    if (has_flag(access, BarrierAccess::ShaderRead)) {
        out |= VK_ACCESS_2_SHADER_READ_BIT;
    }
    if (has_flag(access, BarrierAccess::ShaderWrite)) {
        out |= VK_ACCESS_2_SHADER_WRITE_BIT;
    }
    if (has_flag(access, BarrierAccess::ColorAttachmentRead)) {
        out |= VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
    }
    if (has_flag(access, BarrierAccess::ColorAttachmentWrite)) {
        out |= VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    }
    if (has_flag(access, BarrierAccess::DepthStencilRead)) {
        out |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    }
    if (has_flag(access, BarrierAccess::DepthStencilWrite)) {
        out |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    }
    if (has_flag(access, BarrierAccess::TransferRead)) {
        out |= VK_ACCESS_2_TRANSFER_READ_BIT;
    }
    if (has_flag(access, BarrierAccess::TransferWrite)) {
        out |= VK_ACCESS_2_TRANSFER_WRITE_BIT;
    }
    if (has_flag(access, BarrierAccess::HostRead)) {
        out |= VK_ACCESS_2_HOST_READ_BIT;
    }
    if (has_flag(access, BarrierAccess::HostWrite)) {
        out |= VK_ACCESS_2_HOST_WRITE_BIT;
    }
    if (has_flag(access, BarrierAccess::MemoryRead)) {
        out |= VK_ACCESS_2_MEMORY_READ_BIT;
    }
    if (has_flag(access, BarrierAccess::MemoryWrite)) {
        out |= VK_ACCESS_2_MEMORY_WRITE_BIT;
    }
    return out;
}

VkImageLayout to_vk_layout(BarrierLayout layout) noexcept {
    switch (layout) {
    case BarrierLayout::Undefined:
        return VK_IMAGE_LAYOUT_UNDEFINED;
    case BarrierLayout::General:
        return VK_IMAGE_LAYOUT_GENERAL;
    case BarrierLayout::ColorAttachment:
        return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    case BarrierLayout::DepthStencilAttachment:
        return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    case BarrierLayout::DepthStencilReadOnly:
        return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    case BarrierLayout::ShaderReadOnly:
        return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    case BarrierLayout::TransferSrc:
        return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    case BarrierLayout::TransferDst:
        return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    case BarrierLayout::PresentSrc:
        return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
    return VK_IMAGE_LAYOUT_UNDEFINED;
}

core::Error make_vk_error(VkResult res, std::string_view context) {
    return core::Error::make(core::ErrorCode::DeviceError,
                             std::string(context) + " (VkResult=" + std::to_string(res) + ")");
}

void set_debug_name(VkDevice device, VkObjectType type, uint64_t handle,
                    std::string_view name) noexcept {
    if (!vkSetDebugUtilsObjectNameEXT || device == VK_NULL_HANDLE || handle == 0U || name.empty()) {
        return;
    }
    std::string zname(name);
    auto info =
        vk_init<VkDebugUtilsObjectNameInfoEXT>(VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT);
    info.objectType = type;
    info.objectHandle = handle;
    info.pObjectName = zname.c_str();
    (void)vkSetDebugUtilsObjectNameEXT(device, &info);
}

} // namespace astral::rhi::vk
