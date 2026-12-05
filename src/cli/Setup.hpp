#pragma once

#include "configurator/ConfigTypes.hpp"

#include <functional>
#include <iosfwd>

namespace f1_pulse::cli
{
enum class StartupStatus
{
    Ready,
    Cancelled,
    Failed,
};

struct SetupResources
{
    config::HardwareInfo hardware;
    config::BackendInfo backends;
};

auto select_model(const std::optional<std::filesystem::path>& positional, const std::filesystem::path& default_path,
                  bool interactive, std::istream& input, std::ostream& output)
    -> config::Result<std::optional<std::filesystem::path>>;
auto initialize_once(ai::IAIEngine& engine, const ai::EngineConfig& configuration)
    -> std::expected<void, ai::EngineError>;
auto run_setup(ai::IAIEngine& engine, const std::optional<std::filesystem::path>& positional,
               const std::filesystem::path& default_path, bool interactive,
               const std::function<SetupResources()>& read_resources,
               const std::function<std::optional<uint64_t>()>& read_effective_ram, std::istream& input,
               std::ostream& output, std::ostream& errors) -> StartupStatus;
auto run_setup(ai::IAIEngine& engine, const std::optional<std::filesystem::path>& positional,
               const std::filesystem::path& default_path, bool interactive, const config::HardwareInfo& hardware,
               const config::BackendInfo& backends, std::istream& input, std::ostream& output, std::ostream& errors)
    -> StartupStatus;
} // namespace f1_pulse::cli
