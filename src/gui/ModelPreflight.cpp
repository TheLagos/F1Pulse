#include "gui/ModelPreflight.hpp"

#include "cli/Setup.hpp"
#include "configurator/BackendInspector.hpp"
#include "configurator/ConfigAdvisor.hpp"
#include "configurator/ConfigValidator.hpp"
#include "configurator/HardwareInspector.hpp"
#include "configurator/ModelInspector.hpp"
#include "configurator/ResourceBudget.hpp"

#include <system_error>
#include <utility>

namespace f1_pulse::gui
{
namespace
{
/// The prompt template is Llama 3's, so only the llama architecture can be used.
constexpr std::string_view supported_architecture = "llama";

auto to_load_error(const config::ConfigError& error) -> LoadError
{
    if (error.code == config::ConfigCode::InsufficientResources && error.memory)
    {
        // The check refuses when the estimate exceeds the free RAM minus the reserve. Report the estimate plus the
        // reserve, so the card's "needs" figure is the one compared with the free RAM and always exceeds it.
        const auto required = error.required ? std::optional{*error.required + error.memory->reserve} : std::nullopt;
        return {LoadErrorKind::NotEnoughMemory, error.message, required, error.memory->available};
    }
    if (error.code == config::ConfigCode::UnsupportedModel)
    {
        return {LoadErrorKind::UnsupportedModel, error.message};
    }
    return {LoadErrorKind::LoadFailed, error.message};
}

/// The minimum check refuses before any metadata is read. Report the estimate for the whole file when its size is
/// known, so the numbers name what the chosen model needs.
auto minimum_ram_error(const std::filesystem::path& model, std::optional<std::uint64_t> available,
                       const config::ConfigError& minimum) -> LoadError
{
    std::error_code error;
    const auto file_bytes = std::filesystem::file_size(model, error);
    if (!error && file_bytes > 0)
    {
        if (const auto full = config::assess_host_ram(available, file_bytes); !full)
        {
            return to_load_error(full.error());
        }
    }
    return to_load_error(minimum);
}
} // namespace

auto resolve_model_path(const std::filesystem::path& path, std::span<const std::filesystem::path> search_dirs)
    -> std::filesystem::path
{
    if (path.empty() || path.is_absolute() || search_dirs.empty())
    {
        return path;
    }
    for (const auto& dir : search_dirs)
    {
        std::error_code error;
        if (const auto candidate = dir / path; std::filesystem::exists(candidate, error))
        {
            return candidate;
        }
    }
    return search_dirs.front() / path;
}

auto system_host_probe() -> HostProbe
{
    return {[] { return config::inspect_hardware(); }, [] { return config::inspect_backends(); },
            [] { return config::inspect_hardware().effective_available_ram; }};
}

auto configure_model(const ModelRequest& request, const HostProbe& host)
    -> std::expected<config::ConfigurationResult, LoadError>
{
    // A missing file is its own error, before any RAM or metadata check: the card names the full path (item 11).
    std::error_code missing;
    if (!request.model.empty() && !std::filesystem::exists(request.model, missing) && !missing)
    {
        const auto path = request.model.u8string();
        return std::unexpected(LoadError{LoadErrorKind::ModelNotFound, std::string(path.begin(), path.end())});
    }

    // The same reads, in the same order, as cli::run_setup.
    auto hardware = host.read_hardware();
    const auto backends = host.read_backends();
    hardware.effective_available_ram = host.read_effective_ram();
    // Even the smallest nonempty model must fit before buffering its metadata.
    if (const auto minimum = config::assess_host_ram(hardware.effective_available_ram, 1); !minimum)
    {
        return std::unexpected(minimum_ram_error(request.model, hardware.effective_available_ram, minimum.error()));
    }

    const auto model = config::inspect_model(request.model);
    if (!model)
    {
        return std::unexpected(to_load_error(model.error()));
    }
    if (model->architecture != supported_architecture)
    {
        return std::unexpected(
            LoadError{LoadErrorKind::UnsupportedModel, "The model architecture is " + model->architecture +
                                                           ". F1Pulse needs a Llama 3.x Instruct GGUF."});
    }
    if (const auto ram = config::assess_host_ram(hardware.effective_available_ram, model->file_bytes); !ram)
    {
        return std::unexpected(to_load_error(ram.error()));
    }

    const auto profile = config::recommend(*model, hardware, backends);
    if (!profile)
    {
        return std::unexpected(to_load_error(profile.error()));
    }
    auto candidate = profile->config;
    if (request.context_tokens != 0)
    {
        candidate.context_size = request.context_tokens;
    }
    if (request.cpu_threads != 0)
    {
        candidate.threads = request.cpu_threads;
    }

    hardware.effective_available_ram = host.read_effective_ram();
    auto accepted = config::validate(*model, hardware, backends, candidate);
    if (!accepted)
    {
        return std::unexpected(to_load_error(accepted.error()));
    }
    return std::move(*accepted);
}

auto load_model(ai::IAIEngine& engine, const ModelRequest& request, const HostProbe& host)
    -> std::expected<config::ConfigurationResult, LoadError>
{
    auto configured = configure_model(request, host);
    if (!configured)
    {
        return configured;
    }
    if (const auto started = cli::initialize_once(engine, configured->config); !started)
    {
        return std::unexpected(
            LoadError{LoadErrorKind::LoadFailed, "Failed to initialize model: " + started.error().message});
    }
    return configured;
}

auto describe_configuration(const config::ConfigurationResult& result) -> std::string
{
    return "Context: " + std::to_string(result.config.context_size) +
           " tokens | Threads: " + std::to_string(result.config.threads) +
           " | Mode: " + (result.mode == config::GpuMode::FullGpu ? "full GPU candidate" : "CPU");
}
} // namespace f1_pulse::gui
