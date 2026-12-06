#pragma once

#include "ConfigTypes.hpp"

#include <cstddef>
#include <string_view>

namespace f1_pulse::config
{
struct HostRamAssessment
{
    MemoryBudget ram;
    uint64_t required;
};

struct GpuAssessment
{
    std::expected<std::size_t, GpuReason> device_index;
    std::optional<MemoryBudget> vram;
};

auto estimate_model_bytes(uint64_t file_bytes) -> Result<uint64_t>;
auto assess_host_ram(std::optional<uint64_t> available_ram, uint64_t file_bytes) -> Result<HostRamAssessment>;
auto verified_gpu_index(const BackendInfo& backends) -> std::expected<std::size_t, GpuReason>;
auto assess_gpu_budget(const BackendInfo& backends, uint64_t required) -> GpuAssessment;
auto describe_gpu_reason(GpuReason reason) -> std::string_view;

auto assess_resources(const ModelInfo& model, const HardwareInfo& hardware, const BackendInfo& backends)
    -> Result<ResourceAssessment>;
} // namespace f1_pulse::config
