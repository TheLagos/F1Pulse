#include "gui/ChartGeometry.hpp"

#include <algorithm>
#include <optional>

namespace f1_pulse::gui
{
auto brake_intervals(std::span<const double> distance_m, std::span<const double> value) -> std::vector<Interval>
{
    constexpr double on_threshold = 0.5;
    const auto count = std::min(distance_m.size(), value.size());
    std::vector<Interval> intervals;
    std::optional<double> start;
    for (std::size_t i = 0; i < count; ++i)
    {
        const bool on = value[i] >= on_threshold;
        if (on && !start)
        {
            start = distance_m[i];
        }
        else if (!on && start)
        {
            intervals.push_back({*start, distance_m[i]});
            start.reset();
        }
    }
    if (start)
    {
        intervals.push_back({*start, distance_m[count - 1]});
    }
    return intervals;
}
} // namespace f1_pulse::gui
