#pragma once

#include "ConfigTypes.hpp"

namespace f1_pulse::config
{
auto recommend(const ModelInfo& model, const HardwareInfo& hardware, const BackendInfo& backends)
    -> Result<ConfigurationResult>;
} // namespace f1_pulse::config
