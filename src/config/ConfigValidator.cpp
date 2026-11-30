#include "ConfigValidator.hpp"
#include "ResourceBudget.hpp"

#include <charconv>

namespace f1_pulse::config
{
namespace
{
template <typename Integer>
auto parse_override(std::string_view text, std::string_view name) -> Result<std::optional<Integer>>
{
    const auto start = text.find_first_not_of(" \t\r\n");
    if (start == std::string_view::npos)
    {
        return std::nullopt;
    }
    text = text.substr(start, text.find_last_not_of(" \t\r\n") - start + 1);
    Integer value{};
    const auto end = text.data() + text.size();
    const auto [parsed_end, code] = std::from_chars(text.data(), end, value);
    if (code != std::errc{} || parsed_end != end)
    {
        return std::unexpected(
            ConfigError{ConfigCode::InvalidOverride, "Invalid integer for " + std::string(name) + "."});
    }
    return value;
}
} // namespace

auto parse_preferences(std::string_view context, std::string_view threads, std::string_view layers)
    -> Result<UserPreferences>
{
    const auto context_value = parse_override<uint32_t>(context, "context");
    if (!context_value)
    {
        return std::unexpected(context_value.error());
    }
    const auto thread_value = parse_override<uint32_t>(threads, "threads");
    if (!thread_value)
    {
        return std::unexpected(thread_value.error());
    }
    const auto layer_value = parse_override<int32_t>(layers, "GPU layers");
    if (!layer_value)
    {
        return std::unexpected(layer_value.error());
    }
    UserPreferences preferences{*context_value, *thread_value};
    if (*layer_value)
    {
        if (**layer_value != 0 && **layer_value != -1)
        {
            return std::unexpected(ConfigError{ConfigCode::InvalidOverride, "GPU layers must be 0 or -1."});
        }
        preferences.gpu_mode = **layer_value == -1 ? GpuMode::FullGpu : GpuMode::Cpu;
    }
    return preferences;
}

auto validate(const ModelInfo& model, const HardwareInfo& hardware, const BackendInfo& backends,
              const ai::EngineConfig& candidate) -> Result<ConfigurationResult>
{
    const auto resources = assess_resources(model, hardware, backends);
    if (!resources)
    {
        return std::unexpected(resources.error());
    }
    if (candidate.model_path != model.path)
    {
        return std::unexpected(ConfigError{ConfigCode::InvalidOverride, "Settings must apply to the inspected model."});
    }
    if (candidate.context_size < MinContext || candidate.context_size > MaxContext ||
        candidate.context_size > *model.training_context)
    {
        return std::unexpected(ConfigError{
            ConfigCode::InvalidOverride, "Context must be 1024 to 4096 tokens and within the model training context."});
    }
    const auto logical = hardware.effective_logical_cores.value_or(0);
    if (candidate.threads == 0 || candidate.threads > MaxThreads || (logical != 0 && candidate.threads > logical))
    {
        return std::unexpected(ConfigError{ConfigCode::InvalidOverride,
                                           "Threads must be 1 to 8 and within known effective logical CPU capacity."});
    }
    if (candidate.gpu_layers != 0 && candidate.gpu_layers != -1)
    {
        return std::unexpected(ConfigError{ConfigCode::InvalidOverride, "GPU layers must be 0 or -1."});
    }
    const auto mode = candidate.gpu_layers == -1 ? GpuMode::FullGpu : GpuMode::Cpu;
    if (mode == GpuMode::FullGpu && resources->gpu_reason != GpuReason::Fits)
    {
        return std::unexpected(
            ConfigError{ConfigCode::InvalidOverride,
                        "Full GPU unavailable: " + std::string(describe_gpu_reason(resources->gpu_reason))});
    }
    return ConfigurationResult{candidate, mode, *resources,
                               logical == 0 && hardware.effective_physical_cores.value_or(0) == 0};
}
} // namespace f1_pulse::config
