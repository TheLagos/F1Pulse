#include "telemetry/Telemetry.hpp"

#include "doctest.h"

#include <cmath>
#include <limits>
#include <optional>
#include <vector>

namespace f1_pulse::telemetry::test
{
namespace
{
auto sample(std::optional<double> distance, std::optional<double> speed, std::optional<double> throttle = 50.0,
            std::optional<bool> brake = false) -> TelemetrySample
{
    return TelemetrySample{std::nullopt, distance, speed, throttle, brake};
}

auto trace_of(std::vector<TelemetrySample> samples) -> TelemetryTrace
{
    TelemetryTrace trace;
    trace.samples = std::move(samples);
    return trace;
}

auto series_of(std::vector<double> distance, std::vector<double> value) -> DistanceSeries
{
    return DistanceSeries{std::move(distance), std::move(value), 0};
}
} // namespace

TEST_SUITE("series")
{
    TEST_CASE("distance_series keeps strictly increasing distance and counts every dropped sample")
    {
        const auto trace = trace_of({
            sample(0.0, 100.0),
            sample(10.0, 110.0),
            sample(10.0, 999.0), // repeated distance
            sample(5.0, 999.0),  // decreasing distance
            sample(std::nullopt, 999.0),
            sample(20.0, std::nullopt), // missing value
            sample(30.0, 130.0),
        });

        const auto series = distance_series(trace, Channel::Speed);
        CHECK(series.distance_m == std::vector<double>{0.0, 10.0, 30.0});
        CHECK(series.value == std::vector<double>{100.0, 110.0, 130.0});
        CHECK(series.dropped == 4);
    }

    TEST_CASE("distance_series compares with the last kept sample, not the previous raw one")
    {
        const auto series = distance_series(
            trace_of({sample(0.0, 1.0), sample(50.0, 2.0), sample(20.0, 3.0), sample(40.0, 4.0), sample(60.0, 5.0)}),
            Channel::Speed);
        CHECK(series.distance_m == std::vector<double>{0.0, 50.0, 60.0});
        CHECK(series.dropped == 2);
    }

    TEST_CASE("distance_series drops negative and non-finite distances")
    {
        const auto nan = std::numeric_limits<double>::quiet_NaN();
        const auto inf = std::numeric_limits<double>::infinity();
        const auto series = distance_series(
            trace_of({sample(-1.0, 1.0), sample(nan, 1.0), sample(0.0, 2.0), sample(inf, 3.0), sample(5.0, 4.0)}),
            Channel::Speed);
        CHECK(series.distance_m == std::vector<double>{0.0, 5.0});
        CHECK(series.dropped == 3);
    }

    TEST_CASE("distance_series selects the throttle and brake channels; brake maps to 0 and 1")
    {
        const auto trace = trace_of({
            sample(0.0, 100.0, 80.0, false),
            sample(10.0, 100.0, std::nullopt, true),
            sample(20.0, 100.0, 0.0, std::nullopt),
            sample(30.0, 100.0, 100.0, true),
        });

        const auto throttle = distance_series(trace, Channel::Throttle);
        CHECK(throttle.distance_m == std::vector<double>{0.0, 20.0, 30.0});
        CHECK(throttle.value == std::vector<double>{80.0, 0.0, 100.0});
        CHECK(throttle.dropped == 1);

        const auto brake = distance_series(trace, Channel::Brake);
        CHECK(brake.distance_m == std::vector<double>{0.0, 10.0, 30.0});
        CHECK(brake.value == std::vector<double>{0.0, 1.0, 1.0});
        CHECK(brake.dropped == 1);
    }

    TEST_CASE("distance_series of an empty trace is empty")
    {
        const auto series = distance_series(TelemetryTrace{}, Channel::Speed);
        CHECK(series.distance_m.empty());
        CHECK(series.value.empty());
        CHECK(series.dropped == 0);
    }

    TEST_CASE("linear lookup interpolates between samples and hits samples exactly")
    {
        const auto series = series_of({0.0, 100.0, 300.0}, {100.0, 200.0, 100.0});
        CHECK(value_at(series, 0.0, Lookup::Linear) == std::optional{100.0});
        CHECK(value_at(series, 50.0, Lookup::Linear) == std::optional{150.0});
        CHECK(value_at(series, 100.0, Lookup::Linear) == std::optional{200.0});
        CHECK(value_at(series, 200.0, Lookup::Linear) == std::optional{150.0});
        CHECK(value_at(series, 300.0, Lookup::Linear) == std::optional{100.0});
    }

    TEST_CASE("step lookup returns the last sample at or before the distance")
    {
        const auto series = series_of({0.0, 10.0, 20.0}, {0.0, 1.0, 0.0});
        CHECK(value_at(series, 0.0, Lookup::Step) == std::optional{0.0});
        CHECK(value_at(series, 9.999, Lookup::Step) == std::optional{0.0});
        CHECK(value_at(series, 10.0, Lookup::Step) == std::optional{1.0});
        CHECK(value_at(series, 15.0, Lookup::Step) == std::optional{1.0});
        CHECK(value_at(series, 20.0, Lookup::Step) == std::optional{0.0});
    }

    TEST_CASE("lookup is nullopt outside the range, on an empty series and for a non-finite distance")
    {
        const auto series = series_of({10.0, 20.0}, {1.0, 2.0});
        for (const auto mode : {Lookup::Linear, Lookup::Step})
        {
            CHECK_FALSE(value_at(series, 9.999, mode).has_value());
            CHECK_FALSE(value_at(series, 20.001, mode).has_value());
            CHECK_FALSE(value_at(series, std::numeric_limits<double>::quiet_NaN(), mode).has_value());
            CHECK_FALSE(value_at(DistanceSeries{}, 0.0, mode).has_value());
        }
    }

    TEST_CASE("a single-sample series answers only at its own distance")
    {
        const auto series = series_of({42.0}, {7.0});
        CHECK(value_at(series, 42.0, Lookup::Linear) == std::optional{7.0});
        CHECK(value_at(series, 42.0, Lookup::Step) == std::optional{7.0});
        CHECK_FALSE(value_at(series, 43.0, Lookup::Step).has_value());
    }
}
} // namespace f1_pulse::telemetry::test
