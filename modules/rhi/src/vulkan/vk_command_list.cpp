#include "vulkan/vk_command_list.hpp"

#include <algorithm>
#include <string>

namespace astral::rhi::vk {

void VulkanCommandList::begin(VkCommandBuffer cmd, QueueType queue,
                              const ResourceLookup& lookup) noexcept {
    cmd_ = cmd;
    queue_ = queue;
    lookup_ = &lookup;
    recording_ = true;
    in_rendering_ = false;
    graphics_bindless_bound_ = false;
    compute_bindless_bound_ = false;
    pending_buf_barriers_.clear();
    pending_img_barriers_.clear();
}

void VulkanCommandList::end() noexcept {
    if (!recording_) {
        return;
    }
    if (in_rendering_) {
        vkCmdEndRendering(cmd_);
        in_rendering_ = false;
    }
    flush_barriers();
    recording_ = false;
}

void VulkanCommandList::flush_barriers() noexcept {
    if (!recording_ || in_rendering_ ||
        (pending_buf_barriers_.empty() && pending_img_barriers_.empty())) {
        return;
    }
    auto dep = vk_init<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    dep.bufferMemoryBarrierCount = static_cast<uint32_t>(pending_buf_barriers_.size());
    dep.pBufferMemoryBarriers = pending_buf_barriers_.data();
    dep.imageMemoryBarrierCount = static_cast<uint32_t>(pending_img_barriers_.size());
    dep.pImageMemoryBarriers = pending_img_barriers_.data();
    vkCmdPipelineBarrier2(cmd_, &dep);
    pending_buf_barriers_.clear();
    pending_img_barriers_.clear();
}

void VulkanCommandList::begin_debug_label(std::string_view label, math::Vec4 color) {
    if (!recording_ || !vkCmdBeginDebugUtilsLabelEXT || label.empty()) {
        return;
    }
    std::string zlabel(label);
    auto info = vk_init<VkDebugUtilsLabelEXT>(VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT);
    info.pLabelName = zlabel.c_str();
    info.color[0] = color.x;
    info.color[1] = color.y;
    info.color[2] = color.z;
    info.color[3] = color.w;
    vkCmdBeginDebugUtilsLabelEXT(cmd_, &info);
}

void VulkanCommandList::end_debug_label() {
    if (recording_ && vkCmdEndDebugUtilsLabelEXT) {
        vkCmdEndDebugUtilsLabelEXT(cmd_);
    }
}

void VulkanCommandList::barrier(std::span<const BufferBarrier> buffer_barriers,
                                std::span<const TextureBarrier> texture_barriers) {
    if (!recording_ || !lookup_) {
        return;
    }
    for (const BufferBarrier& b : buffer_barriers) {
        const auto res = lookup_->find_buffer(b.buffer);
        if (!res) {
            continue;
        }
        auto vk_b = vk_init<VkBufferMemoryBarrier2>(VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2);
        vk_b.srcStageMask = to_vk_stage2(b.src_sync);
        vk_b.srcAccessMask = to_vk_access2(b.src_access);
        vk_b.dstStageMask = to_vk_stage2(b.dst_sync);
        vk_b.dstAccessMask = to_vk_access2(b.dst_access);
        vk_b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        vk_b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        vk_b.buffer = res->buffer;
        vk_b.offset = b.offset;
        vk_b.size = b.size == 0U ? VK_WHOLE_SIZE : b.size;
        pending_buf_barriers_.push_back(vk_b);
    }
    for (const TextureBarrier& t : texture_barriers) {
        const auto res = lookup_->find_texture(t.texture);
        if (!res) {
            continue;
        }
        auto vk_i = vk_init<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
        vk_i.srcStageMask = to_vk_stage2(t.src_sync);
        vk_i.srcAccessMask = to_vk_access2(t.src_access);
        vk_i.dstStageMask = to_vk_stage2(t.dst_sync);
        vk_i.dstAccessMask = to_vk_access2(t.dst_access);
        vk_i.oldLayout = to_vk_layout(t.old_layout);
        vk_i.newLayout = to_vk_layout(t.new_layout);
        vk_i.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        vk_i.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        vk_i.image = res->image;
        vk_i.subresourceRange.aspectMask = to_vk_aspect(res->format);
        vk_i.subresourceRange.baseMipLevel = t.base_mip;
        vk_i.subresourceRange.levelCount =
            t.mip_count == 0U ? VK_REMAINING_MIP_LEVELS : t.mip_count;
        vk_i.subresourceRange.baseArrayLayer = t.base_layer;
        vk_i.subresourceRange.layerCount =
            t.layer_count == 0U ? VK_REMAINING_ARRAY_LAYERS : t.layer_count;
        pending_img_barriers_.push_back(vk_i);
    }
}

void VulkanCommandList::begin_rendering(const RenderingInfo& info) {
    if (!recording_ || !lookup_ || in_rendering_) {
        return;
    }
    flush_barriers();

    std::vector<VkRenderingAttachmentInfo> color_atts;
    color_atts.reserve(info.color_attachments.size());
    for (const ColorAttachmentDesc& c : info.color_attachments) {
        const auto tex = lookup_->find_texture(c.texture);
        if (!tex) {
            continue;
        }
        auto att = vk_init<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
        att.imageView = tex->view;
        att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att.loadOp = to_vk_load_op(c.load_op);
        att.storeOp = to_vk_store_op(c.store_op);
        att.clearValue.color.float32[0] = c.clear_color.x;
        att.clearValue.color.float32[1] = c.clear_color.y;
        att.clearValue.color.float32[2] = c.clear_color.z;
        att.clearValue.color.float32[3] = c.clear_color.w;
        color_atts.push_back(att);
    }

    auto depth_att =
        vk_init<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
    bool has_depth = false;
    if (info.depth_attachment.texture.is_valid()) {
        if (const auto dtex = lookup_->find_texture(info.depth_attachment.texture)) {
            depth_att.imageView = dtex->view;
            depth_att.imageLayout = info.depth_attachment.read_only
                                        ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                        : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            depth_att.loadOp = to_vk_load_op(info.depth_attachment.load_op);
            depth_att.storeOp = to_vk_store_op(info.depth_attachment.store_op);
            depth_att.clearValue.depthStencil.depth = info.depth_attachment.clear_depth;
            depth_att.clearValue.depthStencil.stencil = info.depth_attachment.clear_stencil;
            has_depth = true;
        }
    }

    auto vk_info = vk_init<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
    vk_info.renderArea.offset = {0, 0};
    vk_info.renderArea.extent = {info.width, info.height};
    vk_info.layerCount = 1U;
    vk_info.colorAttachmentCount = static_cast<uint32_t>(color_atts.size());
    vk_info.pColorAttachments = color_atts.data();
    vk_info.pDepthAttachment = has_depth ? &depth_att : nullptr;

    vkCmdBeginRendering(cmd_, &vk_info);
    in_rendering_ = true;
}

void VulkanCommandList::end_rendering() {
    if (recording_ && in_rendering_) {
        vkCmdEndRendering(cmd_);
        in_rendering_ = false;
    }
}

void VulkanCommandList::set_viewport(const Viewport& viewport) {
    if (!recording_) {
        return;
    }
    VkViewport vp{};
    vp.x = viewport.x;
    vp.y = viewport.y;
    vp.width = viewport.width;
    vp.height = viewport.height;
    vp.minDepth = viewport.min_depth;
    vp.maxDepth = viewport.max_depth;
    vkCmdSetViewport(cmd_, 0U, 1U, &vp);
}

void VulkanCommandList::set_scissor(const Scissor& scissor) {
    if (!recording_) {
        return;
    }
    VkRect2D rect{};
    rect.offset = {scissor.x, scissor.y};
    rect.extent = {scissor.width, scissor.height};
    vkCmdSetScissor(cmd_, 0U, 1U, &rect);
}

void VulkanCommandList::bind_pipeline(PipelineHandle pipeline) {
    if (!recording_ || !lookup_) {
        return;
    }
    const auto p = lookup_->find_pipeline(pipeline);
    if (!p) {
        return;
    }
    vkCmdBindPipeline(cmd_, p->bind_point, p->pipeline);
    if (lookup_->bindless) {
        if (p->bind_point == VK_PIPELINE_BIND_POINT_GRAPHICS && !graphics_bindless_bound_) {
            lookup_->bindless->bind(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS);
            graphics_bindless_bound_ = true;
        } else if (p->bind_point == VK_PIPELINE_BIND_POINT_COMPUTE && !compute_bindless_bound_) {
            lookup_->bindless->bind(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE);
            compute_bindless_bound_ = true;
        }
    }
}

void VulkanCommandList::push_constants(ShaderStage, uint32_t offset,
                                       std::span<const uint8_t> data) {
    if (!recording_ || !lookup_ || !lookup_->bindless || data.empty() ||
        offset > kMaxPushConstantBytes || data.size() > kMaxPushConstantBytes - offset) {
        return;
    }
    vkCmdPushConstants(cmd_, lookup_->bindless->pipeline_layout(), VK_SHADER_STAGE_ALL, offset,
                       static_cast<uint32_t>(data.size()), data.data());
}

void VulkanCommandList::bind_vertex_buffer(uint32_t slot, BufferHandle buffer, uint64_t offset) {
    if (!recording_ || !lookup_) {
        return;
    }
    if (const auto b = lookup_->find_buffer(buffer)) {
        const VkDeviceSize vk_off = offset;
        vkCmdBindVertexBuffers(cmd_, slot, 1U, &b->buffer, &vk_off);
    }
}

void VulkanCommandList::bind_index_buffer(BufferHandle buffer, bool is_uint32, uint64_t offset) {
    if (!recording_ || !lookup_) {
        return;
    }
    if (const auto b = lookup_->find_buffer(buffer)) {
        vkCmdBindIndexBuffer(cmd_, b->buffer, offset,
                             is_uint32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
    }
}

void VulkanCommandList::draw(uint32_t vertex_count, uint32_t instance_count, uint32_t first_vertex,
                             uint32_t first_instance) {
    if (recording_ && in_rendering_) {
        vkCmdDraw(cmd_, vertex_count, instance_count, first_vertex, first_instance);
    }
}

void VulkanCommandList::draw_indexed(uint32_t index_count, uint32_t instance_count,
                                     uint32_t first_index, int32_t vertex_offset,
                                     uint32_t first_instance) {
    if (recording_ && in_rendering_) {
        vkCmdDrawIndexed(cmd_, index_count, instance_count, first_index, vertex_offset,
                         first_instance);
    }
}

void VulkanCommandList::dispatch(uint32_t group_x, uint32_t group_y, uint32_t group_z) {
    if (!recording_ || in_rendering_) {
        return;
    }
    flush_barriers();
    vkCmdDispatch(cmd_, group_x, group_y, group_z);
}

void VulkanCommandList::copy_buffer(BufferHandle src, uint64_t src_offset, BufferHandle dst,
                                    uint64_t dst_offset, uint64_t bytes) {
    if (!recording_ || !lookup_ || in_rendering_ || bytes == 0U) {
        return;
    }
    const auto sb = lookup_->find_buffer(src);
    const auto db = lookup_->find_buffer(dst);
    if (!sb || !db) {
        return;
    }
    flush_barriers();
    VkBufferCopy region{src_offset, dst_offset, bytes};
    vkCmdCopyBuffer(cmd_, sb->buffer, db->buffer, 1U, &region);
}

void VulkanCommandList::copy_buffer_to_texture(BufferHandle src, TextureHandle dst,
                                               const BufferTextureCopy& region) {
    if (!recording_ || !lookup_ || in_rendering_) {
        return;
    }
    const auto sb = lookup_->find_buffer(src);
    const auto dt = lookup_->find_texture(dst);
    if (!sb || !dt) {
        return;
    }
    flush_barriers();
    VkBufferImageCopy copy{};
    copy.bufferOffset = region.buffer_offset;
    copy.imageSubresource.aspectMask = to_vk_copy_aspect(dt->format);
    copy.imageSubresource.mipLevel = region.mip_level;
    copy.imageSubresource.baseArrayLayer = region.array_layer;
    copy.imageSubresource.layerCount = 1U;
    copy.imageExtent = {region.width > 0U ? region.width : dt->width,
                        region.height > 0U ? region.height : dt->height,
                        std::max(region.depth, 1U)};
    vkCmdCopyBufferToImage(cmd_, sb->buffer, dt->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1U,
                           &copy);
}

void VulkanCommandList::copy_texture_to_buffer(TextureHandle src, BufferHandle dst,
                                               const BufferTextureCopy& region) {
    if (!recording_ || !lookup_ || in_rendering_) {
        return;
    }
    const auto st = lookup_->find_texture(src);
    const auto db = lookup_->find_buffer(dst);
    if (!st || !db) {
        return;
    }
    flush_barriers();
    VkBufferImageCopy copy{};
    copy.bufferOffset = region.buffer_offset;
    copy.imageSubresource.aspectMask = to_vk_copy_aspect(st->format);
    copy.imageSubresource.mipLevel = region.mip_level;
    copy.imageSubresource.baseArrayLayer = region.array_layer;
    copy.imageSubresource.layerCount = 1U;
    copy.imageExtent = {region.width > 0U ? region.width : st->width,
                        region.height > 0U ? region.height : st->height,
                        std::max(region.depth, 1U)};
    vkCmdCopyImageToBuffer(cmd_, st->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, db->buffer, 1U,
                           &copy);
}

void VulkanCommandList::blit_texture(TextureHandle src, TextureHandle dst, Filter filter) {
    if (!recording_ || !lookup_ || in_rendering_) {
        return;
    }
    const auto st = lookup_->find_texture(src);
    const auto dt = lookup_->find_texture(dst);
    if (!st || !dt) {
        return;
    }
    flush_barriers();
    VkImageBlit region{};
    region.srcSubresource = {to_vk_copy_aspect(st->format), 0U, 0U, 1U};
    region.srcOffsets[1] = {static_cast<int32_t>(st->width), static_cast<int32_t>(st->height),
                            static_cast<int32_t>(std::max(st->depth, 1U))};
    region.dstSubresource = {to_vk_copy_aspect(dt->format), 0U, 0U, 1U};
    region.dstOffsets[1] = {static_cast<int32_t>(dt->width), static_cast<int32_t>(dt->height),
                            static_cast<int32_t>(std::max(dt->depth, 1U))};
    vkCmdBlitImage(cmd_, st->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dt->image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1U, &region, to_vk_filter(filter));
}

void VulkanCommandList::reset_query_pool(QueryPoolHandle pool, uint32_t first, uint32_t count) {
    if (!recording_ || !lookup_ || in_rendering_) {
        return;
    }
    if (const auto p = lookup_->find_query_pool(pool)) {
        if (first <= p->count && count <= p->count - first) {
            vkCmdResetQueryPool(cmd_, p->pool, first, count);
        }
    }
}

void VulkanCommandList::write_timestamp(QueryPoolHandle pool, uint32_t index, BarrierSync stage) {
    if (!recording_ || !lookup_) {
        return;
    }
    if (const auto p = lookup_->find_query_pool(pool); p && index < p->count) {
        vkCmdWriteTimestamp2(cmd_, to_vk_stage2(stage), p->pool, index);
    }
}

} // namespace astral::rhi::vk
