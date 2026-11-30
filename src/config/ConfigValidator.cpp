#include "ConfigValidator.hpp"

namespace f1_pulse::config
{
auto parse_preferences(std::string_view, std::string_view, std::string_view) -> Result<UserPreferences>
{
    return std::unexpected(ConfigError{ConfigCode::NotImplemented});
}

auto validate(const ModelInfo&, const HardwareInfo&, const BackendInfo&, const ai::EngineConfig&)
    -> Result<ConfigurationResult>
{
    return std::unexpected(ConfigError{ConfigCode::NotImplemented});
}
} // namespace f1_pulse::config
