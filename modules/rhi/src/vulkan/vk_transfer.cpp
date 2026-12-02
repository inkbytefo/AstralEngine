#include "vulkan/vk_transfer.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace astral::rhi::vk {

TransferEngine::~TransferEngine() {
    destroy();
}

core::Result<void> TransferEngine::init(VkDevice device, VmaAllocator allocator,
                                        VkQueue graphics_queue, uint32_t graphics_family,
                                        std::mutex* queue_mutex, uint64_t ring_bytes) {
    device_ = device;
    allocator_ = allocator;
    queue_ = graphics_queue;
    queue_mutex_ = queue_mutex;
    ring_bytes_ = std::max<uint64_t>(ring_bytes, 64U * 1024U);

    auto type_info =
        vk_init<VkSemaphoreTypeCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO);
    type_info.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type_info.initialValue = 0U;
    auto sem_info = vk_init<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
    sem_info.pNext = &type_info;
    VkResult res = vkCreateSemaphore(device_, &sem_info, nullptr, &timeline_sem_);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "Failed to create transfer timeline semaphore");
    }

    for (uint32_t i = 0U; i < kFramesInFlight; ++i) {
        auto pool_info =
            vk_init<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool_info.queueFamilyIndex = graphics_family;
        res = vkCreateCommandPool(device_, &pool_info, nullptr, &slots_[i].pool);
        if (res != VK_SUCCESS) {
            destroy();
            return make_vk_error(res, "Failed to create transfer command pool");
        }

        auto alloc_info =
            vk_init<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        alloc_info.commandPool = slots_[i].pool;
        alloc_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc_info.commandBufferCount = 1U;
        res = vkAllocateCommandBuffers(device_, &alloc_info, &slots_[i].cmd);
        if (res != VK_SUCCESS) {
            destroy();
            return make_vk_error(res, "Failed to allocate transfer command buffer");
        }

        auto bci = vk_init<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        bci.size = ring_bytes_;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo vaci{};
        vaci.usage = VMA_MEMORY_USAGE_AUTO;
        vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                     VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo vinfo{};
        res = vmaCreateBuffer(allocator_, &bci, &vaci, &slots_[i].staging_buf,
                              &slots_[i].staging_alloc, &vinfo);
        if (res != VK_SUCCESS) {
            destroy();
            return make_vk_error(res, "Failed to create transfer staging ring buffer");
        }
        slots_[i].mapped = static_cast<uint8_t*>(vinfo.pMappedData);
    }
    return core::Result<void>::success();
}

void TransferEngine::destroy() noexcept {
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    const uint64_t submitted = last_submitted_token_.load(std::memory_order_acquire);
    if (timeline_sem_ != VK_NULL_HANDLE && submitted > 0U) {
        wait(SyncToken{submitted});
    }
    for (auto& ov : overflows_) {
        if (ov.buffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(allocator_, ov.buffer, ov.allocation);
        }
    }
    overflows_.clear();
    for (auto& s : slots_) {
        if (s.staging_buf != VK_NULL_HANDLE) {
            vmaDestroyBuffer(allocator_, s.staging_buf, s.staging_alloc);
            s.staging_buf = VK_NULL_HANDLE;
            s.staging_alloc = VK_NULL_HANDLE;
            s.mapped = nullptr;
        }
        if (s.pool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device_, s.pool, nullptr);
            s.pool = VK_NULL_HANDLE;
            s.cmd = VK_NULL_HANDLE;
        }
    }
    if (timeline_sem_ != VK_NULL_HANDLE) {
        vkDestroySemaphore(device_, timeline_sem_, nullptr);
        timeline_sem_ = VK_NULL_HANDLE;
    }
    device_ = VK_NULL_HANDLE;
    allocator_ = VK_NULL_HANDLE;
}

core::Result<uint32_t> TransferEngine::acquire_slot() {
    const uint32_t idx = next_slot_ % kFramesInFlight;
    ++next_slot_;
    RingSlot& slot = slots_[idx];
    if (slot.last_token > 0U && !is_complete(SyncToken{slot.last_token})) {
        wait(SyncToken{slot.last_token});
    }
    reap_completed();
    const VkResult res = vkResetCommandPool(device_, slot.pool, 0U);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkResetCommandPool failed in TransferEngine");
    }
    return idx;
}

core::Result<VkBuffer> TransferEngine::prepare_staging(uint32_t slot_idx,
                                                       std::span<const uint8_t> data,
                                                       uint64_t retire_token) {
    if (data.size() <= ring_bytes_) {
        RingSlot& slot = slots_[slot_idx];
        std::memcpy(slot.mapped, data.data(), data.size());
        (void)vmaFlushAllocation(allocator_, slot.staging_alloc, 0U, data.size());
        return slot.staging_buf;
    }
    auto bci = vk_init<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    bci.size = data.size();
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo vaci{};
    vaci.usage = VMA_MEMORY_USAGE_AUTO;
    vaci.flags =
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    OverflowBuffer ov{};
    ov.retire_token = retire_token;
    VmaAllocationInfo vinfo{};
    const VkResult res =
        vmaCreateBuffer(allocator_, &bci, &vaci, &ov.buffer, &ov.allocation, &vinfo);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "Failed to allocate overflow staging buffer");
    }
    std::memcpy(vinfo.pMappedData, data.data(), data.size());
    (void)vmaFlushAllocation(allocator_, ov.allocation, 0U, data.size());
    overflows_.push_back(ov);
    return ov.buffer;
}

core::Result<SyncToken> TransferEngine::submit_slot(uint32_t slot_idx, uint64_t token) {
    RingSlot& slot = slots_[slot_idx];
    VkResult res = vkEndCommandBuffer(slot.cmd);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkEndCommandBuffer failed in TransferEngine");
    }

    auto cmd_info =
        vk_init<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
    cmd_info.commandBuffer = slot.cmd;

    auto sig_info = vk_init<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    sig_info.semaphore = timeline_sem_;
    sig_info.value = token;
    sig_info.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    auto submit = vk_init<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    submit.commandBufferInfoCount = 1U;
    submit.pCommandBufferInfos = &cmd_info;
    submit.signalSemaphoreInfoCount = 1U;
    submit.pSignalSemaphoreInfos = &sig_info;

    {
        std::scoped_lock qlock(*queue_mutex_);
        res = vkQueueSubmit2(queue_, 1U, &submit, VK_NULL_HANDLE);
    }
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkQueueSubmit2 failed in TransferEngine");
    }
    slot.last_token = token;
    last_submitted_token_.store(token, std::memory_order_release);
    return SyncToken{token};
}

core::Result<SyncToken> TransferEngine::upload_buffer(const BufferResource& dst,
                                                      uint64_t dst_offset,
                                                      std::span<const uint8_t> data) {
    if (data.empty()) {
        return latest_submitted_token();
    }
    if (dst_offset > dst.desc.size || data.size() > dst.desc.size - dst_offset) {
        return core::Error::make(core::ErrorCode::OutOfRange, "Buffer upload exceeds buffer size");
    }
    // UMA / host-mapped fast path: write directly with zero staging copy!
    if (dst.mapped_ptr != nullptr) {
        std::memcpy(static_cast<uint8_t*>(dst.mapped_ptr) + dst_offset, data.data(), data.size());
        (void)vmaFlushAllocation(allocator_, dst.allocation, dst_offset, data.size());
        uint64_t completed = 0U;
        (void)vkGetSemaphoreCounterValue(device_, timeline_sem_, &completed);
        return SyncToken{completed};
    }

    std::scoped_lock lock(mutex_);
    auto slot_res = acquire_slot();
    if (!slot_res) {
        return slot_res.error();
    }
    const uint32_t slot_idx = slot_res.value();
    const uint64_t token = ++next_token_;
    auto stage_res = prepare_staging(slot_idx, data, token);
    if (!stage_res) {
        return stage_res.error();
    }

    VkCommandBuffer cmd = slots_[slot_idx].cmd;
    auto bi = vk_init<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (const VkResult r = vkBeginCommandBuffer(cmd, &bi); r != VK_SUCCESS) {
        return make_vk_error(r, "vkBeginCommandBuffer failed");
    }

    VkBufferCopy region{0U, dst_offset, data.size()};
    vkCmdCopyBuffer(cmd, stage_res.value(), dst.buffer, 1U, &region);

    auto barrier = vk_init<VkBufferMemoryBarrier2>(VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2);
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = dst.buffer;
    barrier.offset = dst_offset;
    barrier.size = data.size();

    auto dep = vk_init<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    dep.bufferMemoryBarrierCount = 1U;
    dep.pBufferMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dep);

    return submit_slot(slot_idx, token);
}

core::Result<SyncToken> TransferEngine::upload_texture(const TextureResource& dst,
                                                       std::span<const uint8_t> pixels,
                                                       const BufferTextureCopy& region,
                                                       BarrierLayout final_layout) {
    if (pixels.empty()) {
        return latest_submitted_token();
    }
    if (region.mip_level >= std::max(dst.desc.mip_levels, 1U) ||
        region.array_layer >= std::max(dst.desc.array_layers, 1U)) {
        return core::Error::make(core::ErrorCode::OutOfRange,
                                 "Texture upload mip_level or array_layer out of range");
    }
    const uint32_t copy_w = region.width > 0U ? region.width : dst.desc.width;
    const uint32_t copy_h = region.height > 0U ? region.height : dst.desc.height;
    const uint32_t copy_d = std::max(region.depth, 1U);
    const uint32_t bpp = format_bytes_per_pixel(dst.desc.format);
    if (bpp > 0U) {
        constexpr uint64_t kMaxU64 = std::numeric_limits<uint64_t>::max();
        const uint64_t wh = static_cast<uint64_t>(copy_w) * static_cast<uint64_t>(copy_h);
        if (wh > kMaxU64 / copy_d || (wh * copy_d) > kMaxU64 / bpp ||
            pixels.size() < wh * copy_d * bpp) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Texture upload pixel span smaller than region");
        }
    }
    std::scoped_lock lock(mutex_);
    auto slot_res = acquire_slot();
    if (!slot_res) {
        return slot_res.error();
    }
    const uint32_t slot_idx = slot_res.value();
    const uint64_t token = ++next_token_;
    auto stage_res = prepare_staging(slot_idx, pixels, token);
    if (!stage_res) {
        return stage_res.error();
    }

    VkCommandBuffer cmd = slots_[slot_idx].cmd;
    auto bi = vk_init<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (const VkResult r = vkBeginCommandBuffer(cmd, &bi); r != VK_SUCCESS) {
        return make_vk_error(r, "vkBeginCommandBuffer failed");
    }

    const VkImageAspectFlags barrier_aspect = to_vk_aspect(dst.desc.format);
    const VkImageAspectFlags copy_aspect = to_vk_copy_aspect(dst.desc.format);
    auto to_dst = vk_init<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    to_dst.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
    to_dst.srcAccessMask = VK_ACCESS_2_NONE;
    to_dst.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    to_dst.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.image = dst.image;
    to_dst.subresourceRange = {barrier_aspect, region.mip_level, 1U, region.array_layer, 1U};

    auto dep1 = vk_init<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    dep1.imageMemoryBarrierCount = 1U;
    dep1.pImageMemoryBarriers = &to_dst;
    vkCmdPipelineBarrier2(cmd, &dep1);

    VkBufferImageCopy copy{};
    copy.bufferOffset = 0U;
    copy.imageSubresource = {copy_aspect, region.mip_level, region.array_layer, 1U};
    copy.imageExtent = {copy_w, copy_h, copy_d};
    vkCmdCopyBufferToImage(cmd, stage_res.value(), dst.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1U, &copy);

    auto to_final = vk_init<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    to_final.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    to_final.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    to_final.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    to_final.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT;
    to_final.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_final.newLayout = to_vk_layout(final_layout);
    to_final.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_final.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_final.image = dst.image;
    to_final.subresourceRange = {barrier_aspect, region.mip_level, 1U, region.array_layer, 1U};

    auto dep2 = vk_init<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    dep2.imageMemoryBarrierCount = 1U;
    dep2.pImageMemoryBarriers = &to_final;
    vkCmdPipelineBarrier2(cmd, &dep2);

    return submit_slot(slot_idx, token);
}

bool TransferEngine::is_complete(SyncToken token) const noexcept {
    if (!token.is_valid() || device_ == VK_NULL_HANDLE || timeline_sem_ == VK_NULL_HANDLE) {
        return true;
    }
    uint64_t current = 0U;
    if (vkGetSemaphoreCounterValue(device_, timeline_sem_, &current) != VK_SUCCESS) {
        return false;
    }
    return current >= token.value;
}

void TransferEngine::wait(SyncToken token) const noexcept {
    if (!token.is_valid() || device_ == VK_NULL_HANDLE || timeline_sem_ == VK_NULL_HANDLE) {
        return;
    }
    auto info = vk_init<VkSemaphoreWaitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO);
    info.semaphoreCount = 1U;
    info.pSemaphores = &timeline_sem_;
    info.pValues = &token.value;
    (void)vkWaitSemaphores(device_, &info, std::numeric_limits<uint64_t>::max());
}

void TransferEngine::reap_completed() {
    if (overflows_.empty() || device_ == VK_NULL_HANDLE) {
        return;
    }
    uint64_t completed = 0U;
    if (vkGetSemaphoreCounterValue(device_, timeline_sem_, &completed) != VK_SUCCESS) {
        return;
    }
    auto it = overflows_.begin();
    while (it != overflows_.end()) {
        if (it->retire_token <= completed) {
            vmaDestroyBuffer(allocator_, it->buffer, it->allocation);
            it = overflows_.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace astral::rhi::vk
