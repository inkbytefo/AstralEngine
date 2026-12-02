#include "vulkan/vk_bindless.hpp"

#include <algorithm>

namespace astral::rhi::vk {

uint32_t BindlessHeap::SlotAllocator::allocate() {
    if (!free_list.empty()) {
        const uint32_t idx = free_list.back();
        free_list.pop_back();
        return idx;
    }
    if (next < capacity) {
        return next++;
    }
    return kInvalidBindlessIndex;
}

void BindlessHeap::SlotAllocator::release(uint32_t idx) {
    if (idx != kInvalidBindlessIndex && idx < capacity) {
        free_list.push_back(idx);
    }
}

BindlessHeap::~BindlessHeap() {
    destroy();
}

core::Result<void> BindlessHeap::create_set_layout(uint32_t set_idx, VkDescriptorType type,
                                                   uint32_t count) {
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0U;
    binding.descriptorType = type;
    binding.descriptorCount = count;
    binding.stageFlags = VK_SHADER_STAGE_ALL;

    const VkDescriptorBindingFlags flags =
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;

    auto flags_info = vk_init<VkDescriptorSetLayoutBindingFlagsCreateInfo>(
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO);
    flags_info.bindingCount = 1U;
    flags_info.pBindingFlags = &flags;

    auto info = vk_init<VkDescriptorSetLayoutCreateInfo>(
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    info.pNext = &flags_info;
    info.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    info.bindingCount = 1U;
    info.pBindings = &binding;

    const VkResult res = vkCreateDescriptorSetLayout(device_, &info, nullptr, &layouts_[set_idx]);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkCreateDescriptorSetLayout failed for bindless set");
    }
    allocators_[set_idx].capacity = count;
    return core::Result<void>::success();
}

core::Result<void> BindlessHeap::init(VkDevice device, uint32_t max_sampled,
                                      uint32_t max_storage_img, uint32_t max_storage_buf,
                                      uint32_t max_samplers) {
    device_ = device;
    const std::array<uint32_t, kSetCount> counts = {
        std::max(max_sampled, 16U),
        std::max(max_storage_img, 16U),
        std::max(max_storage_buf, 16U),
        std::max(max_samplers, 16U),
    };
    const std::array<VkDescriptorType, kSetCount> types = {
        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_SAMPLER,
    };

    for (uint32_t i = 0U; i < kSetCount; ++i) {
        if (auto r = create_set_layout(i, types[i], counts[i]); !r) {
            destroy();
            return r.error();
        }
    }

    std::array<VkDescriptorPoolSize, kSetCount> pool_sizes{};
    for (uint32_t i = 0U; i < kSetCount; ++i) {
        pool_sizes[i] = VkDescriptorPoolSize{types[i], counts[i]};
    }
    auto pool_info =
        vk_init<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
    pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    pool_info.maxSets = kSetCount;
    pool_info.poolSizeCount = kSetCount;
    pool_info.pPoolSizes = pool_sizes.data();
    VkResult res = vkCreateDescriptorPool(device_, &pool_info, nullptr, &pool_);
    if (res != VK_SUCCESS) {
        destroy();
        return make_vk_error(res, "vkCreateDescriptorPool failed");
    }

    auto alloc_info =
        vk_init<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
    alloc_info.descriptorPool = pool_;
    alloc_info.descriptorSetCount = kSetCount;
    alloc_info.pSetLayouts = layouts_.data();
    res = vkAllocateDescriptorSets(device_, &alloc_info, sets_.data());
    if (res != VK_SUCCESS) {
        destroy();
        return make_vk_error(res, "vkAllocateDescriptorSets failed");
    }

    VkPushConstantRange push_range{};
    push_range.stageFlags = VK_SHADER_STAGE_ALL;
    push_range.offset = 0U;
    push_range.size = kMaxPushConstantBytes;

    auto layout_info =
        vk_init<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    layout_info.setLayoutCount = kSetCount;
    layout_info.pSetLayouts = layouts_.data();
    layout_info.pushConstantRangeCount = 1U;
    layout_info.pPushConstantRanges = &push_range;
    res = vkCreatePipelineLayout(device_, &layout_info, nullptr, &pipeline_layout_);
    if (res != VK_SUCCESS) {
        destroy();
        return make_vk_error(res, "vkCreatePipelineLayout failed");
    }
    return core::Result<void>::success();
}

void BindlessHeap::destroy() noexcept {
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    if (pipeline_layout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device_, pipeline_layout_, nullptr);
        pipeline_layout_ = VK_NULL_HANDLE;
    }
    if (pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, pool_, nullptr);
        pool_ = VK_NULL_HANDLE;
    }
    for (uint32_t i = 0U; i < kSetCount; ++i) {
        if (layouts_[i] != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device_, layouts_[i], nullptr);
            layouts_[i] = VK_NULL_HANDLE;
        }
        sets_[i] = VK_NULL_HANDLE;
    }
    device_ = VK_NULL_HANDLE;
}

uint32_t BindlessHeap::register_sampled_image(VkImageView view) {
    std::scoped_lock lock(mutex_);
    const uint32_t idx = allocators_[kSetSampledImages].allocate();
    if (idx == kInvalidBindlessIndex) {
        return idx;
    }
    VkDescriptorImageInfo img_info{};
    img_info.imageView = view;
    img_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    auto write = vk_init<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = sets_[kSetSampledImages];
    write.dstBinding = 0U;
    write.dstArrayElement = idx;
    write.descriptorCount = 1U;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &img_info;
    vkUpdateDescriptorSets(device_, 1U, &write, 0U, nullptr);
    return idx;
}

uint32_t BindlessHeap::register_storage_image(VkImageView view) {
    std::scoped_lock lock(mutex_);
    const uint32_t idx = allocators_[kSetStorageImages].allocate();
    if (idx == kInvalidBindlessIndex) {
        return idx;
    }
    VkDescriptorImageInfo img_info{};
    img_info.imageView = view;
    img_info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    auto write = vk_init<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = sets_[kSetStorageImages];
    write.dstBinding = 0U;
    write.dstArrayElement = idx;
    write.descriptorCount = 1U;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    write.pImageInfo = &img_info;
    vkUpdateDescriptorSets(device_, 1U, &write, 0U, nullptr);
    return idx;
}

uint32_t BindlessHeap::register_storage_buffer(VkBuffer buffer, uint64_t size) {
    std::scoped_lock lock(mutex_);
    const uint32_t idx = allocators_[kSetStorageBuffers].allocate();
    if (idx == kInvalidBindlessIndex) {
        return idx;
    }
    VkDescriptorBufferInfo buf_info{};
    buf_info.buffer = buffer;
    buf_info.offset = 0U;
    buf_info.range = size;

    auto write = vk_init<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = sets_[kSetStorageBuffers];
    write.dstBinding = 0U;
    write.dstArrayElement = idx;
    write.descriptorCount = 1U;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &buf_info;
    vkUpdateDescriptorSets(device_, 1U, &write, 0U, nullptr);
    return idx;
}

uint32_t BindlessHeap::register_sampler(VkSampler sampler) {
    std::scoped_lock lock(mutex_);
    const uint32_t idx = allocators_[kSetSamplers].allocate();
    if (idx == kInvalidBindlessIndex) {
        return idx;
    }
    VkDescriptorImageInfo img_info{};
    img_info.sampler = sampler;

    auto write = vk_init<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = sets_[kSetSamplers];
    write.dstBinding = 0U;
    write.dstArrayElement = idx;
    write.descriptorCount = 1U;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    write.pImageInfo = &img_info;
    vkUpdateDescriptorSets(device_, 1U, &write, 0U, nullptr);
    return idx;
}

void BindlessHeap::free_sampled_image(uint32_t index) {
    std::scoped_lock lock(mutex_);
    allocators_[kSetSampledImages].release(index);
}

void BindlessHeap::free_storage_image(uint32_t index) {
    std::scoped_lock lock(mutex_);
    allocators_[kSetStorageImages].release(index);
}

void BindlessHeap::free_storage_buffer(uint32_t index) {
    std::scoped_lock lock(mutex_);
    allocators_[kSetStorageBuffers].release(index);
}

void BindlessHeap::free_sampler(uint32_t index) {
    std::scoped_lock lock(mutex_);
    allocators_[kSetSamplers].release(index);
}

void BindlessHeap::bind(VkCommandBuffer cmd, VkPipelineBindPoint bind_point) const noexcept {
    vkCmdBindDescriptorSets(cmd, bind_point, pipeline_layout_, 0U, kSetCount, sets_.data(), 0U,
                            nullptr);
}

} // namespace astral::rhi::vk
