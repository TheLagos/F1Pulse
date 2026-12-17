#pragma once

#include <cstddef>
#include <optional>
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

/// Index of the interval that contains `distance_m` (both ends included); nullopt for none or a negative distance
/// (no pointer). Used to label only the hovered gap band (item 9).
auto interval_at(std::span<const Interval> intervals, double distance_m) -> std::optional<std::size_t>;

/// A point or direction in item pixels, y down.
struct Point
{
    double x{};
    double y{};

    auto operator==(const Point&) const -> bool = default;
};

struct Size
{
    double width{};
    double height{};
};

/// The point half way along `path` by length, and the unit direction of travel there.
struct ArcPoint
{
    Point at;
    Point tangent;
};

/// nullopt for a path with fewer than two points or no length.
auto arc_midpoint(std::span<const Point> path) -> std::optional<ArcPoint>;

/// Centres for the S1-S3 chips on the circuit map (item 8), with no per-circuit tuning. `track` is the closed lap in
/// item pixels; sector i runs from index `sector_begin[i]` to the next sector's first index (the last one to the end
/// of the lap). Each label is anchored at its sector's arc-length midpoint. Candidates sit along the outward normal
/// at several distances, with small shifts along the track. A candidate is rejected if its box comes closer than
/// `clearance` to any part of the track, other sectors included, or to a label already placed, or leaves `bounds`.
/// The nearest remaining candidate to the anchor wins. When none remains, the candidate farthest from the track is
/// used. Returns one centre per sector, or none without sectors.
auto place_sector_labels(std::span<const Point> track, std::span<const std::size_t> sector_begin,
                         std::span<const Size> sizes, Size bounds, double clearance) -> std::vector<Point>;

/// Whether two driver dots are close enough (`within` px) to draw as one split dot (item 6).
auto dots_merge(Point a, Point b, double within) -> bool;
} // namespace f1_pulse::gui
