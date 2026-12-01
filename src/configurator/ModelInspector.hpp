#pragma once

#include "ConfigTypes.hpp"

namespace f1_pulse::config
{
auto inspect_model(const std::filesystem::path& path) -> Result<ModelInfo>;
} // namespace f1_pulse::config
