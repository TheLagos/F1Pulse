#pragma once

#include <vector>

namespace f1_pulse::math
{
/// @brief Prototype similarity utility for future embedding-based vector retrieval, outside the current coursework.
float cosine_similarity(const std::vector<float>& a, const std::vector<float>& b);
} // namespace f1_pulse::math