#include "ConfigAdvisor.hpp"
#include "ResourceBudget.hpp"

#include <algorithm>

namespace f1_pulse::config
{
auto recommend(const ModelInfo& model, const HardwareInfo& hardware, const BackendInfo& backends)
    -> Result<ConfigurationResult>
{
    const auto resources = assess_resources(model, hardware, backends);
    if (!resources)
    {
        return std::unexpected(resources.error());
    }
    uint32_t context = MinContext;
    for (const auto preset : {MaxContext, 2048U, MinContext})
    {
        if (preset <= *model.training_context)
        {
            context = preset;
            break;
        }
    }
    const auto logical = hardware.effective_logical_cores.value_or(0);
    const auto physical = hardware.effective_physical_cores.value_or(0);
    auto threads = physical != 0 ? physical : logical;
    if (logical != 0)
    {
        threads = std::min(threads, logical);
    }
    threads = std::clamp(threads, 1U, MaxThreads);
    const auto full_gpu = resources->gpu_reason == GpuReason::Fits;
    return ConfigurationResult{ai::EngineConfig{model.path, context, full_gpu ? -1 : 0, threads},
                               full_gpu ? GpuMode::FullGpu : GpuMode::Cpu, *resources, physical == 0 && logical == 0};
}
} // namespace f1_pulse::config
