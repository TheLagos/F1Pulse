#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "gui/ChartGeometry.hpp"

#include <vector>

namespace
{
using f1_pulse::gui::brake_intervals;
using f1_pulse::gui::Interval;

auto intervals(const std::vector<double>& distance, const std::vector<double>& value) -> std::vector<Interval>
{
    return brake_intervals(distance, value);
}
} // namespace

TEST_SUITE("geometry")
{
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
