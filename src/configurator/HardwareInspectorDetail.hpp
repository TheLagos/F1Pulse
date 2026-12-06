#pragma once

#include "HardwareInspector.hpp"

#ifdef __linux__
namespace f1_pulse::config::detail
{
void apply_cgroup(HardwareInfo& hardware, std::istream& mounts, const std::filesystem::path& member);
}
#endif
