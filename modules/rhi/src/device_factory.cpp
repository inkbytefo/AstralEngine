#include "astral/rhi/device.hpp"

#include "null/null_device.hpp"
#include "vulkan/vk_device.hpp"

namespace astral::rhi {

core::Result<std::unique_ptr<IDevice>> create_device(const DeviceDesc& desc) {
    switch (desc.backend) {
    case BackendType::Null:
        return detail::create_null_device(desc);
    case BackendType::Vulkan:
        return detail::create_vulkan_device(desc);
    }
    return core::Error::make(core::ErrorCode::InvalidArgument, "Unknown RHI backend type");
}

} // namespace astral::rhi
