#pragma once

#include "configurator/ConfigTypes.hpp"

#include <iosfwd>

namespace f1_pulse::cli
{
enum class StartupStatus
{
    Ready,
    Cancelled,
    Failed,
};

auto select_model(const std::optional<std::filesystem::path>& positional, const std::filesystem::path& default_path,
                  bool interactive, std::istream& input, std::ostream& output)
    -> config::Result<std::optional<std::filesystem::path>>;
auto initialize_once(ai::IAIEngine& engine, const ai::EngineConfig& configuration)
    -> std::expected<void, ai::EngineError>;
auto run_setup(ai::IAIEngine& engine, const std::optional<std::filesystem::path>& positional,
               const std::filesystem::path& default_path, bool interactive, const config::HardwareInfo& hardware,
               const config::BackendInfo& backends, std::istream& input, std::ostream& output, std::ostream& errors)
    -> StartupStatus;
} // namespace f1_pulse::cli
