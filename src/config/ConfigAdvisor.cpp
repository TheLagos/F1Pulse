#include "ConfigAdvisor.hpp"

namespace f1_pulse::config
{
auto recommend(const ModelInfo&, const HardwareInfo&, const BackendInfo&) -> Result<ConfigurationResult>
{
    return std::unexpected(ConfigError{ConfigCode::NotImplemented});
}
} // namespace f1_pulse::config
