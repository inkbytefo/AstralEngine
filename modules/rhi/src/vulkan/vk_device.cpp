#include "vulkan/vk_device.hpp"

#include "vulkan/vk_swapchain.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <vector>

namespace astral::rhi::vk {

namespace {

VKAPI_ATTR VkBool32 VKAPI_CALL debug_messenger_cb(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                  VkDebugUtilsMessageTypeFlagsEXT,
                                                  const VkDebugUtilsMessengerCallbackDataEXT* data,
                                                  void* user_data) {
    auto* counters = static_cast<ValidationCounters*>(user_data);
    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0U) {
        if (counters) {
            counters->errors.fetch_add(1U, std::memory_order_acq_rel);
        }
        std::cerr << "[VULKAN][ERROR] " << (data && data->pMessage ? data->pMessage : "") << "\n";
    } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) != 0U) {
        if (counters) {
            counters->warnings.fetch_add(1U, std::memory_order_acq_rel);
        }
        std::cerr << "[VULKAN][WARN] " << (data && data->pMessage ? data->pMessage : "") << "\n";
    }
    return VK_FALSE;
}

[[nodiscard]] bool has_layer(std::string_view name) {
    uint32_t count = 0U;
    (void)vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    (void)vkEnumerateInstanceLayerProperties(&count, layers.data());
    return std::any_of(layers.begin(), layers.end(),
                       [name](const auto& l) { return name == l.layerName; });
}

[[nodiscard]] bool has_instance_ext(std::string_view name) {
    uint32_t count = 0U;
    (void)vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    (void)vkEnumerateInstanceExtensionProperties(nullptr, &count, exts.data());
    return std::any_of(exts.begin(), exts.end(),
                       [name](const auto& e) { return name == e.extensionName; });
}

[[nodiscard]] bool has_device_ext(VkPhysicalDevice gpu, std::string_view name) {
    uint32_t count = 0U;
    (void)vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    (void)vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, exts.data());
    return std::any_of(exts.begin(), exts.end(),
                       [name](const auto& e) { return name == e.extensionName; });
}

[[nodiscard]] bool supports_required_features(VkPhysicalDevice gpu, bool headless) {
    uint32_t qcount = 0U;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qcount, nullptr);
    std::vector<VkQueueFamilyProperties> qprops(qcount);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qcount, qprops.data());
    const bool has_gfx = std::any_of(qprops.begin(), qprops.end(), [](const auto& q) {
        return (q.queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0U;
    });
    if (!has_gfx || (!headless && !has_device_ext(gpu, VK_KHR_SWAPCHAIN_EXTENSION_NAME))) {
        return false;
    }

    auto f13 = vk_init<VkPhysicalDeviceVulkan13Features>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    auto f12 = vk_init<VkPhysicalDeviceVulkan12Features>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    auto f11 = vk_init<VkPhysicalDeviceVulkan11Features>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    f11.pNext = &f12;
    f12.pNext = &f13;
    auto f2 = vk_init<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    f2.pNext = &f11;
    vkGetPhysicalDeviceFeatures2(gpu, &f2);

    return f13.dynamicRendering == VK_TRUE && f13.synchronization2 == VK_TRUE &&
           f13.shaderDemoteToHelperInvocation == VK_TRUE && f11.shaderDrawParameters == VK_TRUE &&
           f12.timelineSemaphore == VK_TRUE && f12.bufferDeviceAddress == VK_TRUE &&
           f12.descriptorIndexing == VK_TRUE && f12.runtimeDescriptorArray == VK_TRUE &&
           f12.descriptorBindingPartiallyBound == VK_TRUE &&
           f12.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE &&
           f12.descriptorBindingStorageImageUpdateAfterBind == VK_TRUE &&
           f12.descriptorBindingStorageBufferUpdateAfterBind == VK_TRUE &&
           f12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE &&
           f12.shaderStorageImageArrayNonUniformIndexing == VK_TRUE &&
           f12.shaderStorageBufferArrayNonUniformIndexing == VK_TRUE &&
           f2.features.samplerAnisotropy == VK_TRUE;
}

template <typename T, typename Tag, typename Fn>
void drain_pool(core::HandlePool<T, Tag>& pool, Fn&& fn) {
    std::vector<core::Handle<Tag>> handles;
    pool.for_each([&](core::Handle<Tag> h, T& item) {
        fn(item);
        handles.push_back(h);
    });
    for (const auto h : handles) {
        (void)pool.destroy(h);
    }
}

void discover_queue_families(VkPhysicalDevice gpu, QueueState& queues, DeviceCapabilities& caps) {
    uint32_t qcount = 0U;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qcount, nullptr);
    std::vector<VkQueueFamilyProperties> qprops(qcount);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qcount, qprops.data());

    for (uint32_t i = 0U; i < qcount; ++i) {
        const VkQueueFlags f = qprops[i].queueFlags;
        if ((f & VK_QUEUE_GRAPHICS_BIT) != 0U && queues.graphics_family == 0xFFFFFFFFU) {
            queues.graphics_family = i;
        } else if ((f & VK_QUEUE_COMPUTE_BIT) != 0U && (f & VK_QUEUE_GRAPHICS_BIT) == 0U &&
                   queues.compute_family == 0xFFFFFFFFU) {
            queues.compute_family = i;
        } else if ((f & VK_QUEUE_TRANSFER_BIT) != 0U && (f & VK_QUEUE_GRAPHICS_BIT) == 0U &&
                   (f & VK_QUEUE_COMPUTE_BIT) == 0U && queues.transfer_family == 0xFFFFFFFFU) {
            queues.transfer_family = i;
        }
    }
    caps.has_async_compute = queues.compute_family != 0xFFFFFFFFU;
    caps.has_dedicated_transfer = queues.transfer_family != 0xFFFFFFFFU;
    if (queues.compute_family == 0xFFFFFFFFU) {
        queues.compute_family = queues.graphics_family;
    }
    if (queues.transfer_family == 0xFFFFFFFFU) {
        queues.transfer_family = queues.graphics_family;
    }
}

void destroy_deferred_item(const CoreHandles& vk, BindlessHeap& bindless,
                           const DeferredReleaseItem& item) noexcept {
    switch (item.kind) {
    case DeferredReleaseItem::Kind::Buffer:
        bindless.free_storage_buffer(item.bindless_a);
        vmaDestroyBuffer(vk.allocator, item.buffer, item.allocation);
        break;
    case DeferredReleaseItem::Kind::Texture:
        bindless.free_sampled_image(item.bindless_a);
        bindless.free_storage_image(item.bindless_b);
        if (item.view != VK_NULL_HANDLE) {
            vkDestroyImageView(vk.device, item.view, nullptr);
        }
        vmaDestroyImage(vk.allocator, item.image, item.allocation);
        break;
    case DeferredReleaseItem::Kind::Sampler:
        bindless.free_sampler(item.bindless_a);
        vkDestroySampler(vk.device, item.sampler, nullptr);
        break;
    case DeferredReleaseItem::Kind::Pipeline:
        vkDestroyPipeline(vk.device, item.pipeline, nullptr);
        break;
    case DeferredReleaseItem::Kind::QueryPool:
        vkDestroyQueryPool(vk.device, item.query_pool, nullptr);
        break;
    }
}

} // namespace

VulkanDevice::~VulkanDevice() {
    shutdown();
}

core::Result<void> VulkanDevice::create_instance(const DeviceDesc& desc) {
    if (volkInitialize() != VK_SUCCESS) {
        return core::Error::make(core::ErrorCode::DeviceError,
                                 "volkInitialize failed (Vulkan loader unavailable)");
    }

    auto app_info = vk_init<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    app_info.pApplicationName = desc.app_name.c_str();
    app_info.applicationVersion = VK_MAKE_VERSION(4, 0, 0);
    app_info.pEngineName = "AstralEngine";
    app_info.engineVersion = VK_MAKE_VERSION(4, 0, 0);
    app_info.apiVersion = VK_API_VERSION_1_3;

    std::vector<const char*> layers;
    std::vector<const char*> exts;
    for (const auto& ext : desc.required_instance_extensions) {
        exts.push_back(ext.c_str());
    }
    const bool validation_layer_enabled =
        desc.enable_validation && has_layer("VK_LAYER_KHRONOS_validation");
    if (validation_layer_enabled) {
        layers.push_back("VK_LAYER_KHRONOS_validation");
    }
    const bool use_debug_utils =
        desc.enable_validation && has_instance_ext(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (use_debug_utils) {
        exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }

    auto ici = vk_init<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    if (has_instance_ext(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
        exts.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
        ici.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    }

    auto dbg_ci = vk_init<VkDebugUtilsMessengerCreateInfoEXT>(
        VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT);
    dbg_ci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                             VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    dbg_ci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                         VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                         VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    dbg_ci.pfnUserCallback = &debug_messenger_cb;
    dbg_ci.pUserData = &validation_;

    ici.pApplicationInfo = &app_info;
    ici.enabledLayerCount = static_cast<uint32_t>(layers.size());
    ici.ppEnabledLayerNames = layers.data();
    ici.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ici.ppEnabledExtensionNames = exts.data();
    if (use_debug_utils) {
        ici.pNext = &dbg_ci;
    }

    const VkResult res = vkCreateInstance(&ici, nullptr, &vk_.instance);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkCreateInstance failed");
    }
    volkLoadInstance(vk_.instance);

    if (use_debug_utils && vkCreateDebugUtilsMessengerEXT) {
        (void)vkCreateDebugUtilsMessengerEXT(vk_.instance, &dbg_ci, nullptr, &vk_.debug_messenger);
    }
    caps_.validation_active = validation_layer_enabled && (vk_.debug_messenger != VK_NULL_HANDLE);
    return core::Result<void>::success();
}

core::Result<void> VulkanDevice::select_physical_device(bool headless) {
    uint32_t count = 0U;
    (void)vkEnumeratePhysicalDevices(vk_.instance, &count, nullptr);
    if (count == 0U) {
        return core::Error::make(core::ErrorCode::DeviceError, "No Vulkan physical devices found");
    }
    std::vector<VkPhysicalDevice> gpus(count);
    (void)vkEnumeratePhysicalDevices(vk_.instance, &count, gpus.data());

    VkPhysicalDevice best = VK_NULL_HANDLE;
    int best_score = -1;
    for (VkPhysicalDevice gpu : gpus) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu, &props);
        if (props.apiVersion < VK_API_VERSION_1_3 || !supports_required_features(gpu, headless)) {
            continue;
        }
        int score = 10;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            score = 100;
        } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
            score = 50;
        }
        if (score > best_score) {
            best_score = score;
            best = gpu;
        }
    }
    if (best == VK_NULL_HANDLE) {
        return core::Error::make(core::ErrorCode::Unsupported,
                                 "No Vulkan 1.3 GPU supporting required features found");
    }
    vk_.physical_device = best;

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(best, &props);
    caps_.device_name = props.deviceName;
    caps_.timestamp_period_ns = props.limits.timestampPeriod;
    caps_.max_push_constant_bytes =
        std::min(props.limits.maxPushConstantsSize, kMaxPushConstantBytes);
    caps_.supports_bda = true;
    vk_.max_sampler_anisotropy = std::max(props.limits.maxSamplerAnisotropy, 1.0f);

    auto dip = vk_init<VkPhysicalDeviceDescriptorIndexingProperties>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES);
    auto props2 =
        vk_init<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
    props2.pNext = &dip;
    vkGetPhysicalDeviceProperties2(best, &props2);

    caps_.max_bindless_sampled_images =
        std::min({dip.maxDescriptorSetUpdateAfterBindSampledImages,
                  dip.maxPerStageDescriptorUpdateAfterBindSampledImages, 65536U});
    caps_.max_bindless_storage_images =
        std::min({dip.maxDescriptorSetUpdateAfterBindStorageImages,
                  dip.maxPerStageDescriptorUpdateAfterBindStorageImages, 4096U});
    caps_.max_bindless_storage_buffers =
        std::min({dip.maxDescriptorSetUpdateAfterBindStorageBuffers,
                  dip.maxPerStageDescriptorUpdateAfterBindStorageBuffers, 4096U});
    caps_.max_bindless_samplers =
        std::min({dip.maxDescriptorSetUpdateAfterBindSamplers,
                  dip.maxPerStageDescriptorUpdateAfterBindSamplers, 256U});

    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(best, &mp);
    caps_.is_uma = (mp.memoryHeapCount == 1U);
    return core::Result<void>::success();
}

core::Result<void> VulkanDevice::create_logical_device(const DeviceDesc& desc) {
    discover_queue_families(vk_.physical_device, queues_, caps_);
    if (queues_.graphics_family == 0xFFFFFFFFU) {
        return core::Error::make(core::ErrorCode::DeviceError, "No graphics queue family found");
    }

    const std::set<uint32_t> unique_families = {queues_.graphics_family, queues_.compute_family,
                                                queues_.transfer_family};
    const float prio = 1.0f;
    std::vector<VkDeviceQueueCreateInfo> qcis;
    for (uint32_t fam : unique_families) {
        auto qci = vk_init<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
        qci.queueFamilyIndex = fam;
        qci.queueCount = 1U;
        qci.pQueuePriorities = &prio;
        qcis.push_back(qci);
    }

    auto f13 = vk_init<VkPhysicalDeviceVulkan13Features>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    f13.dynamicRendering = VK_TRUE;
    f13.synchronization2 = VK_TRUE;
    f13.shaderDemoteToHelperInvocation = VK_TRUE;

    auto f12 = vk_init<VkPhysicalDeviceVulkan12Features>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    f12.pNext = &f13;
    f12.timelineSemaphore = VK_TRUE;
    f12.bufferDeviceAddress = VK_TRUE;
    f12.descriptorIndexing = VK_TRUE;
    f12.runtimeDescriptorArray = VK_TRUE;
    f12.descriptorBindingPartiallyBound = VK_TRUE;
    f12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
    f12.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
    f12.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
    f12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    f12.shaderStorageImageArrayNonUniformIndexing = VK_TRUE;
    f12.shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;

    auto f11 = vk_init<VkPhysicalDeviceVulkan11Features>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    f11.pNext = &f12;
    f11.shaderDrawParameters = VK_TRUE;

    auto f2 = vk_init<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    f2.pNext = &f11;
    f2.features.samplerAnisotropy = VK_TRUE;

    std::vector<const char*> dev_exts;
    if (!desc.headless) {
        dev_exts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
    if (has_device_ext(vk_.physical_device, "VK_KHR_portability_subset")) {
        dev_exts.push_back("VK_KHR_portability_subset");
    }

    auto dci = vk_init<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    dci.pNext = &f2;
    dci.queueCreateInfoCount = static_cast<uint32_t>(qcis.size());
    dci.pQueueCreateInfos = qcis.data();
    dci.enabledExtensionCount = static_cast<uint32_t>(dev_exts.size());
    dci.ppEnabledExtensionNames = dev_exts.data();

    const VkResult res = vkCreateDevice(vk_.physical_device, &dci, nullptr, &vk_.device);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkCreateDevice failed");
    }
    volkLoadDevice(vk_.device);
    vkGetDeviceQueue(vk_.device, queues_.graphics_family, 0U, &queues_.graphics);
    vkGetDeviceQueue(vk_.device, queues_.compute_family, 0U, &queues_.compute);
    vkGetDeviceQueue(vk_.device, queues_.transfer_family, 0U, &queues_.transfer);
    return core::Result<void>::success();
}

core::Result<void> VulkanDevice::create_allocator() {
    VmaVulkanFunctions funcs{};
    funcs.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    funcs.vkGetDeviceProcAddr = vkGetDeviceProcAddr;

    VmaAllocatorCreateInfo aci{};
    aci.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    aci.vulkanApiVersion = VK_API_VERSION_1_3;
    aci.physicalDevice = vk_.physical_device;
    aci.device = vk_.device;
    aci.instance = vk_.instance;
    aci.pVulkanFunctions = &funcs;

    const VkResult res = vmaCreateAllocator(&aci, &vk_.allocator);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vmaCreateAllocator failed");
    }
    return core::Result<void>::success();
}

core::Result<void> VulkanDevice::create_frame_sync() {
    auto type_info =
        vk_init<VkSemaphoreTypeCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO);
    type_info.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type_info.initialValue = 0U;
    auto sci = vk_init<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
    sci.pNext = &type_info;
    for (uint32_t q = 0U; q < kQueueTypeCount; ++q) {
        const VkResult res =
            vkCreateSemaphore(vk_.device, &sci, nullptr, &frames_.timeline_sems[q]);
        if (res != VK_SUCCESS) {
            return make_vk_error(res, "Failed to create per-queue timeline semaphore");
        }
    }

    for (uint32_t i = 0U; i < kFramesInFlight; ++i) {
        for (uint32_t q = 0U; q < kQueueTypeCount; ++q) {
            auto pci = vk_init<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
            pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
            pci.queueFamilyIndex = queue_family_for(static_cast<QueueType>(q));
            const VkResult res =
                vkCreateCommandPool(vk_.device, &pci, nullptr, &frames_.slots[i].queues[q].pool);
            if (res != VK_SUCCESS) {
                return make_vk_error(res, "Failed to create frame command pool");
            }
        }
    }
    return core::Result<void>::success();
}

void VulkanDevice::load_pipeline_cache(std::string_view path) {
    std::vector<uint8_t> data;
    if (!path.empty()) {
        std::ifstream ifs(std::string(path), std::ios::binary | std::ios::ate);
        if (ifs) {
            const auto sz = ifs.tellg();
            if (sz > 0) {
                data.resize(static_cast<size_t>(sz));
                ifs.seekg(0);
                ifs.read(reinterpret_cast<char*>(data.data()), sz);
            }
        }
    }
    auto pcci = vk_init<VkPipelineCacheCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO);
    pcci.initialDataSize = data.size();
    pcci.pInitialData = data.empty() ? nullptr : data.data();
    (void)vkCreatePipelineCache(vk_.device, &pcci, nullptr, &vk_.pipeline_cache);
}

core::Result<void> VulkanDevice::init(const DeviceDesc& desc) {
    headless_ = desc.headless;
    vk_.pipeline_cache_path = desc.pipeline_cache_path;

    if (auto r = create_instance(desc); !r) {
        shutdown();
        return r.error();
    }
    if (auto r = select_physical_device(desc.headless); !r) {
        shutdown();
        return r.error();
    }
    if (auto r = create_logical_device(desc); !r) {
        shutdown();
        return r.error();
    }
    if (auto r = create_allocator(); !r) {
        shutdown();
        return r.error();
    }
    load_pipeline_cache(desc.pipeline_cache_path);

    if (auto r = bindless_.init(vk_.device, caps_.max_bindless_sampled_images,
                                caps_.max_bindless_storage_images,
                                caps_.max_bindless_storage_buffers, caps_.max_bindless_samplers);
        !r) {
        shutdown();
        return r.error();
    }
    if (auto r =
            transfer_.init(vk_.device, vk_.allocator, queues_.graphics, queues_.graphics_family,
                           &queues_.graphics_mutex, desc.staging_ring_bytes);
        !r) {
        shutdown();
        return r.error();
    }
    if (auto r = create_frame_sync(); !r) {
        shutdown();
        return r.error();
    }

    lookup_.bindless = &bindless_;
    lookup_.find_buffer = [this](BufferHandle h) -> std::optional<BufferSnapshot> {
        std::scoped_lock lock(pools_.mutex);
        const auto* b = pools_.buffers.get(h);
        if (!b) {
            return std::nullopt;
        }
        return BufferSnapshot{b->buffer, b->desc.size};
    };
    lookup_.find_texture = [this](TextureHandle h) -> std::optional<TextureSnapshot> {
        std::scoped_lock lock(pools_.mutex);
        const auto* t = pools_.textures.get(h);
        if (!t) {
            return std::nullopt;
        }
        return TextureSnapshot{t->image,      t->view,        t->desc.format,
                               t->desc.width, t->desc.height, t->desc.depth};
    };
    lookup_.find_pipeline = [this](PipelineHandle h) -> std::optional<PipelineSnapshot> {
        std::scoped_lock lock(pools_.mutex);
        const auto* p = pools_.pipelines.get(h);
        if (!p) {
            return std::nullopt;
        }
        return PipelineSnapshot{p->pipeline, p->bind_point};
    };
    lookup_.find_query_pool = [this](QueryPoolHandle h) -> std::optional<QueryPoolSnapshot> {
        std::scoped_lock lock(pools_.mutex);
        const auto* q = pools_.query_pools.get(h);
        if (!q) {
            return std::nullopt;
        }
        return QueryPoolSnapshot{q->pool, q->count};
    };
    return core::Result<void>::success();
}

void VulkanDevice::flush_deferred_releases(const std::array<uint64_t, kQueueTypeCount>& completed,
                                           bool force_all) noexcept {
    std::scoped_lock lock(pools_.mutex);
    std::deque<DeferredReleaseItem> remaining;
    while (!pools_.deferred_releases.empty()) {
        const DeferredReleaseItem item = pools_.deferred_releases.front();
        pools_.deferred_releases.pop_front();
        bool timelines_ready = force_all;
        if (!timelines_ready) {
            timelines_ready = true;
            for (uint32_t q = 0U; q < kQueueTypeCount; ++q) {
                if (item.retire_timelines[q] > completed[q]) {
                    timelines_ready = false;
                    break;
                }
            }
        }
        const bool transfer_ready = force_all || transfer_.is_complete(item.transfer_token);
        if (timelines_ready && transfer_ready) {
            destroy_deferred_item(vk_, bindless_, item);
        } else {
            remaining.push_back(item);
        }
    }
    pools_.deferred_releases.swap(remaining);
}

void VulkanDevice::destroy_all_live_resources() noexcept {
    drain_pool(pools_.swapchains, [this](SwapchainResource& sc) {
        destroy_swapchain_images(vk_.device, sc, pools_.textures);
        if (sc.surface != VK_NULL_HANDLE) {
            vkDestroySurfaceKHR(vk_.instance, sc.surface, nullptr);
            sc.surface = VK_NULL_HANDLE;
        }
    });
    drain_pool(pools_.pipelines, [this](PipelineResource& p) {
        if (p.pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(vk_.device, p.pipeline, nullptr);
        }
    });
    drain_pool(pools_.query_pools, [this](QueryPoolResource& q) {
        if (q.pool != VK_NULL_HANDLE) {
            vkDestroyQueryPool(vk_.device, q.pool, nullptr);
        }
    });
    drain_pool(pools_.samplers, [this](SamplerResource& s) {
        if (s.sampler != VK_NULL_HANDLE) {
            vkDestroySampler(vk_.device, s.sampler, nullptr);
        }
    });
    drain_pool(pools_.textures, [this](TextureResource& t) {
        if (t.view != VK_NULL_HANDLE) {
            vkDestroyImageView(vk_.device, t.view, nullptr);
        }
        if (t.owns_image && t.image != VK_NULL_HANDLE) {
            vmaDestroyImage(vk_.allocator, t.image, t.allocation);
        }
    });
    drain_pool(pools_.buffers, [this](BufferResource& b) {
        if (b.buffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(vk_.allocator, b.buffer, b.allocation);
        }
    });
}

void VulkanDevice::shutdown() noexcept {
    if (vk_.device != VK_NULL_HANDLE) {
        (void)vkDeviceWaitIdle(vk_.device);
        if (!vk_.pipeline_cache_path.empty()) {
            (void)flush_pipeline_cache(vk_.pipeline_cache_path);
        }
        flush_deferred_releases({}, true);
        destroy_all_live_resources();
        transfer_.destroy();
        bindless_.destroy();
        for (auto& slot : frames_.slots) {
            for (auto& qp : slot.queues) {
                qp.lists.clear();
                qp.buffers.clear();
                if (qp.pool != VK_NULL_HANDLE) {
                    vkDestroyCommandPool(vk_.device, qp.pool, nullptr);
                    qp.pool = VK_NULL_HANDLE;
                }
            }
        }
        for (VkSemaphore& sem : frames_.timeline_sems) {
            if (sem != VK_NULL_HANDLE) {
                vkDestroySemaphore(vk_.device, sem, nullptr);
                sem = VK_NULL_HANDLE;
            }
        }
        if (vk_.pipeline_cache != VK_NULL_HANDLE) {
            vkDestroyPipelineCache(vk_.device, vk_.pipeline_cache, nullptr);
            vk_.pipeline_cache = VK_NULL_HANDLE;
        }
        if (vk_.allocator != VK_NULL_HANDLE) {
            vmaDestroyAllocator(vk_.allocator);
            vk_.allocator = VK_NULL_HANDLE;
        }
        vkDestroyDevice(vk_.device, nullptr);
        vk_.device = VK_NULL_HANDLE;
    }
    if (vk_.debug_messenger != VK_NULL_HANDLE && vkDestroyDebugUtilsMessengerEXT) {
        vkDestroyDebugUtilsMessengerEXT(vk_.instance, vk_.debug_messenger, nullptr);
        vk_.debug_messenger = VK_NULL_HANDLE;
    }
    if (vk_.instance != VK_NULL_HANDLE) {
        vkDestroyInstance(vk_.instance, nullptr);
        vk_.instance = VK_NULL_HANDLE;
    }
}

} // namespace astral::rhi::vk

namespace astral::rhi::detail {

core::Result<std::unique_ptr<IDevice>> create_vulkan_device(const DeviceDesc& desc) {
    auto dev = std::make_unique<vk::VulkanDevice>();
    if (auto r = dev->init(desc); !r) {
        return r.error();
    }
    return std::unique_ptr<IDevice>(std::move(dev));
}

} // namespace astral::rhi::detail
