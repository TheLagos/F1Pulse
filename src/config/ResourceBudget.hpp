#pragma once

#include "ConfigTypes.hpp"

namespace f1_pulse::config
{
auto assess_resources(const ModelInfo& model, const HardwareInfo& hardware, const BackendInfo& backends)
    -> Result<ResourceAssessment>;
} // namespace f1_pulse::config
