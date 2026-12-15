#include "telemetry/Telemetry.hpp"

#include "doctest.h"

#include <algorithm>
#include <limits>

namespace f1_pulse::telemetry::test
{
namespace
{
auto lap() -> Lap
{
    return {{"Race", "2024-07-07T13:04:57.029000", 52},
            {"HAM", 3},
            {90, {29, 36, 25}, FlagState::Absent, FlagState::Absent, FlagState::Absent, {}},
            true,
            "session_laptimes.json",
            "HAM/laptimes.json",
            {}};
}

auto trace(std::initializer_list<TelemetrySample> samples) -> TelemetryTrace
{
    const auto timed = lap();
    return {timed.source, timed.key, "HAM/3_tel.json", samples, {}};
}

auto sample(double time, double throttle, bool brake, double speed = 250, double distance = 0) -> TelemetrySample
{
    return {time, distance, speed, throttle, brake, {}, {}};
}

auto summarize(const TelemetryTrace& value) -> LapMetrics
{
    const auto result = analyze_lap(nullptr, &value);
    REQUIRE(result.has_value());
    return *result;
}

void check_value(std::optional<double> actual, double expected)
{
    REQUIRE(actual.has_value());
    CHECK(*actual == doctest::Approx(expected).epsilon(1e-9));
}

auto has_diagnostic(const LapMetrics& value, DiagnosticCode code) -> bool
{
    return std::ranges::any_of(value.diagnostics,
                               [&](const Diagnostic& item) { return item.code == code && item.lap == value.key; });
}
} // namespace

TEST_SUITE("metrics")
{
    TEST_CASE("nonuniform samples weight each left endpoint and give the last point zero duration")
    {
        const auto summary = summarize(
            trace({sample(0, 100, false, 250, 0), sample(0.1, 0, true, 240, 1), sample(0.3, 100, false, 270, 2)}));
        check_value(summary.weighted_throttle_percent, 100.0 / 3);
        check_value(summary.brake_active_fraction, 2.0 / 3);
        check_value(summary.peak_speed_kmh, 270);
        check_value(summary.coverage.fraction, 1);
        CHECK(summary.coverage.sample_count == 3);
        CHECK(summary.trace_file == std::filesystem::path("HAM/3_tel.json"));
    }

    TEST_CASE("a half-second interval is included and a gap over a second only reduces coverage")
    {
        const auto summary = summarize(
            trace({sample(0, 100, false), sample(0.5, 0, true), sample(1.75, 20, true), sample(2.0, 100, false)}));
        CHECK(summary.coverage.excluded_intervals == std::optional<std::size_t>{1});
        check_value(summary.coverage.max_dt_seconds, 1.25);
        check_value(summary.coverage.included_seconds, 0.75);
        check_value(summary.coverage.observed_seconds, 2.0);
        check_value(summary.coverage.fraction, 0.375);
        check_value(summary.weighted_throttle_percent, 55.0 / 0.75);
        check_value(summary.brake_active_fraction, 1.0 / 3);
        CHECK(has_diagnostic(summary, DiagnosticCode::SamplingGap));
    }

    TEST_CASE("a fully gapped trace has zero coverage and unavailable weighted metrics")
    {
        const auto summary = summarize(trace({sample(0, 0, false), sample(1.25, 100, true), sample(2.0, 70, false)}));
        CHECK(summary.coverage.excluded_intervals == std::optional<std::size_t>{2});
        check_value(summary.coverage.fraction, 0);
        check_value(summary.coverage.included_seconds, 0);
        check_value(summary.coverage.observed_seconds, 2);
        check_value(summary.peak_speed_kmh, 250);
        CHECK_FALSE(summary.weighted_throttle_percent.has_value());
        CHECK_FALSE(summary.brake_active_fraction.has_value());
        CHECK(has_diagnostic(summary, DiagnosticCode::SamplingGap));
        CHECK(has_diagnostic(summary, DiagnosticCode::InsufficientCoverage));
    }

    TEST_CASE("decimal timestamps at the half-second threshold keep both weighted metrics")
    {
        const auto at_threshold = summarize(trace({sample(0.564, 70, true), sample(1.064, 20, false)}));
        CHECK(at_threshold.coverage.excluded_intervals == std::optional<std::size_t>{0});
        check_value(at_threshold.coverage.fraction, 1);
        check_value(at_threshold.weighted_throttle_percent, 70);
        check_value(at_threshold.brake_active_fraction, 1);
        CHECK_FALSE(has_diagnostic(at_threshold, DiagnosticCode::SamplingGap));

        const auto over_threshold = summarize(trace({sample(0.564, 70, true), sample(1.064001, 20, false)}));
        CHECK(over_threshold.coverage.excluded_intervals == std::optional<std::size_t>{1});
        check_value(over_threshold.coverage.fraction, 0);
        CHECK_FALSE(over_threshold.weighted_throttle_percent.has_value());
        CHECK_FALSE(over_threshold.brake_active_fraction.has_value());
        CHECK(has_diagnostic(over_threshold, DiagnosticCode::SamplingGap));
    }

    TEST_CASE("a single valid sample still yields peak speed")
    {
        const auto summary = summarize(trace({sample(0, 100, true, 301)}));
        check_value(summary.peak_speed_kmh, 301);
        check_value(summary.coverage.included_seconds, 0);
        CHECK_FALSE(summary.coverage.max_dt_seconds.has_value());
        CHECK_FALSE(summary.coverage.fraction.has_value());
        CHECK_FALSE(summary.weighted_throttle_percent.has_value());
        CHECK_FALSE(summary.brake_active_fraction.has_value());
        CHECK(has_diagnostic(summary, DiagnosticCode::InsufficientSamples));
        const auto empty = trace({});
        const auto result = analyze_lap(nullptr, &empty);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ErrorCode::InvalidSchema);
    }

    TEST_CASE("invalid time withholds interval-derived values and leaves sampled speed")
    {
        auto value = trace({sample(0, 100, true), sample(0.25, 0, false)});
        SUBCASE("duplicate timestamp")
        {
            value.samples[1].time_seconds = 0;
        }
        SUBCASE("backward timestamp")
        {
            value.samples[1].time_seconds = -0.25;
        }
        SUBCASE("malformed timestamp")
        {
            value.samples[1].time_seconds.reset();
        }
        SUBCASE("non-finite timestamp")
        {
            value.samples[1].time_seconds = std::numeric_limits<double>::infinity();
        }
        SUBCASE("timestamps with an overflowing interval")
        {
            value.samples[0].time_seconds = -std::numeric_limits<double>::max();
            value.samples[1].time_seconds = std::numeric_limits<double>::max();
        }
        const auto summary = summarize(value);
        check_value(summary.peak_speed_kmh, 250);
        CHECK_FALSE(summary.coverage.fraction.has_value());
        CHECK_FALSE(summary.coverage.observed_seconds.has_value());
        CHECK_FALSE(summary.weighted_throttle_percent.has_value());
        CHECK_FALSE(summary.brake_active_fraction.has_value());
        CHECK(has_diagnostic(summary, DiagnosticCode::InvalidTime));
    }

    TEST_CASE("distance anomalies leave time-indexed metrics available")
    {
        auto value = trace({sample(0, 90, true, 280, -1), sample(0.25, 70, false, 290, -1),
                            sample(0.5, 30, false, 270, -2), sample(0.75, 100, false, 260, 0)});
        value.samples[3].distance_metres.reset();
        const auto summary = summarize(value);
        CHECK(has_diagnostic(summary, DiagnosticCode::NegativeDistance));
        CHECK(has_diagnostic(summary, DiagnosticCode::RepeatedDistance));
        CHECK(has_diagnostic(summary, DiagnosticCode::DecreasingDistance));
        CHECK(has_diagnostic(summary, DiagnosticCode::InvalidDistance));
        check_value(summary.peak_speed_kmh, 290);
        check_value(summary.weighted_throttle_percent, 190.0 / 3);
        check_value(summary.brake_active_fraction, 1.0 / 3);
    }

    TEST_CASE("invalid speed, throttle, and brake each suppress only their own metric")
    {
        auto value = trace({sample(0, 70, true), sample(0.25, 60, false), sample(0.5, 100, false)});
        std::optional<double> peak = 250;
        std::optional<double> throttle = 65;
        std::optional<double> brake = 0.5;
        auto expected_diagnostic = DiagnosticCode::InvalidSpeed;
        SUBCASE("negative speed")
        {
            value.samples[0].speed_kmh = -1;
            peak.reset();
        }
        SUBCASE("throttle 104 in the last sample")
        {
            value.samples[2].throttle_percent = 104;
            throttle.reset();
            expected_diagnostic = DiagnosticCode::InvalidThrottle;
        }
        SUBCASE("invalid brake cell")
        {
            value.samples[0].brake_active.reset();
            brake.reset();
            expected_diagnostic = DiagnosticCode::InvalidBrake;
        }
        const auto summary = summarize(value);
        CHECK(summary.peak_speed_kmh == peak);
        CHECK(summary.weighted_throttle_percent == throttle);
        CHECK(summary.brake_active_fraction == brake);
        check_value(summary.coverage.fraction, 1);
        CHECK(has_diagnostic(summary, expected_diagnostic));
    }

    TEST_CASE("recorded timing survives missing telemetry and warns about first-lap span disagreement")
    {
        auto timed = lap();
        timed.key.lap_number = 1;
        timed.timing.lap_seconds = 0.768;
        timed.timing.sector_seconds[0].reset();
        auto measured = trace({sample(0, 80, false), sample(0.5, 70, true), sample(1, 80, false)});
        measured.key = timed.key;
        const auto combined = analyze_lap(&timed, &measured);
        REQUIRE(combined.has_value());
        check_value(combined->trace_minus_lap_seconds, 0.232);
        CHECK(has_diagnostic(*combined, DiagnosticCode::TraceDurationMismatch));
        CHECK(has_diagnostic(*combined, DiagnosticCode::MissingSector));
        CHECK(has_diagnostic(*combined, DiagnosticCode::FirstLapAnomaly));
        check_value(combined->weighted_throttle_percent, 75);

        timed.timing.lap_seconds = 0.9995;
        timed.timing.sector_seconds[0] = 0.25;
        const auto within_tolerance = analyze_lap(&timed, &measured);
        REQUIRE(within_tolerance.has_value());
        CHECK_FALSE(has_diagnostic(*within_tolerance, DiagnosticCode::TraceDurationMismatch));

        const auto timing_only = analyze_lap(&timed, nullptr);
        REQUIRE(timing_only.has_value());
        CHECK(timing_only->timing.lap_seconds == timed.timing.lap_seconds);
        CHECK(timing_only->driver_table == timed.driver_table);
        CHECK_FALSE(timing_only->trace_file.has_value());
        CHECK_FALSE(timing_only->peak_speed_kmh.has_value());
    }

    TEST_CASE("a span exactly one millisecond from the recorded duration is within tolerance")
    {
        const auto timed = lap();
        for (const auto& [span, mismatch] :
             {std::pair{90.001, false}, {89.999, false}, {90.001001, true}, {89.998999, true}})
        {
            CAPTURE(span);
            const auto measured = trace({sample(0, 70, false), sample(span, 70, false)});
            const auto summary = analyze_lap(&timed, &measured);
            REQUIRE(summary.has_value());
            check_value(summary->trace_minus_lap_seconds, span - 90);
            CHECK(has_diagnostic(*summary, DiagnosticCode::TraceDurationMismatch) == mismatch);
        }
    }

    TEST_CASE("analysis reports which inputs are missing or mismatched")
    {
        const auto none = analyze_lap(nullptr, nullptr);
        REQUIRE_FALSE(none.has_value());
        CHECK(none.error().code == ErrorCode::NoLapData);
        const auto timed = lap();
        auto measured = trace({sample(0, 70, false)});
        SUBCASE("different lap")
        {
            measured.key.lap_number = 4;
        }
        SUBCASE("different Race root")
        {
            measured.source.root = "another/Race";
        }
        const auto mismatch = analyze_lap(&timed, &measured);
        REQUIRE_FALSE(mismatch.has_value());
        CHECK(mismatch.error().code == ErrorCode::MismatchedInputs);
    }

    TEST_CASE("F09 equal keys and paths cannot join conflicting source provenance")
    {
        const auto timed = lap();
        auto measured = trace({sample(0, 70, false)});
        SUBCASE("different source date text")
        {
            measured.source.date_text = "2024-07-07T13:05:00.000000";
        }
        SUBCASE("different recorded session lap count")
        {
            measured.source.expected_laps = 53;
        }
        const auto combined = analyze_lap(&timed, &measured);
        REQUIRE_FALSE(combined.has_value());
        CHECK(combined.error().code == ErrorCode::MismatchedInputs);
    }

    TEST_CASE("comparison emits all seven signed A-minus-B deltas with owned provenance")
    {
        const auto a_lap = lap();
        auto b_lap = a_lap;
        b_lap.key = {"VER", 3};
        b_lap.timing.lap_seconds = 92;
        b_lap.timing.sector_seconds = {30, 35, 27};
        auto a_trace = trace({sample(0, 80, true, 290), sample(0.25, 60, false, 310), sample(0.5, 0, false, 300)});
        auto b_trace = trace({sample(0, 60, false, 298), sample(0.25, 60, false, 290), sample(0.5, 100, false, 280)});
        b_trace.key = b_lap.key;
        b_trace.file = "VER/3_tel.json";
        const auto a = analyze_lap(&a_lap, &a_trace);
        auto b = analyze_lap(&b_lap, &b_trace);
        REQUIRE(a.has_value());
        REQUIRE(b.has_value());
        const auto compared = compare_laps(*a, *b);
        check_value(compared.recorded_lap_delta_seconds, -2);
        check_value(compared.recorded_sector_delta_seconds[0], -1);
        check_value(compared.recorded_sector_delta_seconds[1], 1);
        check_value(compared.recorded_sector_delta_seconds[2], -2);
        check_value(compared.peak_speed_delta_kmh, 12);
        check_value(compared.weighted_throttle_delta_points, 10);
        check_value(compared.brake_active_fraction_delta, 0.5);
        CHECK(compared.a.key == a_lap.key);
        CHECK(compared.b.key == b_lap.key);
        CHECK(compared.b.trace_file == b_trace.file);
        CHECK(compared.b.source.declared_revision == "d1543a71370d9b617b627319f8ad80b2f85dfd5e");
    }

    TEST_CASE("an ineligible recorded operand withholds all timing deltas")
    {
        const auto a_lap = lap();
        auto b_lap = a_lap;
        SUBCASE("missing sector")
        {
            b_lap.timing.sector_seconds[1].reset();
        }
        SUBCASE("zero recorded time")
        {
            b_lap.timing.lap_seconds = 0;
        }
        SUBCASE("deleted lap")
        {
            b_lap.timing.deleted = FlagState::Present;
        }
        SUBCASE("pit entry")
        {
            b_lap.timing.pit_in = FlagState::Present;
        }
        SUBCASE("unknown pit exit")
        {
            b_lap.timing.pit_out = FlagState::Unknown;
        }
        SUBCASE("conflicting join")
        {
            b_lap.consistent_join = false;
        }
        const auto measured = trace({sample(0, 70, true), sample(0.25, 0, false)});
        const auto a = analyze_lap(&a_lap, &measured);
        const auto b = analyze_lap(&b_lap, &measured);
        REQUIRE(a.has_value());
        REQUIRE(b.has_value());
        const auto compared = compare_laps(*a, *b);
        CHECK_FALSE(compared.recorded_lap_delta_seconds.has_value());
        for (const auto sector : compared.recorded_sector_delta_seconds)
        {
            CHECK_FALSE(sector.has_value());
        }
        check_value(compared.peak_speed_delta_kmh, 0);
        check_value(compared.weighted_throttle_delta_points, 0);
        check_value(compared.brake_active_fraction_delta, 0);
    }

    TEST_CASE("each absent telemetry operand withholds only its own delta")
    {
        const auto timed = lap();
        const auto measured = trace({sample(0, 70, true), sample(0.25, 0, false)});
        const auto a = analyze_lap(&timed, &measured);
        REQUIRE(a.has_value());
        auto b = *a;
        SUBCASE("missing peak on B")
        {
            b.peak_speed_kmh.reset();
        }
        SUBCASE("missing throttle on B")
        {
            b.weighted_throttle_percent.reset();
        }
        SUBCASE("missing brake on B")
        {
            b.brake_active_fraction.reset();
        }
        for (const auto& compared : {compare_laps(*a, b), compare_laps(b, *a)})
        {
            check_value(compared.recorded_lap_delta_seconds, 0);
            CHECK(compared.peak_speed_delta_kmh.has_value() == b.peak_speed_kmh.has_value());
            CHECK(compared.weighted_throttle_delta_points.has_value() == b.weighted_throttle_percent.has_value());
            CHECK(compared.brake_active_fraction_delta.has_value() == b.brake_active_fraction.has_value());
        }
    }
}
} // namespace f1_pulse::telemetry::test
