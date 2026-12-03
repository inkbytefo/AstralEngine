#include "vulkan/vk_swapchain.hpp"

#include <algorithm>
#include <optional>
#include <vector>

namespace astral::rhi::vk {

namespace {

[[nodiscard]] std::optional<Format> from_vk_swapchain_format(VkFormat fmt) noexcept {
    switch (fmt) {
    case VK_FORMAT_B8G8R8A8_SRGB:
        return Format::BGRA8Srgb;
    case VK_FORMAT_B8G8R8A8_UNORM:
        return Format::BGRA8Unorm;
    case VK_FORMAT_R8G8B8A8_SRGB:
        return Format::RGBA8Srgb;
    case VK_FORMAT_R8G8B8A8_UNORM:
        return Format::RGBA8Unorm;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
        return Format::RGBA16Sfloat;
    default:
        return std::nullopt;
    }
}

[[nodiscard]] core::Result<VkSurfaceFormatKHR> choose_surface_format(VkPhysicalDevice phys,
                                                                     VkSurfaceKHR surface) {
    uint32_t fmt_count = 0U;
    VkResult res = vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surface, &fmt_count, nullptr);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkGetPhysicalDeviceSurfaceFormatsKHR failed");
    }
    std::vector<VkSurfaceFormatKHR> formats(fmt_count);
    if (fmt_count > 0U) {
        res = vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surface, &fmt_count, formats.data());
        if (res != VK_SUCCESS) {
            return make_vk_error(res, "vkGetPhysicalDeviceSurfaceFormatsKHR failed");
        }
    }
    for (const auto& f : formats) {
        if ((f.format == VK_FORMAT_B8G8R8A8_SRGB || f.format == VK_FORMAT_R8G8B8A8_SRGB) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return f;
        }
    }
    for (const auto& f : formats) {
        if (from_vk_swapchain_format(f.format).has_value() &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return f;
        }
    }
    for (const auto& f : formats) {
        if (from_vk_swapchain_format(f.format).has_value()) {
            return f;
        }
    }
    return core::Error::make(core::ErrorCode::Unsupported,
                             "No RHI-representable Vulkan swapchain surface format available");
}

[[nodiscard]] VkPresentModeKHR choose_present_mode(VkPhysicalDevice phys, VkSurfaceKHR surface,
                                                   bool vsync) {
    if (vsync) {
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    uint32_t count = 0U;
    (void)vkGetPhysicalDeviceSurfacePresentModesKHR(phys, surface, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    if (count > 0U) {
        (void)vkGetPhysicalDeviceSurfacePresentModesKHR(phys, surface, &count, modes.data());
    }
    for (VkPresentModeKHR preferred :
         {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR}) {
        if (std::find(modes.begin(), modes.end(), preferred) != modes.end()) {
            return preferred;
        }
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

[[nodiscard]] VkCompositeAlphaFlagBitsKHR
choose_composite_alpha(VkCompositeAlphaFlagsKHR supported) noexcept {
    constexpr VkCompositeAlphaFlagBitsKHR kPrefs[] = {
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
    };
    for (VkCompositeAlphaFlagBitsKHR flag : kPrefs) {
        if ((supported & flag) != 0U) {
            return flag;
        }
    }
    return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}

[[nodiscard]] core::Result<void> create_swapchain_semaphores(VkDevice device, uint32_t image_count,
                                                             SwapchainResource& sc) {
    auto sem_ci = vk_init<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
    sc.acquire_semaphores.resize(kFramesInFlight, VK_NULL_HANDLE);
    // Per Vulkan spec, render-finished binary semaphores must be indexed per swapchain image (B3).
    sc.render_done_semaphores.resize(image_count, VK_NULL_HANDLE);
    for (VkSemaphore& s : sc.acquire_semaphores) {
        if (vkCreateSemaphore(device, &sem_ci, nullptr, &s) != VK_SUCCESS) {
            return core::Error::make(core::ErrorCode::DeviceError,
                                     "Failed to create acquire semaphore");
        }
    }
    for (VkSemaphore& s : sc.render_done_semaphores) {
        if (vkCreateSemaphore(device, &sem_ci, nullptr, &s) != VK_SUCCESS) {
            return core::Error::make(core::ErrorCode::DeviceError,
                                     "Failed to create render-done semaphore");
        }
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void>
populate_swapchain_image_handles(VkDevice device, SwapchainResource& sc, Format rhi_fmt,
                                 TextureUsage usage,
                                 core::HandlePool<TextureResource, TextureTag>& textures) {
    uint32_t actual_count = 0U;
    (void)vkGetSwapchainImagesKHR(device, sc.swapchain, &actual_count, nullptr);
    std::vector<VkImage> images(actual_count);
    (void)vkGetSwapchainImagesKHR(device, sc.swapchain, &actual_count, images.data());

    sc.image_handles.reserve(actual_count);
    for (VkImage img : images) {
        auto ivci = vk_init<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
        ivci.image = img;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = sc.format;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U};
        VkImageView view = VK_NULL_HANDLE;
        const VkResult res = vkCreateImageView(device, &ivci, nullptr, &view);
        if (res != VK_SUCCESS) {
            destroy_swapchain_images(device, sc, textures);
            return make_vk_error(res, "vkCreateImageView failed for swapchain image");
        }
        TextureResource tr{};
        tr.desc.width = sc.width;
        tr.desc.height = sc.height;
        tr.desc.format = rhi_fmt;
        tr.desc.usage = usage;
        tr.image = img;
        tr.view = view;
        tr.owns_image = false;
        sc.image_handles.push_back(textures.emplace(std::move(tr)));
    }
    if (auto sem_res = create_swapchain_semaphores(device, actual_count, sc); !sem_res) {
        destroy_swapchain_images(device, sc, textures);
        return sem_res.error();
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<void>
create_swapchain_images(VkPhysicalDevice phys, VkDevice device, SwapchainResource& sc,
                        core::HandlePool<TextureResource, TextureTag>& textures) {
    VkSurfaceCapabilitiesKHR caps{};
    VkResult res = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys, sc.surface, &caps);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed");
    }
    if (caps.maxImageExtent.width == 0U || caps.maxImageExtent.height == 0U) {
        return core::Error::make(core::ErrorCode::OutOfRange,
                                 "Cannot create swapchain for minimized zero-sized surface");
    }

    if ((caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) == 0U) {
        return core::Error::make(core::ErrorCode::Unsupported,
                                 "Surface does not support VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT");
    }

    auto chosen_fmt_res = choose_surface_format(phys, sc.surface);
    if (!chosen_fmt_res) {
        return chosen_fmt_res.error();
    }
    const VkSurfaceFormatKHR chosen_fmt = chosen_fmt_res.value();
    const auto rhi_fmt = from_vk_swapchain_format(chosen_fmt.format);
    if (!rhi_fmt) {
        return core::Error::make(core::ErrorCode::Unsupported,
                                 "Chosen swapchain format has no exact RHI Format mapping");
    }
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == 0xFFFFFFFFU) {
        extent.width = std::clamp(sc.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height =
            std::clamp(sc.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (extent.width == 0U || extent.height == 0U) {
        return core::Error::make(core::ErrorCode::OutOfRange,
                                 "Swapchain extent is zero (window minimized)");
    }

    uint32_t img_count = std::max(caps.minImageCount + 1U, 2U);
    if (caps.maxImageCount > 0U && img_count > caps.maxImageCount) {
        img_count = caps.maxImageCount;
    }

    auto sci = vk_init<VkSwapchainCreateInfoKHR>(VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR);
    sci.surface = sc.surface;
    sci.minImageCount = img_count;
    sci.imageFormat = chosen_fmt.format;
    sci.imageColorSpace = chosen_fmt.colorSpace;
    sci.imageExtent = extent;
    sci.imageArrayLayers = 1U;
    const bool supports_transfer_dst =
        (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0U;
    const bool supports_transfer_src =
        (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0U;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                     (supports_transfer_dst ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0U) |
                     (supports_transfer_src ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0U);
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = choose_composite_alpha(caps.supportedCompositeAlpha);
    sci.presentMode = choose_present_mode(phys, sc.surface, sc.vsync);
    sci.clipped = VK_TRUE;

    res = vkCreateSwapchainKHR(device, &sci, nullptr, &sc.swapchain);
    if (res != VK_SUCCESS) {
        return make_vk_error(res, "vkCreateSwapchainKHR failed");
    }
    sc.format = chosen_fmt.format;
    sc.width = extent.width;
    sc.height = extent.height;
    const TextureUsage tr_usage =
        TextureUsage::ColorAttachment |
        (supports_transfer_dst ? TextureUsage::TransferDst : TextureUsage::None) |
        (supports_transfer_src ? TextureUsage::TransferSrc : TextureUsage::None);
    return populate_swapchain_image_handles(device, sc, *rhi_fmt, tr_usage, textures);
}

void destroy_swapchain_images(VkDevice device, SwapchainResource& sc,
                              core::HandlePool<TextureResource, TextureTag>& textures) noexcept {
    for (VkSemaphore s : sc.acquire_semaphores) {
        if (s != VK_NULL_HANDLE) {
            vkDestroySemaphore(device, s, nullptr);
        }
    }
    for (VkSemaphore s : sc.render_done_semaphores) {
        if (s != VK_NULL_HANDLE) {
            vkDestroySemaphore(device, s, nullptr);
        }
    }
    sc.acquire_semaphores.clear();
    sc.render_done_semaphores.clear();

    for (TextureHandle h : sc.image_handles) {
        if (const TextureResource* tr = textures.get(h)) {
            if (tr->view != VK_NULL_HANDLE) {
                vkDestroyImageView(device, tr->view, nullptr);
            }
        }
        (void)textures.destroy(h);
    }
    sc.image_handles.clear();

    if (sc.swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device, sc.swapchain, nullptr);
        sc.swapchain = VK_NULL_HANDLE;
    }
    sc.image_acquired = false;
}

} // namespace astral::rhi::vk
