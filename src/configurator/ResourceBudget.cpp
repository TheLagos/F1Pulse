#include "ResourceBudget.hpp"

#include <algorithm>
#include <limits>

namespace f1_pulse::config
{
namespace
{
constexpr uint64_t GiB = uint64_t{1} << 30;

auto make_budget(uint64_t available, uint64_t minimum_reserve) -> MemoryBudget
{
    // Splitting the dividend avoids an overflowing product, even at the largest uint64_t.
    const auto percent = (available / 100) * 15 + ((available % 100) * 15 + 99) / 100;
    const auto reserve = std::max(minimum_reserve, percent);
    return {available, reserve, available > reserve ? available - reserve : 0};
}
} // namespace

auto estimate_model_bytes(uint64_t file_bytes) -> Result<uint64_t>
{
    const auto quotient = file_bytes / 5;
    const auto tail = ((file_bytes % 5) * 6 + 4) / 5;
    if (quotient > (std::numeric_limits<uint64_t>::max() - GiB - tail) / 6)
    {
        return std::unexpected(ConfigError{ConfigCode::ArithmeticOverflow, "Model byte estimate overflowed."});
    }
    return quotient * 6 + tail + GiB;
}

auto assess_host_ram(std::optional<uint64_t> available_ram, uint64_t file_bytes) -> Result<HostRamAssessment>
{
    if (!available_ram)
    {
        return std::unexpected(ConfigError{ConfigCode::UnknownResources, "Effective available RAM is unknown."});
    }
    const auto required = estimate_model_bytes(file_bytes);
    if (!required)
    {
        return std::unexpected(required.error());
    }
    const auto ram = make_budget(*available_ram, 2 * GiB);
    if (*required > ram.budget)
    {
        return std::unexpected(ConfigError{ConfigCode::InsufficientResources,
                                           "Insufficient available RAM after reserve.", ram, *required,
                                           *required - ram.budget});
    }
    return HostRamAssessment{ram, *required};
}

auto verified_gpu_index(const BackendInfo& backends) -> std::expected<std::size_t, GpuReason>
{
    std::optional<std::size_t> dedicated;
    bool shared = false;
    bool unverified = false;
    for (std::size_t index = 0; index < backends.devices.size(); ++index)
    {
        switch (backends.devices[index].kind)
        {
        case DeviceKind::DedicatedGpu:
            if (dedicated)
            {
                return std::unexpected(GpuReason::MultipleDevices);
            }
            dedicated = index;
            break;
        case DeviceKind::SharedGpu:
            shared = true;
            break;
        case DeviceKind::Other:
            unverified = true;
            break;
        case DeviceKind::Cpu:
            break;
        }
    }
    if (unverified)
    {
        return std::unexpected(GpuReason::UnverifiedAccelerator);
    }
    if (!dedicated)
    {
        return std::unexpected(shared ? GpuReason::SharedMemory : GpuReason::NoAccelerator);
    }
    if (!backends.devices[*dedicated].free_bytes)
    {
        return std::unexpected(GpuReason::UnknownVram);
    }
    return *dedicated;
}

auto assess_gpu_budget(const BackendInfo& backends, uint64_t required) -> GpuAssessment
{
    const auto gpu = verified_gpu_index(backends);
    if (!gpu)
    {
        return {std::unexpected(gpu.error()), {}};
    }
    const auto vram = make_budget(*backends.devices[*gpu].free_bytes, GiB);
    if (required > vram.budget)
    {
        return {std::unexpected(GpuReason::InsufficientVram), vram};
    }
    return {*gpu, vram};
}

auto describe_gpu_reason(GpuReason reason) -> std::string_view
{
    switch (reason)
    {
    case GpuReason::Fits:
        return "one verified dedicated GPU fits the estimated budget";
    case GpuReason::NoAccelerator:
        return "no compiled accelerator exposed a usable device";
    case GpuReason::UnknownVram:
        return "free dedicated VRAM is unknown";
    case GpuReason::SharedMemory:
        return "the GPU uses shared memory";
    case GpuReason::MultipleDevices:
        return "multiple dedicated GPUs are exposed";
    case GpuReason::InsufficientVram:
        return "insufficient free VRAM after reserve";
    case GpuReason::UnverifiedAccelerator:
        return "the accelerator inventory is unverified";
    }
    return "GPU eligibility is unknown";
}

auto assess_resources(const ModelInfo& model, const HardwareInfo& hardware, const BackendInfo& backends)
    -> Result<ResourceAssessment>
{
    if (model.path.empty() || model.file_bytes == 0 || model.architecture.empty() || !model.training_context ||
        *model.training_context < MinContext)
    {
        return std::unexpected(ConfigError{
            ConfigCode::UnsupportedModel, "Model metadata must establish a training context of at least 1024 tokens."});
    }
    const auto host = assess_host_ram(hardware.effective_available_ram, model.file_bytes);
    if (!host)
    {
        return std::unexpected(host.error());
    }
    const auto gpu = assess_gpu_budget(backends, host->required);
    const auto reason = gpu.device_index ? GpuReason::Fits : gpu.device_index.error();
    return ResourceAssessment{host->ram, host->required, gpu.vram, reason};
}
} // namespace f1_pulse::config
