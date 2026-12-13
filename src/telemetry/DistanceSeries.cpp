#include "telemetry/Telemetry.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>

namespace f1_pulse::telemetry
{
namespace
{
auto channel_value(const TelemetrySample& sample, Channel channel) -> std::optional<double>
{
    switch (channel)
    {
    case Channel::Speed:
        return sample.speed_kmh;
    case Channel::Throttle:
        return sample.throttle_percent;
    case Channel::Brake:
        return sample.brake_active.transform([](bool active) { return active ? 1.0 : 0.0; });
    case Channel::PositionX:
        return sample.x;
    case Channel::PositionY:
        return sample.y;
    }
    return std::nullopt;
}
} // namespace

auto distance_series(const TelemetryTrace& trace, Channel channel) -> DistanceSeries
{
    DistanceSeries series;
    series.distance_m.reserve(trace.samples.size());
    series.value.reserve(trace.samples.size());
    for (const auto& sample : trace.samples)
    {
        const auto value = channel_value(sample, channel);
        const auto& distance = sample.distance_metres;
        const bool usable = distance && value && std::isfinite(*distance) && *distance >= 0.0 &&
                            (series.distance_m.empty() || *distance > series.distance_m.back());
        if (!usable)
        {
            ++series.dropped;
            continue;
        }
        series.distance_m.push_back(*distance);
        series.value.push_back(*value);
    }
    return series;
}

auto value_at(const DistanceSeries& series, double distance_m, Lookup lookup) -> std::optional<double>
{
    const auto& distances = series.distance_m;
    if (distances.empty() || distances.size() != series.value.size() || !(distance_m >= distances.front()) ||
        !(distance_m <= distances.back()))
    {
        return std::nullopt; // also rejects NaN
    }
    // First sample strictly after the distance; the one before it is at or before the distance.
    const auto after = std::upper_bound(distances.begin(), distances.end(), distance_m);
    const auto at_or_before = static_cast<std::size_t>(std::distance(distances.begin(), after)) - 1;
    if (lookup == Lookup::Step || after == distances.end() || distances[at_or_before] == distance_m)
    {
        return series.value[at_or_before];
    }
    const auto next = at_or_before + 1;
    const double fraction = (distance_m - distances[at_or_before]) / (distances[next] - distances[at_or_before]);
    return series.value[at_or_before] + fraction * (series.value[next] - series.value[at_or_before]);
}

auto sector_boundaries(const TelemetryTrace& trace, std::optional<double> s1_seconds, std::optional<double> s2_seconds)
    -> std::optional<std::array<double, 2>>
{
    if (!s1_seconds || !s2_seconds || !(*s1_seconds > 0.0) || !(*s2_seconds > 0.0) ||
        !std::isfinite(*s1_seconds + *s2_seconds))
    {
        return std::nullopt;
    }
    const std::array targets{*s1_seconds, *s1_seconds + *s2_seconds};
    std::array<double, 2> boundaries{};
    std::size_t found = 0;
    std::optional<double> start_time;
    double previous_time = 0.0;
    double previous_distance = 0.0;
    for (const auto& sample : trace.samples)
    {
        const auto& time = sample.time_seconds;
        const auto& distance = sample.distance_metres;
        if (!time || !distance || !std::isfinite(*time) || !std::isfinite(*distance))
        {
            continue;
        }
        if (!start_time)
        {
            start_time = *time;
            previous_time = 0.0;
            previous_distance = *distance;
            continue;
        }
        const double elapsed = *time - *start_time;
        if (elapsed < previous_time || *distance <= previous_distance)
        {
            continue;
        }
        while (found < targets.size() && targets[found] <= elapsed)
        {
            const double span = elapsed - previous_time;
            const double fraction = span > 0.0 ? (targets[found] - previous_time) / span : 1.0;
            boundaries[found] = previous_distance + fraction * (*distance - previous_distance);
            ++found;
        }
        if (found == targets.size())
        {
            return boundaries;
        }
        previous_time = elapsed;
        previous_distance = *distance;
    }
    return std::nullopt;
}

auto sample_gaps(const DistanceSeries& series, double min_gap_m) -> std::vector<Span>
{
    std::vector<Span> gaps;
    const auto& distances = series.distance_m;
    for (std::size_t i = 1; i < distances.size(); ++i)
    {
        if (distances[i] - distances[i - 1] >= min_gap_m)
        {
            gaps.push_back({distances[i - 1], distances[i]});
        }
    }
    return gaps;
}
} // namespace f1_pulse::telemetry
