find_package(Vulkan REQUIRED)
astral_fetch_volk()
astral_fetch_vma()

astral_add_module(
    NAME rhi
    ALIAS Rhi
    SOURCES
        src/device_factory.cpp
        src/null/null_device.cpp
        src/vulkan/vk_vma_impl.cpp
        src/vulkan/vk_common.cpp
        src/vulkan/vk_bindless.cpp
        src/vulkan/vk_command_list.cpp
        src/vulkan/vk_transfer.cpp
        src/vulkan/vk_swapchain.cpp
        src/vulkan/vk_resources.cpp
        src/vulkan/vk_frame.cpp
        src/vulkan/vk_device.cpp
    PUBLIC_DEPS
        Astral::Core
    PRIVATE_VENDOR_DEPS
        Vulkan::Headers
        volk_headers
        GPUOpen::VulkanMemoryAllocator
)

# Treat third-party Vulkan/volk/VMA includes as SYSTEM so engine -Werror stays strict.
target_include_directories(astral_rhi SYSTEM PRIVATE
    $<TARGET_PROPERTY:Vulkan::Headers,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:volk_headers,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:GPUOpen::VulkanMemoryAllocator,INTERFACE_INCLUDE_DIRECTORIES>
)

target_compile_definitions(astral_rhi PRIVATE
    VK_NO_PROTOTYPES
)

astral_add_test(
    NAME rhi_unit_tests
    LABEL unit
    SOURCES
        tests/test_rhi_null.cpp
    DEPS
        Astral::Rhi
)

astral_add_test(
    NAME rhi_gpu_validation_tests
    LABEL gpu
    SOURCES
        tests/test_rhi_vulkan.cpp
    DEPS
        Astral::Rhi
)
