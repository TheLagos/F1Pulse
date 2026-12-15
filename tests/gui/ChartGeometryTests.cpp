#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "gui/ChartGeometry.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <vector>

namespace
{
using f1_pulse::gui::arc_midpoint;
using f1_pulse::gui::brake_intervals;
using f1_pulse::gui::dots_merge;
using f1_pulse::gui::Interval;
using f1_pulse::gui::interval_at;
using f1_pulse::gui::place_sector_labels;
using f1_pulse::gui::Point;
using f1_pulse::gui::Size;

constexpr double clearance = 4.0;
const Size chip{22.0, 16.0};
const std::vector<Size> chips{chip, chip, chip};

/// Shortest distance from segment ab to the box of `size` centred at `c`; 0 when they touch or cross.
auto segment_box_distance(Point a, Point b, Point c, Size size) -> double
{
    const double left = c.x - size.width / 2.0;
    const double right = c.x + size.width / 2.0;
    const double top = c.y - size.height / 2.0;
    const double bottom = c.y + size.height / 2.0;
    // Sample the segment finely: plenty for a test oracle at these sizes.
    double best = 1e300;
    for (int i = 0; i <= 400; ++i)
    {
        const double t = i / 400.0;
        const double x = a.x + (b.x - a.x) * t;
        const double y = a.y + (b.y - a.y) * t;
        const double dx = std::max({left - x, 0.0, x - right});
        const double dy = std::max({top - y, 0.0, y - bottom});
        best = std::min(best, std::hypot(dx, dy));
    }
    return best;
}

/// The closed track as a polyline: every segment, the closing one included.
auto track_clearance(const std::vector<Point>& track, Point c, Size size) -> double
{
    double best = 1e300;
    for (std::size_t i = 0; i < track.size(); ++i)
    {
        best = std::min(best, segment_box_distance(track[i], track[(i + 1) % track.size()], c, size));
    }
    return best;
}

/// A loop through `corners` with a point every `step` px along each edge, starting at the first corner.
auto loop(const std::vector<Point>& corners, double step) -> std::vector<Point>
{
    std::vector<Point> points;
    for (std::size_t i = 0; i < corners.size(); ++i)
    {
        const auto a = corners[i];
        const auto b = corners[(i + 1) % corners.size()];
        const int n = std::max(1, static_cast<int>(std::hypot(b.x - a.x, b.y - a.y) / step));
        for (int k = 0; k < n; ++k)
        {
            points.push_back({a.x + (b.x - a.x) * k / n, a.y + (b.y - a.y) * k / n});
        }
    }
    return points;
}

auto boxes_apart(Point a, Point b, Size size, double gap) -> bool
{
    return std::abs(a.x - b.x) >= size.width + gap || std::abs(a.y - b.y) >= size.height + gap;
}

auto intervals(const std::vector<double>& distance, const std::vector<double>& value) -> std::vector<Interval>
{
    return brake_intervals(distance, value);
}
} // namespace

TEST_SUITE("geometry")
{
    // Item 8: a sector label hangs off the middle of the sector by length, not by point count.
    TEST_CASE("arc midpoint is half the path length, with the direction of travel there")
    {
        const std::vector<Point> path{{0, 0}, {10, 0}, {100, 0}};
        const auto middle = arc_midpoint(path);
        REQUIRE(middle);
        CHECK(middle->at.x == doctest::Approx(50.0));
        CHECK(middle->at.y == doctest::Approx(0.0));
        CHECK(middle->tangent.x == doctest::Approx(1.0));
        CHECK(middle->tangent.y == doctest::Approx(0.0));
        CHECK_FALSE(arc_midpoint(std::vector<Point>{{5, 5}}));
        CHECK_FALSE(arc_midpoint(std::vector<Point>{{5, 5}, {5, 5}})); // no length
    }

    TEST_CASE("sector labels keep clear of the whole track and of each other")
    {
        SUBCASE("a square circuit: each label outside the track, near its sector's middle")
        {
            const auto track = loop({{50, 50}, {150, 50}, {150, 150}, {50, 150}}, 5.0);
            const std::vector<std::size_t> begins{0, 40, 60}; // 20 points an edge: S1 top and right, S2 bottom, S3 left
            const auto labels = place_sector_labels(track, begins, chips, {200, 200}, clearance);
            REQUIRE(labels.size() == 3);
            for (const auto& label : labels)
            {
                CHECK(track_clearance(track, label, chip) >= clearance - 1e-6);
                CHECK(label.x - chip.width / 2 >= 0.0);
                CHECK(label.x + chip.width / 2 <= 200.0);
                CHECK(label.y - chip.height / 2 >= 0.0);
                CHECK(label.y + chip.height / 2 <= 200.0);
                const bool outside = label.x < 50 || label.x > 150 || label.y < 50 || label.y > 150;
                CHECK(outside);
            }
            CHECK(boxes_apart(labels[0], labels[1], chip, clearance));
            CHECK(boxes_apart(labels[0], labels[2], chip, clearance));
            CHECK(boxes_apart(labels[1], labels[2], chip, clearance));
            // S2 runs along the bottom edge from (150, 150) to (50, 150): its label hangs below the middle.
            CHECK(labels[1].x == doctest::Approx(100.0).epsilon(0.15));
            CHECK(labels[1].y > 150.0);
        }
        SUBCASE("a hairpin: no label in the narrow gap between two strands")
        {
            // Out along y = 100, a tight turn, back along y = 112: 12 px apart, too narrow for a 16 px chip.
            const auto track = loop({{20, 100}, {180, 100}, {180, 112}, {20, 112}}, 4.0);
            const std::vector<std::size_t> begins{0, 20, 50};
            const auto labels = place_sector_labels(track, begins, chips, {200, 200}, clearance);
            REQUIRE(labels.size() == 3);
            for (const auto& label : labels)
            {
                CHECK(track_clearance(track, label, chip) >= clearance - 1e-6);
                const bool in_gap = label.y > 100 && label.y < 112 && label.x > 20 && label.x < 180;
                CHECK_FALSE(in_gap);
            }
        }
        SUBCASE("no sectors to label")
        {
            const auto track = loop({{50, 50}, {150, 50}, {150, 150}}, 10.0);
            CHECK(place_sector_labels(track, {}, {}, {200, 200}, clearance).empty());
        }
    }

    // Item 9: a gap band's label shows only while the pointer is over that band.
    TEST_CASE("interval at a distance")
    {
        const std::vector<Interval> gaps{{100, 200}, {500, 650}};
        CHECK(interval_at(gaps, 150.0) == std::optional<std::size_t>{0});
        CHECK(interval_at(gaps, 100.0) == std::optional<std::size_t>{0}); // edges count
        CHECK(interval_at(gaps, 650.0) == std::optional<std::size_t>{1});
        CHECK_FALSE(interval_at(gaps, 300.0));
        CHECK_FALSE(interval_at(gaps, -1.0)); // no pointer
        CHECK_FALSE(interval_at({}, 150.0));
    }

    // Item 6: two cars this close share one dot, split between their colours.
    TEST_CASE("driver dots merge within 8 px")
    {
        CHECK(dots_merge({10, 10}, {10, 10}, 8.0));
        CHECK(dots_merge({10, 10}, {16, 15}, 8.0)); // 7.8 px
        CHECK_FALSE(dots_merge({10, 10}, {18.5, 10}, 8.0));
    }

    // UI-SPEC §6.1: a bar for every stretch where brake >= 0.5, holding each sample until the next (Lookup::Step).
    TEST_CASE("brake intervals hold each sample until the next one")
    {
        SUBCASE("empty series")
        {
            CHECK(intervals({}, {}).empty());
        }
        SUBCASE("all off")
        {
            CHECK(intervals({0, 10, 20, 30}, {0, 0, 0.4, 0}).empty());
        }
        SUBCASE("starts on")
        {
            CHECK(intervals({0, 10, 20, 30}, {1, 1, 0, 0}) == std::vector<Interval>{{0, 20}});
        }
        SUBCASE("ends on: the last bar stops at the last sample")
        {
            CHECK(intervals({0, 10, 20, 30}, {0, 0, 1, 1}) == std::vector<Interval>{{20, 30}});
        }
        SUBCASE("a one-sample blip stays visible as a short bar")
        {
            CHECK(intervals({0, 10, 20, 30}, {0, 1, 0, 0}) == std::vector<Interval>{{10, 20}});
        }
        SUBCASE("a blip on the last sample is a zero-width bar at that distance")
        {
            CHECK(intervals({0, 10, 20}, {0, 0, 1}) == std::vector<Interval>{{20, 20}});
        }
        SUBCASE("separate zones stay separate, and 0.5 counts as on")
        {
            CHECK(intervals({0, 10, 20, 30, 40}, {0.5, 0, 1, 0, 0}) == std::vector<Interval>{{0, 10}, {20, 30}});
        }
        SUBCASE("mismatched lengths use the common prefix")
        {
            CHECK(intervals({0, 10, 20}, {1, 0}) == std::vector<Interval>{{0, 10}});
        }
    }
}
