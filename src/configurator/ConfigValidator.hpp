#pragma once

#include "ConfigTypes.hpp"

#include <string_view>

namespace f1_pulse::config
{
auto parse_preferences(std::string_view context, std::string_view threads, std::string_view layers)
    -> Result<UserPreferences>;
auto validate(const ModelInfo& model, const HardwareInfo& hardware, const BackendInfo& backends,
              const ai::EngineConfig& candidate) -> Result<ConfigurationResult>;
} // namespace f1_pulse::config
