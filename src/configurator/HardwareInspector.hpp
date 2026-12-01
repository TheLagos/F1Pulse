#pragma once

#include "ConfigTypes.hpp"

#include <span>
#include <string_view>

namespace f1_pulse::config
{
struct CgroupMemoryReading
{
    std::optional<std::string_view> limit;
    std::optional<std::string_view> usage;
};

auto effective_ram(std::optional<uint64_t> host, std::span<const CgroupMemoryReading> cgroups) -> Result<uint64_t>;
auto inspect_hardware() -> HardwareInfo;
} // namespace f1_pulse::config
