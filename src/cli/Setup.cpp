#include "Setup.hpp"

#include "configurator/ConfigAdvisor.hpp"
#include "configurator/ConfigValidator.hpp"
#include "configurator/ModelInspector.hpp"
#include "configurator/ResourceBudget.hpp"

#include <iomanip>
#include <istream>
#include <ostream>
#include <sstream>
#include <system_error>
#include <utility>

namespace f1_pulse::cli
{
namespace
{
auto display_path(const std::filesystem::path& path) -> std::string
{
    try
    {
        const auto utf8 = path.u8string();
        return {utf8.begin(), utf8.end()};
    }
    catch (const std::system_error&)
    {
        return "<path cannot be displayed as UTF-8>";
    }
}

auto display_bytes(std::optional<uint64_t> bytes) -> std::string
{
    if (!bytes)
    {
        return "unknown";
    }
    std::ostringstream out;
    out << std::fixed << std::setprecision(2) << static_cast<double>(*bytes) / (uint64_t{1} << 30) << " GiB (" << *bytes
        << " bytes)";
    return out.str();
}

void show_hardware(const config::HardwareInfo& hardware, const config::BackendInfo& backends, std::ostream& out)
{
    out << "CPU: " << hardware.cpu_name.value_or("unknown");
    if (hardware.effective_logical_cores)
    {
        out << ", " << *hardware.effective_logical_cores << " effective logical cores";
    }
    if (hardware.effective_physical_cores)
    {
        out << ", " << *hardware.effective_physical_cores << " effective physical cores";
    }
    out << "\nEffective available RAM: " << display_bytes(hardware.effective_available_ram)
        << "\nHost RAM available / total: " << display_bytes(hardware.host_available_ram) << " / "
        << display_bytes(hardware.host_total_ram) << "\n";
    if (hardware.process_memory_limit)
    {
        out << "Limiting cgroup usage / limit: " << display_bytes(hardware.process_memory_usage) << " / "
            << display_bytes(hardware.process_memory_limit) << "\n";
    }
    for (const auto& device : backends.devices)
    {
        out << "Backend: " << device.name;
        switch (device.kind)
        {
        case config::DeviceKind::Cpu:
            out << " (CPU)";
            break;
        case config::DeviceKind::DedicatedGpu:
            out << " (dedicated GPU, free VRAM " << display_bytes(device.free_bytes) << ")";
            break;
        case config::DeviceKind::SharedGpu:
            out << " (shared-memory GPU)";
            break;
        case config::DeviceKind::Other:
            out << " (unverified accelerator)";
            break;
        }
        out << "\n";
    }
}

void show_configuration(const config::ConfigurationResult& result, std::ostream& out)
{
    const auto& resources = result.resources;
    out << "Context: " << result.config.context_size << " tokens | Threads: " << result.config.threads
        << " | Mode: " << (result.mode == config::GpuMode::FullGpu ? "full GPU candidate" : "CPU") << "\n";
    if (result.mode == config::GpuMode::Cpu && resources.gpu_reason == config::GpuReason::Fits)
    {
        out << "CPU selected in settings.\n";
    }
    else
    {
        out << "GPU decision: " << config::describe_gpu_reason(resources.gpu_reason) << "\n";
    }
    out << "Model estimate: " << display_bytes(resources.required)
        << "\nRAM reserve: " << display_bytes(resources.ram.reserve)
        << " | RAM budget: " << display_bytes(resources.ram.budget) << "\n";
    if (resources.vram)
    {
        out << "VRAM reserve: " << display_bytes(resources.vram->reserve)
            << " | VRAM budget: " << display_bytes(resources.vram->budget) << "\n";
    }
    if (result.topology_unknown)
    {
        out << "Effective CPU topology is unknown. The automatic profile uses one thread.\n";
    }
    if (result.config.threads <= 2)
    {
        out << "Low thread counts may make generation slow.\n";
    }
}

void show_error(const config::ConfigError& error, std::ostream& out)
{
    out << "Configuration refused: " << error.message << "\n";
    if (error.memory)
    {
        out << "Available RAM: " << display_bytes(error.memory->available)
            << " | Reserve: " << display_bytes(error.memory->reserve)
            << " | Required: " << display_bytes(error.required) << " | Shortfall: " << display_bytes(error.shortfall)
            << "\n";
    }
}

auto edit(const config::ConfigurationResult& current, const config::ModelInfo& model,
          const config::HardwareInfo& hardware, const config::BackendInfo& backends, std::istream& input,
          std::ostream& output) -> config::Result<std::optional<config::ConfigurationResult>>
{
    std::string context, threads, layers;
    output << "Context in tokens (Enter keeps " << current.config.context_size << "): " << std::flush;
    if (!std::getline(input, context))
    {
        return std::nullopt;
    }
    output << "Threads (Enter keeps " << current.config.threads << "): " << std::flush;
    if (!std::getline(input, threads))
    {
        return std::nullopt;
    }
    output << "GPU layers (0 CPU, -1 full GPU, Enter keeps " << current.config.gpu_layers << "): " << std::flush;
    if (!std::getline(input, layers))
    {
        return std::nullopt;
    }
    const auto preferences = config::parse_preferences(context, threads, layers);
    if (!preferences)
    {
        return std::unexpected(preferences.error());
    }
    auto candidate = current.config;
    candidate.context_size = preferences->context.value_or(candidate.context_size);
    candidate.threads = preferences->threads.value_or(candidate.threads);
    if (preferences->gpu_mode)
    {
        candidate.gpu_layers = *preferences->gpu_mode == config::GpuMode::FullGpu ? -1 : 0;
    }
    auto validated = config::validate(model, hardware, backends, candidate);
    if (!validated)
    {
        return std::unexpected(std::move(validated.error()));
    }
    return std::move(*validated);
}

} // namespace

auto select_model(const std::optional<std::filesystem::path>& positional, const std::filesystem::path& default_path,
                  bool interactive, std::istream& input, std::ostream& output)
    -> config::Result<std::optional<std::filesystem::path>>
{
    if (positional)
    {
        return positional;
    }
    if (!interactive)
    {
        return default_path;
    }
    output << "GGUF path (Enter for " << display_path(default_path) << ", :quit to cancel): " << std::flush;
    std::string path;
    if (!std::getline(input, path) || path == ":quit")
    {
        return std::nullopt;
    }
    if (path.empty())
    {
        return default_path;
    }
    if (path.find('\0') == std::string::npos)
    {
        try
        {
            return std::filesystem::path(std::u8string(path.begin(), path.end()));
        }
        catch (const std::system_error&)
        {
            // Report encoding failures with the same typed result as other invalid paths.
        }
    }
    return std::unexpected(config::ConfigError{config::ConfigCode::InvalidPath, "The GGUF path is invalid."});
}

auto initialize_once(ai::IAIEngine& engine, const ai::EngineConfig& configuration)
    -> std::expected<void, ai::EngineError>
{
    return engine.init(configuration);
}

auto run_setup(ai::IAIEngine& engine, const std::optional<std::filesystem::path>& positional,
               const std::filesystem::path& default_path, bool interactive,
               const std::function<SetupResources()>& read_resources,
               const std::function<std::optional<uint64_t>()>& read_effective_ram, std::istream& input,
               std::ostream& output, std::ostream& errors) -> StartupStatus
{
    const bool wizard = interactive && !positional;
    for (;;)
    {
        auto [hardware, backends] = read_resources();
        show_hardware(hardware, backends, output);
        const auto selection = select_model(positional, default_path, wizard, input, output);
        if (selection && !*selection)
        {
            return StartupStatus::Cancelled;
        }
        const auto model = selection.and_then(
            [&](const auto& path) -> config::Result<config::ModelInfo>
            {
                if (wizard)
                {
                    hardware.effective_available_ram = read_effective_ram();
                }
                // Even the smallest nonempty model must fit before buffering its metadata.
                if (const auto minimum = config::assess_host_ram(hardware.effective_available_ram, 1); !minimum)
                {
                    return std::unexpected(minimum.error());
                }
                return config::inspect_model(*path);
            });
        auto profile = model ? config::recommend(*model, hardware, backends) : std::unexpected(model.error());
        if (!profile)
        {
            show_error(profile.error(), errors);
        }
        else
        {
            output << "GGUF " << model->version << " | Architecture: " << model->architecture
                   << " | Training context: " << *model->training_context
                   << " | Size: " << display_bytes(model->file_bytes) << "\n";
            output << "Chat prompts use the Llama 3 template. Check compatibility with this model.\n";
            output << "The estimate can change and does not guarantee a successful allocation.\n";
            show_configuration(*profile, output);
            while (wizard)
            {
                output << "[A] Accept, [E] Edit, [Q] Quit: " << std::flush;
                std::string answer;
                if (!std::getline(input, answer) || answer == "q" || answer == "Q")
                {
                    return StartupStatus::Cancelled;
                }
                if (answer == "a" || answer == "A")
                {
                    break;
                }
                if (answer == "e" || answer == "E")
                {
                    auto updated = edit(*profile, *model, hardware, backends, input, output);
                    if (!updated)
                    {
                        show_error(updated.error(), errors);
                    }
                    else if (*updated)
                    {
                        profile = std::move(**updated);
                        show_configuration(*profile, output);
                    }
                    else
                    {
                        return StartupStatus::Cancelled;
                    }
                }
            }

            if (wizard)
            {
                hardware.effective_available_ram = read_effective_ram();
            }
            const auto accepted = config::validate(*model, hardware, backends, profile->config);
            if (!accepted)
            {
                show_error(accepted.error(), errors);
            }
            else
            {
                output << "Loading model: " << display_path(accepted->config.model_path) << "\n";
                const auto started = initialize_once(engine, accepted->config);
                if (started)
                {
                    return StartupStatus::Ready;
                }
                errors << "Failed to initialize model: " << started.error().message << "\n";
            }
        }
        if (!wizard)
        {
            return StartupStatus::Failed;
        }
        output << "[R] Reconfigure or [Q] Quit: " << std::flush;
        std::string answer;
        if (!std::getline(input, answer))
        {
            return input.eof() ? StartupStatus::Cancelled : StartupStatus::Failed;
        }
        if (answer != "r" && answer != "R")
        {
            return StartupStatus::Failed;
        }
    }
}

auto run_setup(ai::IAIEngine& engine, const std::optional<std::filesystem::path>& positional,
               const std::filesystem::path& default_path, bool interactive, const config::HardwareInfo& hardware,
               const config::BackendInfo& backends, std::istream& input, std::ostream& output, std::ostream& errors)
    -> StartupStatus
{
    return run_setup(
        engine, positional, default_path, interactive, [&] { return SetupResources{hardware, backends}; },
        [&] { return hardware.effective_available_ram; }, input, output, errors);
}
} // namespace f1_pulse::cli
