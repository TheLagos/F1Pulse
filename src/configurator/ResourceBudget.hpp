#pragma once

#include "ConfigTypes.hpp"

#include <cstddef>
#include <string_view>

namespace f1_pulse::config
{
auto verified_gpu_index(const BackendInfo& backends) -> std::expected<std::size_t, GpuReason>;
auto describe_gpu_reason(GpuReason reason) -> std::string_view;

auto assess_resources(const ModelInfo& model, const HardwareInfo& hardware, const BackendInfo& backends)
    -> Result<ResourceAssessment>;
} // namespace f1_pulse::config
