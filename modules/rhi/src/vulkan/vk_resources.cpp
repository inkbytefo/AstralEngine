#include "vulkan/vk_device.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace astral::rhi::vk {

namespace {

[[nodiscard]] VkImageViewType to_vk_view_type(TextureDimension dim) noexcept {
    switch (dim) {
    case TextureDimension::Tex2D:
        return VK_IMAGE_VIEW_TYPE_2D;
    case TextureDimension::Tex2DArray:
        return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    case TextureDimension::TexCube:
        return VK_IMAGE_VIEW_TYPE_CUBE;
    case TextureDimension::Tex3D:
        return VK_IMAGE_VIEW_TYPE_3D;
    }
    return VK_IMAGE_VIEW_TYPE_2D;
}

[[nodiscard]] core::Result<VkShaderModule> create_shader_module(VkDevice device,
                                                                std::span<const uint32_t> spirv) {
    if (spirv.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Empty SPIR-V bytecode");
    }
    auto ci = vk_init<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    ci.codeSize = spirv.size() * sizeof(uint32_t);
    ci.pCode = spirv.data();
    VkShaderModule mod = VK_NULL_HANDLE;
    const VkResult res = vkCreateShaderModule(device, &ci, nullptr, &mod);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkCreateShaderModule failed");
    }
    return mod;
}

[[nodiscard]] VkPipelineColorBlendAttachmentState make_blend_attachment(BlendMode mode) noexcept {
    VkPipelineColorBlendAttachmentState ba{};
    ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (mode == BlendMode::AlphaBlend) {
        ba.blendEnable = VK_TRUE;
        ba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ba.colorBlendOp = VK_BLEND_OP_ADD;
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ba.alphaBlendOp = VK_BLEND_OP_ADD;
    } else if (mode == BlendMode::Additive) {
        ba.blendEnable = VK_TRUE;
        ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.colorBlendOp = VK_BLEND_OP_ADD;
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    return ba;
}

} // namespace

core::Result<BufferHandle> VulkanDevice::create_buffer(const BufferDesc& desc) {
    if (desc.size == 0U) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Buffer size must be > 0");
    }
    auto bci = vk_init<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    bci.size = desc.size;
    bci.usage = to_vk_buffer_usage(desc.usage);
    if (bci.usage == 0U) {
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    }
    if (has_flag(desc.usage, BufferUsage::ShaderDeviceAddress)) {
        bci.usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    }

    VmaAllocationCreateInfo vaci{};
    vaci.usage = VMA_MEMORY_USAGE_AUTO;
    if (desc.memory == MemoryUsage::CpuToGpu) {
        vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                     VMA_ALLOCATION_CREATE_MAPPED_BIT;
        vaci.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    } else if (desc.memory == MemoryUsage::GpuToCpu) {
        vaci.flags =
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        vaci.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        vaci.preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    } else if (desc.persistent_map) {
        vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                     VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT |
                     VMA_ALLOCATION_CREATE_MAPPED_BIT;
    }

    BufferResource res{};
    res.desc = desc;
    VmaAllocationInfo vinfo{};
    const VkResult vr =
        vmaCreateBuffer(vk_.allocator, &bci, &vaci, &res.buffer, &res.allocation, &vinfo);
    if (vr != VK_SUCCESS) {
        return make_vk_error(vr, "vmaCreateBuffer failed");
    }
    res.mapped_ptr = vinfo.pMappedData;
    if (has_flag(desc.usage, BufferUsage::ShaderDeviceAddress)) {
        auto bdai =
            vk_init<VkBufferDeviceAddressInfo>(VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO);
        bdai.buffer = res.buffer;
        res.device_address = vkGetBufferDeviceAddress(vk_.device, &bdai);
    }
    if (has_flag(desc.usage, BufferUsage::Storage)) {
        res.bindless_index = bindless_.register_storage_buffer(res.buffer, desc.size);
        if (res.bindless_index == kInvalidBindlessIndex) {
            vmaDestroyBuffer(vk_.allocator, res.buffer, res.allocation);
            return core::Error::make(core::ErrorCode::OutOfMemory,
                                     "Bindless storage buffer descriptor heap exhausted");
        }
    }
    set_debug_name(vk_.device, VK_OBJECT_TYPE_BUFFER, reinterpret_cast<uint64_t>(res.buffer),
                   desc.debug_name);

    std::scoped_lock lock(pools_.mutex);
    return pools_.buffers.emplace(std::move(res));
}

void VulkanDevice::destroy_buffer(BufferHandle handle) {
    std::scoped_lock lock(pools_.mutex);
    BufferResource* res = pools_.buffers.get(handle);
    if (!res) {
        return;
    }
    DeferredReleaseItem item{};
    item.retire_timelines = compute_retire_timelines();
    item.transfer_token = transfer_.latest_submitted_token();
    item.kind = DeferredReleaseItem::Kind::Buffer;
    item.buffer = res->buffer;
    item.allocation = res->allocation;
    item.bindless_a = res->bindless_index;
    pools_.deferred_releases.push_back(item);
    (void)pools_.buffers.destroy(handle);
}

uint64_t VulkanDevice::buffer_device_address(BufferHandle handle) const noexcept {
    std::scoped_lock lock(pools_.mutex);
    const auto* r = pools_.buffers.get(handle);
    return r ? r->device_address : 0U;
}

void* VulkanDevice::buffer_mapped_ptr(BufferHandle handle) const noexcept {
    std::scoped_lock lock(pools_.mutex);
    const auto* r = pools_.buffers.get(handle);
    return r ? r->mapped_ptr : nullptr;
}

uint32_t VulkanDevice::buffer_bindless_index(BufferHandle handle) const noexcept {
    std::scoped_lock lock(pools_.mutex);
    const auto* r = pools_.buffers.get(handle);
    return r ? r->bindless_index : kInvalidBindlessIndex;
}

core::Result<TextureHandle> VulkanDevice::create_texture(const TextureDesc& desc) {
    if (desc.width == 0U || desc.height == 0U || desc.depth == 0U ||
        desc.format == Format::Undefined || desc.usage == TextureUsage::None) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid TextureDesc");
    }
    const VkFormat vk_fmt = to_vk_format(desc.format);
    auto ici = vk_init<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    ici.imageType = desc.dimension == TextureDimension::Tex3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    ici.format = vk_fmt;
    ici.extent = {desc.width, desc.height, desc.depth};
    ici.mipLevels = std::max(desc.mip_levels, 1U);
    ici.arrayLayers = std::max(desc.array_layers, 1U);
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = to_vk_texture_usage(desc.usage);
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (desc.dimension == TextureDimension::TexCube) {
        ici.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    }

    VmaAllocationCreateInfo vaci{};
    vaci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

    TextureResource res{};
    res.desc = desc;
    VkResult vr = vmaCreateImage(vk_.allocator, &ici, &vaci, &res.image, &res.allocation, nullptr);
    if (vr != VK_SUCCESS) {
        return make_vk_error(vr, "vmaCreateImage failed");
    }

    auto ivci = vk_init<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    ivci.image = res.image;
    ivci.viewType = to_vk_view_type(desc.dimension);
    ivci.format = vk_fmt;
    ivci.subresourceRange = {static_cast<VkImageAspectFlags>(is_depth_format(desc.format)
                                                                 ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                 : VK_IMAGE_ASPECT_COLOR_BIT),
                             0U, ici.mipLevels, 0U, ici.arrayLayers};
    vr = vkCreateImageView(vk_.device, &ivci, nullptr, &res.view);
    if (vr != VK_SUCCESS) {
        vmaDestroyImage(vk_.allocator, res.image, res.allocation);
        return make_vk_error(vr, "vkCreateImageView failed");
    }

    if (has_flag(desc.usage, TextureUsage::Sampled)) {
        res.sampled_index = bindless_.register_sampled_image(res.view);
        if (res.sampled_index == kInvalidBindlessIndex) {
            vkDestroyImageView(vk_.device, res.view, nullptr);
            vmaDestroyImage(vk_.allocator, res.image, res.allocation);
            return core::Error::make(core::ErrorCode::OutOfMemory,
                                     "Bindless sampled image descriptor heap exhausted");
        }
    }
    if (has_flag(desc.usage, TextureUsage::Storage)) {
        res.storage_index = bindless_.register_storage_image(res.view);
        if (res.storage_index == kInvalidBindlessIndex) {
            if (res.sampled_index != kInvalidBindlessIndex) {
                bindless_.free_sampled_image(res.sampled_index);
            }
            vkDestroyImageView(vk_.device, res.view, nullptr);
            vmaDestroyImage(vk_.allocator, res.image, res.allocation);
            return core::Error::make(core::ErrorCode::OutOfMemory,
                                     "Bindless storage image descriptor heap exhausted");
        }
    }
    set_debug_name(vk_.device, VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(res.image),
                   desc.debug_name);

    std::scoped_lock lock(pools_.mutex);
    return pools_.textures.emplace(std::move(res));
}

void VulkanDevice::destroy_texture(TextureHandle handle) {
    std::scoped_lock lock(pools_.mutex);
    TextureResource* res = pools_.textures.get(handle);
    if (!res || !res->owns_image) {
        return;
    }
    DeferredReleaseItem item{};
    item.retire_timelines = compute_retire_timelines();
    item.transfer_token = transfer_.latest_submitted_token();
    item.kind = DeferredReleaseItem::Kind::Texture;
    item.image = res->image;
    item.view = res->view;
    item.allocation = res->allocation;
    item.bindless_a = res->sampled_index;
    item.bindless_b = res->storage_index;
    pools_.deferred_releases.push_back(item);
    (void)pools_.textures.destroy(handle);
}

uint32_t VulkanDevice::texture_bindless_index(TextureHandle handle) const noexcept {
    std::scoped_lock lock(pools_.mutex);
    const auto* r = pools_.textures.get(handle);
    return r ? r->sampled_index : kInvalidBindlessIndex;
}

uint32_t VulkanDevice::texture_storage_index(TextureHandle handle) const noexcept {
    std::scoped_lock lock(pools_.mutex);
    const auto* r = pools_.textures.get(handle);
    return r ? r->storage_index : kInvalidBindlessIndex;
}

std::optional<TextureDesc> VulkanDevice::texture_desc(TextureHandle handle) const noexcept {
    std::scoped_lock lock(pools_.mutex);
    const auto* r = pools_.textures.get(handle);
    return r ? std::optional<TextureDesc>(r->desc) : std::nullopt;
}

core::Result<SamplerHandle> VulkanDevice::create_sampler(const SamplerDesc& desc) {
    auto sci = vk_init<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
    sci.magFilter = to_vk_filter(desc.mag_filter);
    sci.minFilter = to_vk_filter(desc.min_filter);
    sci.mipmapMode = to_vk_mip_mode(desc.mip_filter);
    sci.addressModeU = to_vk_address_mode(desc.address_u);
    sci.addressModeV = to_vk_address_mode(desc.address_v);
    sci.addressModeW = to_vk_address_mode(desc.address_w);
    sci.anisotropyEnable = desc.max_anisotropy > 1.0f ? VK_TRUE : VK_FALSE;
    sci.maxAnisotropy = std::clamp(desc.max_anisotropy, 1.0f, vk_.max_sampler_anisotropy);
    sci.compareEnable = desc.compare_enable ? VK_TRUE : VK_FALSE;
    sci.compareOp = to_vk_compare_op(desc.compare_op);
    sci.minLod = desc.min_lod;
    sci.maxLod = desc.max_lod;
    sci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;

    SamplerResource res{};
    res.desc = desc;
    const VkResult vr = vkCreateSampler(vk_.device, &sci, nullptr, &res.sampler);
    if (vr != VK_SUCCESS) {
        return make_vk_error(vr, "vkCreateSampler failed");
    }
    res.bindless_index = bindless_.register_sampler(res.sampler);
    if (res.bindless_index == kInvalidBindlessIndex) {
        vkDestroySampler(vk_.device, res.sampler, nullptr);
        return core::Error::make(core::ErrorCode::OutOfMemory,
                                 "Bindless sampler descriptor heap exhausted");
    }
    set_debug_name(vk_.device, VK_OBJECT_TYPE_SAMPLER, reinterpret_cast<uint64_t>(res.sampler),
                   desc.debug_name);

    std::scoped_lock lock(pools_.mutex);
    return pools_.samplers.emplace(std::move(res));
}

void VulkanDevice::destroy_sampler(SamplerHandle handle) {
    std::scoped_lock lock(pools_.mutex);
    SamplerResource* res = pools_.samplers.get(handle);
    if (!res) {
        return;
    }
    DeferredReleaseItem item{};
    item.retire_timelines = compute_retire_timelines();
    item.transfer_token = transfer_.latest_submitted_token();
    item.kind = DeferredReleaseItem::Kind::Sampler;
    item.sampler = res->sampler;
    item.bindless_a = res->bindless_index;
    pools_.deferred_releases.push_back(item);
    (void)pools_.samplers.destroy(handle);
}

uint32_t VulkanDevice::sampler_bindless_index(SamplerHandle handle) const noexcept {
    std::scoped_lock lock(pools_.mutex);
    const auto* r = pools_.samplers.get(handle);
    return r ? r->bindless_index : kInvalidBindlessIndex;
}

struct GraphicsPipelineState {
    std::vector<VkVertexInputBindingDescription> vbinds;
    std::vector<VkVertexInputAttributeDescription> vattrs;
    std::vector<VkFormat> color_fmts;
    std::vector<VkPipelineColorBlendAttachmentState> blend_atts;
    VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineVertexInputStateCreateInfo vi{};
    VkPipelineInputAssemblyStateCreateInfo ia{};
    VkPipelineViewportStateCreateInfo vp{};
    VkPipelineRasterizationStateCreateInfo rast{};
    VkPipelineMultisampleStateCreateInfo ms{};
    VkPipelineDepthStencilStateCreateInfo ds{};
    VkPipelineColorBlendStateCreateInfo cb{};
    VkPipelineDynamicStateCreateInfo dyn{};
    VkPipelineRenderingCreateInfo rend{};

    void populate(const GraphicsPipelineDesc& desc) {
        for (const auto& b : desc.vertex_bindings) {
            vbinds.push_back(
                {b.binding, b.stride,
                 b.per_instance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX});
        }
        for (const auto& a : desc.vertex_attributes) {
            vattrs.push_back({a.location, a.binding, to_vk_format(a.format), a.offset});
        }
        vi = vk_init<VkPipelineVertexInputStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
        vi.vertexBindingDescriptionCount = static_cast<uint32_t>(vbinds.size());
        vi.pVertexBindingDescriptions = vbinds.data();
        vi.vertexAttributeDescriptionCount = static_cast<uint32_t>(vattrs.size());
        vi.pVertexAttributeDescriptions = vattrs.data();

        ia = vk_init<VkPipelineInputAssemblyStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
        ia.topology = to_vk_topology(desc.topology);

        vp = vk_init<VkPipelineViewportStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
        vp.viewportCount = 1U;
        vp.scissorCount = 1U;

        rast = vk_init<VkPipelineRasterizationStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
        rast.polygonMode = VK_POLYGON_MODE_FILL;
        rast.cullMode = to_vk_cull_mode(desc.cull_mode);
        rast.frontFace = to_vk_front_face(desc.front_face);
        rast.lineWidth = 1.0f;

        ms = vk_init<VkPipelineMultisampleStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        ds = vk_init<VkPipelineDepthStencilStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
        ds.depthTestEnable = desc.depth_test ? VK_TRUE : VK_FALSE;
        ds.depthWriteEnable = desc.depth_write ? VK_TRUE : VK_FALSE;
        ds.depthCompareOp = to_vk_compare_op(desc.depth_compare);

        for (Format f : desc.color_formats) {
            color_fmts.push_back(to_vk_format(f));
            blend_atts.push_back(make_blend_attachment(desc.blend_mode));
        }
        cb = vk_init<VkPipelineColorBlendStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
        cb.attachmentCount = static_cast<uint32_t>(blend_atts.size());
        cb.pAttachments = blend_atts.data();

        dyn = vk_init<VkPipelineDynamicStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
        dyn.dynamicStateCount = 2U;
        dyn.pDynamicStates = dyn_states;

        rend = vk_init<VkPipelineRenderingCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
        rend.colorAttachmentCount = static_cast<uint32_t>(color_fmts.size());
        rend.pColorAttachmentFormats = color_fmts.data();
        rend.depthAttachmentFormat = to_vk_format(desc.depth_format);
    }
};

core::Result<PipelineHandle>
VulkanDevice::create_graphics_pipeline(const GraphicsPipelineDesc& desc) {
    if (desc.push_constant_size > kMaxPushConstantBytes) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Push constant size exceeds 128 bytes");
    }
    auto vs_mod = create_shader_module(vk_.device, desc.vertex_spirv);
    if (!vs_mod) {
        return vs_mod.error();
    }
    VkShaderModule fs_mod = VK_NULL_HANDLE;
    if (!desc.fragment_spirv.empty()) {
        auto fs_res = create_shader_module(vk_.device, desc.fragment_spirv);
        if (!fs_res) {
            vkDestroyShaderModule(vk_.device, vs_mod.value(), nullptr);
            return fs_res.error();
        }
        fs_mod = fs_res.value();
    }

    const std::string vs_entry(desc.vertex_entry);
    const std::string fs_entry(desc.fragment_entry);
    std::vector<VkPipelineShaderStageCreateInfo> stages;
    auto vs = vk_init<VkPipelineShaderStageCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
    vs.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vs.module = vs_mod.value();
    vs.pName = vs_entry.c_str();
    stages.push_back(vs);
    if (fs_mod != VK_NULL_HANDLE) {
        auto fs = vk_init<VkPipelineShaderStageCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
        fs.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        fs.module = fs_mod;
        fs.pName = fs_entry.c_str();
        stages.push_back(fs);
    }

    GraphicsPipelineState state;
    state.populate(desc);
    auto pci =
        vk_init<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    pci.pNext = &state.rend;
    pci.stageCount = static_cast<uint32_t>(stages.size());
    pci.pStages = stages.data();
    pci.pVertexInputState = &state.vi;
    pci.pInputAssemblyState = &state.ia;
    pci.pViewportState = &state.vp;
    pci.pRasterizationState = &state.rast;
    pci.pMultisampleState = &state.ms;
    pci.pDepthStencilState = &state.ds;
    pci.pColorBlendState = &state.cb;
    pci.pDynamicState = &state.dyn;
    pci.layout = bindless_.pipeline_layout();

    PipelineResource res{};
    res.bind_point = VK_PIPELINE_BIND_POINT_GRAPHICS;
    res.push_constant_size = desc.push_constant_size;
    const VkResult vr =
        vkCreateGraphicsPipelines(vk_.device, vk_.pipeline_cache, 1U, &pci, nullptr, &res.pipeline);
    vkDestroyShaderModule(vk_.device, vs_mod.value(), nullptr);
    if (fs_mod != VK_NULL_HANDLE) {
        vkDestroyShaderModule(vk_.device, fs_mod, nullptr);
    }
    if (vr != VK_SUCCESS) {
        return make_vk_error(vr, "vkCreateGraphicsPipelines failed");
    }
    set_debug_name(vk_.device, VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<uint64_t>(res.pipeline),
                   desc.debug_name);

    std::scoped_lock lock(pools_.mutex);
    return pools_.pipelines.emplace(std::move(res));
}

core::Result<PipelineHandle>
VulkanDevice::create_compute_pipeline(const ComputePipelineDesc& desc) {
    if (desc.push_constant_size > kMaxPushConstantBytes) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Push constant size exceeds 128 bytes");
    }
    auto cs_mod = create_shader_module(vk_.device, desc.compute_spirv);
    if (!cs_mod) {
        return cs_mod.error();
    }
    const std::string entry(desc.entry);
    auto pci = vk_init<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
    pci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pci.stage.module = cs_mod.value();
    pci.stage.pName = entry.c_str();
    pci.layout = bindless_.pipeline_layout();

    PipelineResource res{};
    res.bind_point = VK_PIPELINE_BIND_POINT_COMPUTE;
    res.push_constant_size = desc.push_constant_size;
    const VkResult vr =
        vkCreateComputePipelines(vk_.device, vk_.pipeline_cache, 1U, &pci, nullptr, &res.pipeline);
    vkDestroyShaderModule(vk_.device, cs_mod.value(), nullptr);
    if (vr != VK_SUCCESS) {
        return make_vk_error(vr, "vkCreateComputePipelines failed");
    }
    set_debug_name(vk_.device, VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<uint64_t>(res.pipeline),
                   desc.debug_name);

    std::scoped_lock lock(pools_.mutex);
    return pools_.pipelines.emplace(std::move(res));
}

void VulkanDevice::destroy_pipeline(PipelineHandle handle) {
    std::scoped_lock lock(pools_.mutex);
    PipelineResource* res = pools_.pipelines.get(handle);
    if (!res) {
        return;
    }
    DeferredReleaseItem item{};
    item.retire_timelines = compute_retire_timelines();
    item.transfer_token = transfer_.latest_submitted_token();
    item.kind = DeferredReleaseItem::Kind::Pipeline;
    item.pipeline = res->pipeline;
    pools_.deferred_releases.push_back(item);
    (void)pools_.pipelines.destroy(handle);
}

core::Result<QueryPoolHandle> VulkanDevice::create_query_pool(uint32_t query_count) {
    if (query_count == 0U) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "query_count must be > 0");
    }
    auto qci = vk_init<VkQueryPoolCreateInfo>(VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO);
    qci.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qci.queryCount = query_count;
    QueryPoolResource res{};
    res.count = query_count;
    const VkResult vr = vkCreateQueryPool(vk_.device, &qci, nullptr, &res.pool);
    if (vr != VK_SUCCESS) {
        return make_vk_error(vr, "vkCreateQueryPool failed");
    }
    std::scoped_lock lock(pools_.mutex);
    return pools_.query_pools.emplace(std::move(res));
}

void VulkanDevice::destroy_query_pool(QueryPoolHandle handle) {
    std::scoped_lock lock(pools_.mutex);
    QueryPoolResource* res = pools_.query_pools.get(handle);
    if (!res) {
        return;
    }
    DeferredReleaseItem item{};
    item.retire_timelines = compute_retire_timelines();
    item.transfer_token = transfer_.latest_submitted_token();
    item.kind = DeferredReleaseItem::Kind::QueryPool;
    item.query_pool = res->pool;
    pools_.deferred_releases.push_back(item);
    (void)pools_.query_pools.destroy(handle);
}

core::Result<void> VulkanDevice::resolve_query_pool_ns(QueryPoolHandle handle, uint32_t first,
                                                       uint32_t count, std::span<uint64_t> out_ns) {
    VkQueryPool pool = VK_NULL_HANDLE;
    {
        std::scoped_lock lock(pools_.mutex);
        const auto* qp = pools_.query_pools.get(handle);
        if (!qp || first > qp->count || count > qp->count - first || out_ns.size() < count) {
            return core::Error::make(core::ErrorCode::OutOfRange, "Invalid query pool resolve");
        }
        pool = qp->pool;
    }
    if (count == 0U) {
        return core::Result<void>::success();
    }
    std::vector<uint64_t> raw(count, 0U);
    const VkResult vr = vkGetQueryPoolResults(
        vk_.device, pool, first, count, raw.size() * sizeof(uint64_t), raw.data(), sizeof(uint64_t),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    if (vr != VK_SUCCESS) {
        return make_vk_error(vr, "vkGetQueryPoolResults failed");
    }
    const double period = static_cast<double>(caps_.timestamp_period_ns);
    for (uint32_t i = 0U; i < count; ++i) {
        out_ns[i] = static_cast<uint64_t>(static_cast<double>(raw[i]) * period);
    }
    return core::Result<void>::success();
}

} // namespace astral::rhi::vk
