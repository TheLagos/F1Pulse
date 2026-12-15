#pragma once

#include <span>
#include <vector>

namespace f1_pulse::gui
{
/// A stretch of the lap in metres, [start_m, end_m).
struct Interval
{
    double start_m{};
    double end_m{};

    auto operator==(const Interval&) const -> bool = default;
};

/// The stretches where the brake is on (value >= 0.5) for the brake lanes (UI-SPEC §6.1). Each sample holds until
/// the next one, as telemetry::Lookup::Step does; a run that is still on at the last sample ends there, so a blip on
/// the last sample is a zero-width stretch. Only the common prefix of `distance_m` and `value` is read; no smoothing.
auto brake_intervals(std::span<const double> distance_m, std::span<const double> value) -> std::vector<Interval>;
} // namespace f1_pulse::gui
