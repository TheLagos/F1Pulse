#pragma once

#include "ConfigTypes.hpp"

namespace f1_pulse::config::detail
{
inline auto classify_dedicated_vulkan_device(const void* device, const void* host_buffer_device) -> DeviceKind
{
    return device != nullptr && device == host_buffer_device ? DeviceKind::DedicatedGpu : DeviceKind::Other;
}
} // namespace f1_pulse::config::detail
