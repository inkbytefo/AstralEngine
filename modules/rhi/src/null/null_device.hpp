#pragma once

#include "astral/rhi/device.hpp"

#include <memory>

namespace astral::rhi::detail {

[[nodiscard]] core::Result<std::unique_ptr<IDevice>> create_null_device(const DeviceDesc& desc);

} // namespace astral::rhi::detail
