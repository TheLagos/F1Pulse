#include "telemetry/Telemetry.hpp"

#include "doctest.h"

#include <limits>
#include <optional>
#include <vector>

namespace f1_pulse::telemetry::test
{
namespace
{
auto positioned(std::optional<double> distance, std::optional<double> x, std::optional<double> y) -> TelemetrySample
{
    return TelemetrySample{std::nullopt, distance, 300.0, 50.0, false, x, y};
}

auto trace_of(std::vector<TelemetrySample> samples) -> TelemetryTrace
{
    TelemetryTrace trace;
    trace.samples = std::move(samples);
    return trace;
}

/// A straight line along x: distance d sits at (d, 2d).
auto line(int count, double step) -> TelemetryTrace
{
    std::vector<TelemetrySample> samples;
    for (int i = 0; i < count; ++i)
    {
        const double d = i * step;
        samples.push_back(positioned(d, d, 2 * d));
    }
    return trace_of(std::move(samples));
}
} // namespace

TEST_SUITE("track")
{
    TEST_CASE("track_outline keeps every usable sample up to the limit and computes bounds")
    {
        const auto trace = trace_of({
            positioned(0.0, -5.0, 10.0),
            positioned(10.0, std::nullopt, 11.0), // no x
            positioned(20.0, 3.0, std::nullopt),  // no y
            positioned(std::nullopt, 1.0, 1.0),   // no distance
            positioned(30.0, 7.0, -2.0),
            positioned(25.0, 9.0, 9.0), // distance goes back
            positioned(40.0, 1.0, 4.0),
        });
        const auto outline = track_outline(trace);
        REQUIRE(outline.points.size() == 3);
        CHECK(outline.points[0].distance_m == 0.0);
        CHECK(outline.points[1].distance_m == 30.0);
        CHECK(outline.points[2].distance_m == 40.0);
        REQUIRE(outline.bounds.has_value());
        CHECK(outline.bounds->min_x == -5.0);
        CHECK(outline.bounds->max_x == 7.0);
        CHECK(outline.bounds->min_y == -2.0);
        CHECK(outline.bounds->max_y == 10.0);
    }

    TEST_CASE("decimation keeps the first and last points and respects the limit")
    {
        const auto outline = track_outline(line(1001, 5.0));
        REQUIRE(outline.points.size() == 400);
        CHECK(outline.points.front().distance_m == 0.0);
        CHECK(outline.points.back().distance_m == 5000.0);
        for (std::size_t i = 1; i < outline.points.size(); ++i)
        {
            CHECK(outline.points[i].distance_m > outline.points[i - 1].distance_m);
        }

        const auto small = track_outline(line(1001, 5.0), 2);
        REQUIRE(small.points.size() == 2);
        CHECK(small.points.front().distance_m == 0.0);
        CHECK(small.points.back().distance_m == 5000.0);
        CHECK(track_outline(line(10, 5.0), 400).points.size() == 10);
    }

    TEST_CASE("an empty trace or one without positions has no outline")
    {
        const auto empty = track_outline(TelemetryTrace{});
        CHECK(empty.points.empty());
        CHECK_FALSE(empty.bounds.has_value());
        CHECK_FALSE(point_at(empty, 0.0).has_value());

        const auto unpositioned = track_outline(trace_of({positioned(0.0, std::nullopt, std::nullopt)}));
        CHECK(unpositioned.points.empty());
        CHECK_FALSE(unpositioned.bounds.has_value());
    }

    TEST_CASE("point_at interpolates inside the outline and is nullopt outside it")
    {
        const auto outline = track_outline(
            trace_of({positioned(100.0, 0.0, 0.0), positioned(200.0, 10.0, -20.0), positioned(300.0, 10.0, 0.0)}));

        const auto start = point_at(outline, 100.0);
        REQUIRE(start.has_value());
        CHECK(start->x == 0.0);
        CHECK(start->y == 0.0);

        const auto middle = point_at(outline, 150.0);
        REQUIRE(middle.has_value());
        CHECK(middle->x == doctest::Approx(5.0));
        CHECK(middle->y == doctest::Approx(-10.0));
        CHECK(middle->distance_m == 150.0);

        const auto end = point_at(outline, 300.0);
        REQUIRE(end.has_value());
        CHECK(end->x == 10.0);
        CHECK(end->y == 0.0);

        CHECK_FALSE(point_at(outline, 99.9).has_value());
        CHECK_FALSE(point_at(outline, 300.1).has_value());
        CHECK_FALSE(point_at(outline, std::numeric_limits<double>::quiet_NaN()).has_value());
    }
}
} // namespace f1_pulse::telemetry::test
