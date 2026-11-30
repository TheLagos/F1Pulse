#include "ResourceBudget.hpp"

namespace f1_pulse::config
{
auto assess_resources(const ModelInfo&, const HardwareInfo&, const BackendInfo&) -> Result<ResourceAssessment>
{
    return std::unexpected(ConfigError{ConfigCode::NotImplemented});
}
} // namespace f1_pulse::config
