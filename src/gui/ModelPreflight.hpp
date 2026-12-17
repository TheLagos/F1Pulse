#pragma once

#include "ai/IAIEngine.hpp"
#include "configurator/ConfigTypes.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>

namespace f1_pulse::gui
{
/// What the user asks a model load to use. Zero means automatic (the configurator's recommendation).
struct ModelRequest
{
    std::filesystem::path model;
    std::uint32_t context_tokens{};
    std::uint32_t cpu_threads{};
};

enum class LoadErrorKind
{
    UnsupportedModel, // not a Llama GGUF (E6, E14)
    NotEnoughMemory,  // the host RAM check refused the model (E7)
    ModelNotFound,    // no file at the path; the detail is the full path (E6)
    LoadFailed,       // any other failure: unreadable or invalid file, invalid settings, engine initialization
};

struct LoadError
{
    LoadErrorKind kind{LoadErrorKind::LoadFailed};
    std::string detail;
    std::optional<std::uint64_t> required{};  // bytes, for NotEnoughMemory: the model estimate plus the reserve
    std::optional<std::uint64_t> available{}; // bytes, for NotEnoughMemory
};

/// How the loader reads the host, matching cli::run_setup's inputs.
struct HostProbe
{
    std::function<config::HardwareInfo()> read_hardware;
    std::function<config::BackendInfo()> read_backends;
    std::function<std::optional<std::uint64_t>()> read_effective_ram;
};

/// A model path for loading that never depends on the working directory. An absolute path stays. A relative one
/// resolves under the first of `search_dirs` (the executable's folder, then the repository root in a development
/// build) where the file exists; when it exists nowhere, under the first folder, so an error names a full path.
auto resolve_model_path(const std::filesystem::path& path, std::span<const std::filesystem::path> search_dirs)
    -> std::filesystem::path;

/// Reads the real host through the configurator.
auto system_host_probe() -> HostProbe;

/// The GUI's model setup (TASK-008 deviation 4): the minimum RAM check, inspect_model, the architecture check,
/// assess_host_ram, recommend, the request's overrides, then validate with freshly read RAM. Without overrides the
/// result equals what cli::run_setup validates for the same inputs. Never touches an engine.
auto configure_model(const ModelRequest& request, const HostProbe& host)
    -> std::expected<config::ConfigurationResult, LoadError>;

/// configure_model, then initializes `engine` once with the validated configuration.
auto load_model(ai::IAIEngine& engine, const ModelRequest& request, const HostProbe& host)
    -> std::expected<config::ConfigurationResult, LoadError>;

/// One line for the log: the context, threads and mode a load uses.
auto describe_configuration(const config::ConfigurationResult& result) -> std::string;
} // namespace f1_pulse::gui
