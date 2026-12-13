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
    return TelemetrySample{std::nullopt, distance, speed, throttle, brake, std::nullopt, std::nullopt};
}

auto timed(std::optional<double> time, std::optional<double> distance) -> TelemetrySample
{
    return TelemetrySample{time, distance, 300.0, 50.0, false, std::nullopt, std::nullopt};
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

    TEST_CASE("position channels form distance series like any other channel")
    {
        auto first = sample(0.0, 100.0);
        first.x = -10.0;
        first.y = 5.0;
        auto second = sample(10.0, 100.0);
        second.x = -12.0; // y missing
        auto third = sample(20.0, 100.0);
        third.x = -14.0;
        third.y = 7.0;
        const auto trace = trace_of({first, second, third});

        const auto x = distance_series(trace, Channel::PositionX);
        CHECK(x.distance_m == std::vector<double>{0.0, 10.0, 20.0});
        CHECK(x.value == std::vector<double>{-10.0, -12.0, -14.0});
        const auto y = distance_series(trace, Channel::PositionY);
        CHECK(y.distance_m == std::vector<double>{0.0, 20.0});
        CHECK(y.dropped == 1);
        CHECK(value_at(y, 10.0, Lookup::Linear) == std::optional{6.0});
    }

    TEST_CASE("sector_boundaries interpolates the distance where the trace time reaches S1 and S1+S2")
    {
        // 10 m/s from distance 100 m at time 0: S1 = 12 s -> 220 m, S1+S2 = 12 + 15 = 27 s -> 370 m.
        const auto trace = trace_of({timed(0.0, 100.0), timed(10.0, 200.0), timed(20.0, 300.0), timed(30.0, 400.0)});
        const auto boundaries = sector_boundaries(trace, 12.0, 15.0);
        REQUIRE(boundaries.has_value());
        CHECK((*boundaries)[0] == doctest::Approx(220.0));
        CHECK((*boundaries)[1] == doctest::Approx(370.0));

        // Elapsed time counts from the first timed sample; an exact sample hit needs no interpolation.
        const auto offset = trace_of({timed(5.0, 0.0), timed(15.0, 100.0), timed(25.0, 200.0)});
        const auto exact = sector_boundaries(offset, 10.0, 10.0);
        REQUIRE(exact.has_value());
        CHECK((*exact)[0] == doctest::Approx(100.0));
        CHECK((*exact)[1] == doctest::Approx(200.0));
    }

    TEST_CASE("sector_boundaries skips unusable samples and is nullopt without inputs or coverage")
    {
        const auto trace = trace_of({timed(0.0, 0.0), timed(std::nullopt, 50.0), timed(5.0, std::nullopt),
                                     timed(10.0, 100.0), timed(20.0, 200.0)});
        const auto boundaries = sector_boundaries(trace, 5.0, 10.0);
        REQUIRE(boundaries.has_value());
        CHECK((*boundaries)[0] == doctest::Approx(50.0));
        CHECK((*boundaries)[1] == doctest::Approx(150.0));

        CHECK_FALSE(sector_boundaries(trace, std::nullopt, 10.0).has_value());
        CHECK_FALSE(sector_boundaries(trace, 5.0, std::nullopt).has_value());
        CHECK_FALSE(sector_boundaries(trace, 15.0, 10.0).has_value()); // S1+S2 beyond the trace
        CHECK_FALSE(sector_boundaries(trace, 0.0, 10.0).has_value());  // a sector time must be positive
        CHECK_FALSE(sector_boundaries(TelemetryTrace{}, 5.0, 10.0).has_value());
    }

    TEST_CASE("sample_gaps reports spans from the minimum gap inclusive")
    {
        const auto series = series_of({0.0, 49.0, 99.0, 150.0, 160.0}, {1.0, 1.0, 1.0, 1.0, 1.0});
        const auto gaps = sample_gaps(series);
        REQUIRE(gaps.size() == 2);
        CHECK(gaps[0].start_m == 49.0);
        CHECK(gaps[0].end_m == 99.0);
        CHECK(gaps[1].start_m == 99.0);
        CHECK(gaps[1].end_m == 150.0);

        CHECK(sample_gaps(series, 51.0).size() == 1);
        CHECK(sample_gaps(series_of({0.0}, {1.0})).empty());
        CHECK(sample_gaps(DistanceSeries{}).empty());
    }
}
} // namespace f1_pulse::telemetry::test
