#include "Setup.hpp"

namespace f1_pulse::cli
{
auto select_model(const std::optional<std::filesystem::path>&, const std::filesystem::path&, bool, std::istream&,
                  std::ostream&) -> config::Result<std::optional<std::filesystem::path>>
{
    return std::unexpected(config::ConfigError{config::ConfigCode::NotImplemented});
}

auto initialize_once(ai::IAIEngine&, const ai::EngineConfig&) -> std::expected<void, ai::EngineError>
{
    return {};
}

auto run_setup(ai::IAIEngine&, const std::optional<std::filesystem::path>&, const std::filesystem::path&, bool,
               const config::HardwareInfo&, const config::BackendInfo&, std::istream&, std::ostream&, std::ostream&)
    -> StartupStatus
{
    return StartupStatus::Cancelled;
}
} // namespace f1_pulse::cli
