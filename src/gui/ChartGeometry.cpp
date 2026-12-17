#include "gui/ChartGeometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <ranges>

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

auto interval_at(std::span<const Interval> intervals, double distance_m) -> std::optional<std::size_t>
{
    if (distance_m < 0.0)
    {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < intervals.size(); ++i)
    {
        if (distance_m >= intervals[i].start_m && distance_m <= intervals[i].end_m)
        {
            return i;
        }
    }
    return std::nullopt;
}

namespace
{
auto minus(Point a, Point b) -> Point
{
    return {a.x - b.x, a.y - b.y};
}

auto length(Point v) -> double
{
    return std::hypot(v.x, v.y);
}

/// Shortest distance from segment ab to the axis-aligned box [left, right] x [top, bottom]; 0 when they meet.
auto segment_box_distance(Point a, Point b, double left, double top, double right, double bottom) -> double
{
    const auto point_box = [&](Point p)
    {
        const double dx = std::max({left - p.x, 0.0, p.x - right});
        const double dy = std::max({top - p.y, 0.0, p.y - bottom});
        return std::hypot(dx, dy);
    };
    const auto point_segment = [&](Point p)
    {
        const Point ab = minus(b, a);
        const double span = ab.x * ab.x + ab.y * ab.y;
        const double t = span > 0.0 ? std::clamp(((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / span, 0.0, 1.0) : 0.0;
        return length(minus(p, {a.x + ab.x * t, a.y + ab.y * t}));
    };
    // Liang-Barsky: does the segment cross the box at all?
    double t0 = 0.0;
    double t1 = 1.0;
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    bool crosses = true;
    for (const auto& [p, q] : {std::pair{-dx, a.x - left}, std::pair{dx, right - a.x}, std::pair{-dy, a.y - top},
                               std::pair{dy, bottom - a.y}})
    {
        if (p == 0.0)
        {
            if (q < 0.0)
            {
                crosses = false;
            }
            continue;
        }
        const double r = q / p;
        if (p < 0.0)
        {
            t0 = std::max(t0, r);
        }
        else
        {
            t1 = std::min(t1, r);
        }
    }
    if (crosses && t0 <= t1)
    {
        return 0.0;
    }
    return std::min({point_box(a), point_box(b), point_segment({left, top}), point_segment({right, top}),
                     point_segment({left, bottom}), point_segment({right, bottom})});
}

/// Distance from the box of `size` centred at `c` to the closed `track`.
auto track_distance(std::span<const Point> track, Point c, Size size) -> double
{
    const double left = c.x - size.width / 2.0;
    const double right = c.x + size.width / 2.0;
    const double top = c.y - size.height / 2.0;
    const double bottom = c.y + size.height / 2.0;
    double best = std::numeric_limits<double>::max();
    for (std::size_t i = 0; i < track.size(); ++i)
    {
        best = std::min(best, segment_box_distance(track[i], track[(i + 1) % track.size()], left, top, right, bottom));
    }
    return best;
}

/// Positive when the closed loop turns counter-clockwise in its own frame (shoelace sum).
auto signed_area(std::span<const Point> track) -> double
{
    double sum = 0.0;
    for (std::size_t i = 0; i < track.size(); ++i)
    {
        const auto a = track[i];
        const auto b = track[(i + 1) % track.size()];
        sum += a.x * b.y - b.x * a.y;
    }
    return sum / 2.0;
}
} // namespace

auto arc_midpoint(std::span<const Point> path) -> std::optional<ArcPoint>
{
    double total = 0.0;
    for (std::size_t i = 1; i < path.size(); ++i)
    {
        total += length(minus(path[i], path[i - 1]));
    }
    if (path.size() < 2 || total <= 0.0)
    {
        return std::nullopt;
    }
    double left = total / 2.0;
    for (std::size_t i = 1; i < path.size(); ++i)
    {
        const Point step = minus(path[i], path[i - 1]);
        const double step_length = length(step);
        if (step_length <= 0.0)
        {
            continue;
        }
        if (left <= step_length || i + 1 == path.size())
        {
            const double t = std::min(left / step_length, 1.0);
            return ArcPoint{{path[i - 1].x + step.x * t, path[i - 1].y + step.y * t},
                            {step.x / step_length, step.y / step_length}};
        }
        left -= step_length;
    }
    return std::nullopt;
}

auto place_sector_labels(std::span<const Point> track, std::span<const std::size_t> sector_begin,
                         std::span<const Size> sizes, Size bounds, double clearance) -> std::vector<Point>
{
    std::vector<Point> placed;
    if (sector_begin.empty() || track.size() < 2 || sizes.size() < sector_begin.size())
    {
        return placed;
    }
    // The outward normal is to the right of travel on a counter-clockwise loop, to the left on a clockwise one.
    const double side = signed_area(track) >= 0.0 ? 1.0 : -1.0;
    constexpr std::array<double, 9> distances{0.0, 2.0, 4.0, 7.0, 10.0, 14.0, 19.0, 25.0, 32.0}; // beyond the box
    constexpr std::array<double, 7> shifts{0.0, -6.0, 6.0, -12.0, 12.0, -20.0, 20.0};            // along the track
    for (std::size_t sector = 0; sector < sector_begin.size(); ++sector)
    {
        const std::size_t begin = std::min(sector_begin[sector], track.size() - 1);
        const std::size_t end =
            sector + 1 < sector_begin.size() ? std::min(sector_begin[sector + 1], track.size() - 1) : track.size() - 1;
        const auto middle = arc_midpoint(track.subspan(begin, end >= begin ? end - begin + 1 : 1));
        const Size size = sizes[sector];
        const ArcPoint anchor = middle.value_or(ArcPoint{track[begin], {1.0, 0.0}});
        const Point tangent = anchor.tangent;
        const Point outward{tangent.y * side, -tangent.x * side};
        // Half the box's extent along the normal, so distance 0 puts the box's edge on the anchor.
        const double reach = std::abs(outward.x) * size.width / 2.0 + std::abs(outward.y) * size.height / 2.0;

        std::optional<Point> best;
        double best_distance = std::numeric_limits<double>::max();
        Point fallback = anchor.at;
        double fallback_clearance = -1.0;
        for (const double sign : {1.0, -1.0}) // outward first; inward only when outward has no room
        {
            for (const double distance : distances)
            {
                for (const double shift : shifts)
                {
                    const double along = reach + clearance + distance;
                    const Point c{anchor.at.x + outward.x * along * sign + tangent.x * shift,
                                  anchor.at.y + outward.y * along * sign + tangent.y * shift};
                    if (c.x - size.width / 2.0 < 0.0 || c.x + size.width / 2.0 > bounds.width ||
                        c.y - size.height / 2.0 < 0.0 || c.y + size.height / 2.0 > bounds.height)
                    {
                        continue;
                    }
                    const double gap = track_distance(track, c, size);
                    const bool clear_of_labels = std::ranges::all_of(
                        std::views::iota(std::size_t{0}, placed.size()),
                        [&](std::size_t other)
                        {
                            const Size o = sizes[other];
                            return std::abs(c.x - placed[other].x) >= (size.width + o.width) / 2.0 + clearance ||
                                   std::abs(c.y - placed[other].y) >= (size.height + o.height) / 2.0 + clearance;
                        });
                    if (clear_of_labels && gap > fallback_clearance)
                    {
                        fallback_clearance = gap;
                        fallback = c;
                    }
                    const double to_anchor = length(minus(c, anchor.at));
                    if (clear_of_labels && gap >= clearance && to_anchor < best_distance)
                    {
                        best = c;
                        best_distance = to_anchor;
                    }
                }
            }
            if (best)
            {
                break;
            }
        }
        placed.push_back(best.value_or(fallback));
    }
    return placed;
}

auto dots_merge(Point a, Point b, double within) -> bool
{
    return length(minus(a, b)) <= within;
}
} // namespace f1_pulse::gui
