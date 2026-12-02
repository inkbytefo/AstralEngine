#include "vulkan/vk_device.hpp"
#include "vulkan/vk_swapchain.hpp"

#include <algorithm>
#include <fstream>
#include <limits>
#include <vector>

namespace astral::rhi::vk {

std::array<uint64_t, kQueueTypeCount> VulkanDevice::completed_timeline_values() const noexcept {
    std::array<uint64_t, kQueueTypeCount> vals{};
    for (uint32_t q = 0U; q < kQueueTypeCount; ++q) {
        if (frames_.timeline_sems[q] != VK_NULL_HANDLE) {
            (void)vkGetSemaphoreCounterValue(vk_.device, frames_.timeline_sems[q], &vals[q]);
        }
    }
    return vals;
}

std::array<uint64_t, kQueueTypeCount> VulkanDevice::compute_retire_timelines() const noexcept {
    std::array<uint64_t, kQueueTypeCount> out{};
    for (uint32_t q = 0U; q < kQueueTypeCount; ++q) {
        const uint64_t latest = frames_.next_timelines[q].load(std::memory_order_acquire);
        const uint32_t active = frames_.active_cmd_lists[q].load(std::memory_order_acquire);
        out[q] = latest + static_cast<uint64_t>(active);
    }
    return out;
}

uint32_t VulkanDevice::queue_family_for(QueueType q) const noexcept {
    switch (q) {
    case QueueType::Graphics:
        return queues_.graphics_family;
    case QueueType::Compute:
        return queues_.compute_family;
    case QueueType::Transfer:
        return queues_.transfer_family;
    }
    return queues_.graphics_family;
}

VkQueue VulkanDevice::vk_queue_for(QueueType q) const noexcept {
    switch (q) {
    case QueueType::Graphics:
        return queues_.graphics;
    case QueueType::Compute:
        return queues_.compute;
    case QueueType::Transfer:
        return queues_.transfer;
    }
    return queues_.graphics;
}

std::mutex& VulkanDevice::queue_mutex_for(QueueType q) noexcept {
    const uint32_t fam = queue_family_for(q);
    if (fam == queues_.graphics_family) {
        return queues_.graphics_mutex;
    }
    if (fam == queues_.compute_family) {
        return queues_.compute_mutex;
    }
    return queues_.transfer_mutex;
}

void VulkanDevice::clear_swapchain_pending_sems(const SwapchainResource& sc) noexcept {
    if (std::find(sc.acquire_semaphores.begin(), sc.acquire_semaphores.end(),
                  frames_.pending_wait_sem) != sc.acquire_semaphores.end()) {
        frames_.pending_wait_sem = VK_NULL_HANDLE;
    }
    if (std::find(sc.render_done_semaphores.begin(), sc.render_done_semaphores.end(),
                  frames_.pending_signal_sem) != sc.render_done_semaphores.end()) {
        frames_.pending_signal_sem = VK_NULL_HANDLE;
    }
}

VramBudget VulkanDevice::vram_budget() const noexcept {
    VramBudget out{};
    if (vk_.allocator == VK_NULL_HANDLE) {
        return out;
    }
    VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(vk_.allocator, budgets);
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(vk_.physical_device, &mp);
    for (uint32_t i = 0U; i < mp.memoryHeapCount; ++i) {
        if ((mp.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0U) {
            out.usage_bytes += budgets[i].usage;
            out.budget_bytes += budgets[i].budget;
        }
    }
    return out;
}

core::Result<SwapchainHandle>
VulkanDevice::create_swapchain(uint32_t width, uint32_t height, bool vsync,
                               const SurfaceFactoryFn& surface_factory) {
    if (headless_ || !surface_factory) {
        return core::Error::make(core::ErrorCode::Unsupported,
                                 "Swapchain creation requires non-headless device and factory");
    }
    auto surf_res = surface_factory(vk_.instance);
    if (!surf_res) {
        return surf_res.error();
    }
    SwapchainResource sc{};
    sc.surface = reinterpret_cast<VkSurfaceKHR>(static_cast<uintptr_t>(surf_res.value()));
    sc.width = std::max(width, 1U);
    sc.height = std::max(height, 1U);
    sc.vsync = vsync;

    std::scoped_lock lock(pools_.mutex);
    if (auto r = create_swapchain_images(vk_.physical_device, vk_.device, sc, pools_.textures);
        !r) {
        vkDestroySurfaceKHR(vk_.instance, sc.surface, nullptr);
        return r.error();
    }
    return pools_.swapchains.emplace(std::move(sc));
}

core::Result<void> VulkanDevice::resize_swapchain(SwapchainHandle handle, uint32_t width,
                                                  uint32_t height) {
    wait_idle();
    std::scoped_lock lock(pools_.mutex);
    auto* sc = pools_.swapchains.get(handle);
    if (!sc) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid swapchain handle");
    }
    clear_swapchain_pending_sems(*sc);
    destroy_swapchain_images(vk_.device, *sc, pools_.textures);
    sc->width = std::max(width, 1U);
    sc->height = std::max(height, 1U);
    return create_swapchain_images(vk_.physical_device, vk_.device, *sc, pools_.textures);
}

void VulkanDevice::destroy_swapchain(SwapchainHandle handle) {
    wait_idle();
    std::scoped_lock lock(pools_.mutex);
    if (auto* sc = pools_.swapchains.get(handle)) {
        clear_swapchain_pending_sems(*sc);
        destroy_swapchain_images(vk_.device, *sc, pools_.textures);
        if (sc->surface != VK_NULL_HANDLE) {
            vkDestroySurfaceKHR(vk_.instance, sc->surface, nullptr);
        }
    }
    (void)pools_.swapchains.destroy(handle);
}

core::Result<TextureHandle> VulkanDevice::acquire_next_image(SwapchainHandle handle,
                                                             uint32_t& out_image_index) {
    std::scoped_lock lock(pools_.mutex);
    auto* sc = pools_.swapchains.get(handle);
    if (!sc || sc->swapchain == VK_NULL_HANDLE || sc->acquire_semaphores.empty()) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid swapchain handle");
    }
    const uint32_t slot = sc->sync_cursor % static_cast<uint32_t>(sc->acquire_semaphores.size());
    const VkResult res =
        vkAcquireNextImageKHR(vk_.device, sc->swapchain, std::numeric_limits<uint64_t>::max(),
                              sc->acquire_semaphores[slot], VK_NULL_HANDLE, &out_image_index);
    if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
        return make_vk_error(res, "vkAcquireNextImageKHR failed");
    }
    if (out_image_index >= sc->image_handles.size() ||
        out_image_index >= sc->render_done_semaphores.size()) {
        return core::Error::make(core::ErrorCode::DeviceError,
                                 "Swapchain image index out of bounds");
    }
    sc->sync_cursor++;
    sc->active_image_index = out_image_index;
    sc->image_acquired = true;
    frames_.pending_wait_sem = sc->acquire_semaphores[slot];
    frames_.pending_signal_sem = sc->render_done_semaphores[out_image_index];
    return sc->image_handles[out_image_index];
}

core::Result<void> VulkanDevice::present(SwapchainHandle handle, uint32_t image_index) {
    VkSwapchainKHR sc_vk = VK_NULL_HANDLE;
    VkSemaphore wait_sem = VK_NULL_HANDLE;
    {
        std::scoped_lock lock(pools_.mutex);
        auto* sc = pools_.swapchains.get(handle);
        if (!sc || !sc->image_acquired || image_index != sc->active_image_index ||
            image_index >= sc->render_done_semaphores.size()) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "No matching swapchain image acquired");
        }
        sc_vk = sc->swapchain;
        wait_sem = sc->render_done_semaphores[image_index];
        sc->image_acquired = false;
    }
    auto pi = vk_init<VkPresentInfoKHR>(VK_STRUCTURE_TYPE_PRESENT_INFO_KHR);
    pi.waitSemaphoreCount = 1U;
    pi.pWaitSemaphores = &wait_sem;
    pi.swapchainCount = 1U;
    pi.pSwapchains = &sc_vk;
    pi.pImageIndices = &image_index;
    VkResult res = VK_SUCCESS;
    {
        std::scoped_lock qlock(queues_.graphics_mutex);
        res = vkQueuePresentKHR(queues_.graphics, &pi);
    }
    if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
        return make_vk_error(res, "vkQueuePresentKHR failed");
    }
    return core::Result<void>::success();
}

core::Result<SyncToken> VulkanDevice::upload_buffer_async(BufferHandle dst, uint64_t dst_offset,
                                                          std::span<const uint8_t> data) {
    BufferResource copy{};
    {
        std::scoped_lock lock(pools_.mutex);
        const auto* b = pools_.buffers.get(dst);
        if (!b) {
            return core::Error::make(core::ErrorCode::NotFound, "Invalid BufferHandle");
        }
        copy = *b;
    }
    return transfer_.upload_buffer(copy, dst_offset, data);
}

core::Result<SyncToken> VulkanDevice::upload_texture_async(TextureHandle dst,
                                                           std::span<const uint8_t> pixels,
                                                           const BufferTextureCopy& region,
                                                           BarrierLayout final_layout) {
    TextureResource copy{};
    {
        std::scoped_lock lock(pools_.mutex);
        const auto* t = pools_.textures.get(dst);
        if (!t) {
            return core::Error::make(core::ErrorCode::NotFound, "Invalid TextureHandle");
        }
        copy = *t;
    }
    return transfer_.upload_texture(copy, pixels, region, final_layout);
}

core::Result<uint32_t> VulkanDevice::begin_frame() {
    frames_.current_slot = (frames_.current_slot + 1U) % kFramesInFlight;
    FrameSlot& slot = frames_.slots[frames_.current_slot];
    std::array<VkSemaphore, kQueueTypeCount> wait_sems{};
    std::array<uint64_t, kQueueTypeCount> wait_vals{};
    uint32_t wait_count = 0U;
    for (uint32_t q = 0U; q < kQueueTypeCount; ++q) {
        if (slot.queues[q].timeline_value > 0U) {
            wait_sems[wait_count] = frames_.timeline_sems[q];
            wait_vals[wait_count] = slot.queues[q].timeline_value;
            ++wait_count;
        }
    }
    if (wait_count > 0U) {
        auto wi = vk_init<VkSemaphoreWaitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO);
        wi.semaphoreCount = wait_count;
        wi.pSemaphores = wait_sems.data();
        wi.pValues = wait_vals.data();
        const VkResult res =
            vkWaitSemaphores(vk_.device, &wi, std::numeric_limits<uint64_t>::max());
        if (res != VK_SUCCESS) {
            return make_vk_error(res, "vkWaitSemaphores failed in begin_frame");
        }
    }
    flush_deferred_releases(completed_timeline_values());
    transfer_.reap_completed();
    for (auto& qp : slot.queues) {
        const VkResult res = vkResetCommandPool(vk_.device, qp.pool, 0U);
        if (res != VK_SUCCESS) {
            return make_vk_error(res, "vkResetCommandPool failed in begin_frame");
        }
        qp.used = 0U;
    }
    return frames_.current_slot;
}

core::Result<ICommandList*> VulkanDevice::begin_command_list(QueueType queue) {
    const uint32_t qi = static_cast<uint32_t>(queue);
    if (qi >= kQueueTypeCount) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid QueueType");
    }
    QueueCmdPool& qp = frames_.slots[frames_.current_slot].queues[qi];
    if (qp.used == qp.buffers.size()) {
        VkCommandBuffer cb = VK_NULL_HANDLE;
        auto ai =
            vk_init<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        ai.commandPool = qp.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1U;
        const VkResult ares = vkAllocateCommandBuffers(vk_.device, &ai, &cb);
        if (ares != VK_SUCCESS) {
            return make_vk_error(ares, "vkAllocateCommandBuffers failed");
        }
        qp.buffers.push_back(cb);
        qp.lists.push_back(std::make_unique<VulkanCommandList>());
    }
    auto bi = vk_init<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    const VkResult res = vkBeginCommandBuffer(qp.buffers[qp.used], &bi);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkBeginCommandBuffer failed");
    }
    VulkanCommandList* list = qp.lists[qp.used].get();
    list->begin(qp.buffers[qp.used], queue, lookup_);
    qp.used++;
    frames_.active_cmd_lists[qi].fetch_add(1U, std::memory_order_acq_rel);
    return list;
}

core::Result<uint64_t> VulkanDevice::submit(ICommandList& cmd, bool wait_complete) {
    auto& vk_cmd = static_cast<VulkanCommandList&>(cmd);
    if (!vk_cmd.is_recording()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Command list is not recording or already submitted");
    }
    const uint32_t qi = static_cast<uint32_t>(vk_cmd.queue_type());
    vk_cmd.end();
    frames_.active_cmd_lists[qi].fetch_sub(1U, std::memory_order_acq_rel);
    VkResult res = vkEndCommandBuffer(vk_cmd.native());
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkEndCommandBuffer failed");
    }

    const uint64_t signal_val =
        frames_.next_timelines[qi].fetch_add(1U, std::memory_order_acq_rel) + 1U;
    auto cmd_info =
        vk_init<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
    cmd_info.commandBuffer = vk_cmd.native();

    const bool is_gfx = vk_cmd.queue_type() == QueueType::Graphics;
    VkSemaphoreSubmitInfo waits[1]{};
    uint32_t wait_count = 0U;
    if (is_gfx && frames_.pending_wait_sem != VK_NULL_HANDLE) {
        waits[0] = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                    nullptr,
                    frames_.pending_wait_sem,
                    0U,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    0U};
        wait_count = 1U;
        frames_.pending_wait_sem = VK_NULL_HANDLE;
    }

    VkSemaphoreSubmitInfo signals[2]{};
    signals[0] = {
        VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, frames_.timeline_sems[qi], signal_val,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,    0U};
    uint32_t sig_count = 1U;
    if (is_gfx && frames_.pending_signal_sem != VK_NULL_HANDLE) {
        signals[1] = {
            VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, frames_.pending_signal_sem, 0U,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,    0U};
        sig_count = 2U;
        frames_.pending_signal_sem = VK_NULL_HANDLE;
    }

    auto submit_info = vk_init<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    submit_info.waitSemaphoreInfoCount = wait_count;
    submit_info.pWaitSemaphoreInfos = waits;
    submit_info.commandBufferInfoCount = 1U;
    submit_info.pCommandBufferInfos = &cmd_info;
    submit_info.signalSemaphoreInfoCount = sig_count;
    submit_info.pSignalSemaphoreInfos = signals;

    {
        std::scoped_lock qlock(queue_mutex_for(vk_cmd.queue_type()));
        res = vkQueueSubmit2(vk_queue_for(vk_cmd.queue_type()), 1U, &submit_info, VK_NULL_HANDLE);
    }
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkQueueSubmit2 failed");
    }
    auto& qpool = frames_.slots[frames_.current_slot].queues[qi];
    qpool.timeline_value = std::max(qpool.timeline_value, signal_val);

    if (wait_complete) {
        auto wi = vk_init<VkSemaphoreWaitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO);
        wi.semaphoreCount = 1U;
        wi.pSemaphores = &frames_.timeline_sems[qi];
        wi.pValues = &signal_val;
        res = vkWaitSemaphores(vk_.device, &wi, std::numeric_limits<uint64_t>::max());
        if (res != VK_SUCCESS) {
            return make_vk_error(res, "vkWaitSemaphores failed in submit");
        }
        flush_deferred_releases(completed_timeline_values());
    }
    return signal_val;
}

void VulkanDevice::end_frame() {
    flush_deferred_releases(completed_timeline_values());
}

void VulkanDevice::wait_idle() {
    if (vk_.device != VK_NULL_HANDLE) {
        (void)vkDeviceWaitIdle(vk_.device);
        flush_deferred_releases({}, true);
        transfer_.reap_completed();
    }
}

core::Result<void> VulkanDevice::flush_pipeline_cache(std::string_view cache_path) {
    if (vk_.pipeline_cache == VK_NULL_HANDLE || cache_path.empty()) {
        return core::Result<void>::success();
    }
    size_t sz = 0U;
    VkResult res = vkGetPipelineCacheData(vk_.device, vk_.pipeline_cache, &sz, nullptr);
    if (res != VK_SUCCESS || sz == 0U) {
        return core::Result<void>::success();
    }
    std::vector<uint8_t> bytes(sz);
    res = vkGetPipelineCacheData(vk_.device, vk_.pipeline_cache, &sz, bytes.data());
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkGetPipelineCacheData failed");
    }
    std::ofstream ofs(std::string(cache_path), std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return core::Error::make(core::ErrorCode::IoError, "Failed to write pipeline cache");
    }
    ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(sz));
    return core::Result<void>::success();
}

} // namespace astral::rhi::vk
