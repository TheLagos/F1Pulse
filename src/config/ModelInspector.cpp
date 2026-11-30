#include "ModelInspector.hpp"

namespace f1_pulse::config
{
auto inspect_model(const std::filesystem::path&) -> Result<ModelInfo>
{
    return std::unexpected(ConfigError{ConfigCode::NotImplemented});
}
} // namespace f1_pulse::config
