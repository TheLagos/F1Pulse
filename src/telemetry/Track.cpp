#include "telemetry/Telemetry.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>

namespace f1_pulse::telemetry
{
auto track_outline(const TelemetryTrace& reference, std::size_t max_points) -> TrackOutline
{
    std::vector<TrackPoint> usable;
    usable.reserve(reference.samples.size());
    for (const auto& sample : reference.samples)
    {
        const auto& distance = sample.distance_metres;
        if (!distance || !sample.x || !sample.y || !std::isfinite(*distance) || !std::isfinite(*sample.x) ||
            !std::isfinite(*sample.y) || (!usable.empty() && !(*distance > usable.back().distance_m)))
        {
            continue;
        }
        usable.push_back({*sample.x, *sample.y, *distance});
    }

    TrackOutline outline;
    if (usable.empty())
    {
        return outline;
    }
    Bounds bounds{usable.front().x, usable.front().y, usable.front().x, usable.front().y};
    for (const auto& point : usable)
    {
        bounds.min_x = std::min(bounds.min_x, point.x);
        bounds.min_y = std::min(bounds.min_y, point.y);
        bounds.max_x = std::max(bounds.max_x, point.x);
        bounds.max_y = std::max(bounds.max_y, point.y);
    }
    outline.bounds = bounds;

    const auto limit = std::max<std::size_t>(max_points, 2);
    if (usable.size() <= limit)
    {
        outline.points = std::move(usable);
        return outline;
    }
    // Evenly spaced indices from 0 to size - 1; both ends are always included and indices strictly increase.
    outline.points.reserve(limit);
    const auto last = usable.size() - 1;
    for (std::size_t i = 0; i < limit; ++i)
    {
        outline.points.push_back(usable[(i * last + (limit - 1) / 2) / (limit - 1)]);
    }
    return outline;
}

auto point_at(const TrackOutline& outline, double distance_m) -> std::optional<TrackPoint>
{
    const auto& points = outline.points;
    if (points.empty() || !(distance_m >= points.front().distance_m) || !(distance_m <= points.back().distance_m))
    {
        return std::nullopt; // also rejects NaN
    }
    const auto after = std::upper_bound(points.begin(), points.end(), distance_m,
                                        [](double d, const TrackPoint& point) { return d < point.distance_m; });
    const auto& before = *std::prev(after);
    if (after == points.end() || before.distance_m == distance_m)
    {
        return TrackPoint{before.x, before.y, distance_m};
    }
    const double fraction = (distance_m - before.distance_m) / (after->distance_m - before.distance_m);
    return TrackPoint{before.x + fraction * (after->x - before.x), before.y + fraction * (after->y - before.y),
                      distance_m};
}
} // namespace f1_pulse::telemetry
