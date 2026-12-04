#pragma once

#include "ConfigTypes.hpp"

#include <iosfwd>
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

#ifdef __linux__
struct CgroupMount
{
    std::filesystem::path root;
    std::filesystem::path directory;
};

auto resolve_cgroup(std::istream& mounts, const std::filesystem::path& member) -> std::optional<CgroupMount>;
#endif
} // namespace f1_pulse::config
