#include "telemetry/Telemetry.hpp"

#include "doctest.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>

namespace f1_pulse::telemetry::test
{
namespace
{
auto local_race_root() -> std::filesystem::path
{
#ifdef _WIN32
    wchar_t* value = nullptr;
    std::size_t length = 0;
    const auto error = _wdupenv_s(&value, &length, L"F1_TELEMETRY_RACE_ROOT");
    const std::unique_ptr<wchar_t, decltype(&std::free)> owned(value, std::free);
    REQUIRE(error == 0);
    REQUIRE(owned.get());
    REQUIRE(length > 1);
    return owned.get();
#else
    const auto* value = std::getenv("F1_TELEMETRY_RACE_ROOT");
    REQUIRE(value);
    REQUIRE(*value != '\0');
    return value;
#endif
}

auto summarize(const Session& session, std::string_view driver) -> LapMetrics
{
    const auto timed = load_lap(session, driver, 3);
    REQUIRE(timed.has_value());
    REQUIRE(timed->consistent_join);
    CHECK(timed->session_table == std::filesystem::path("session_laptimes.json"));
    CHECK(timed->driver_table == std::filesystem::path(driver) / "laptimes.json");
    const auto trace = load_trace(session, driver, 3);
    REQUIRE(trace.has_value());
    CHECK(trace->file == std::filesystem::path(driver) / "3_tel.json");
    const auto summary = analyze_lap(&*timed, &*trace);
    REQUIRE(summary.has_value());
    REQUIRE(summary->clean_timing);
    return *summary;
}

void check_near(std::optional<double> actual, double expected, double tolerance)
{
    CAPTURE(expected);
    CAPTURE(tolerance);
    REQUIRE(actual.has_value());
    CHECK(std::abs(*actual - expected) <= tolerance);
}
} // namespace

TEST_SUITE("local_smoke")
{
    TEST_CASE("HAM minus VER lap 3 matches the recorded C0 reference" * doctest::skip())
    {
        const auto session = load_session(local_race_root());
        REQUIRE(session.has_value());
        CHECK(session->drivers().size() == 20);
        CHECK(session->source().expected_laps == std::optional{52});
        const auto ham = summarize(*session, "HAM");
        const auto ver = summarize(*session, "VER");
        const auto compared = compare_laps(ham, ver);

        CHECK(ham.diagnostics.empty());
        CHECK(ver.diagnostics.empty());
        CHECK(ham.coverage.sample_count == 704);
        CHECK(ver.coverage.sample_count == 705);
        CHECK(ham.coverage.excluded_intervals == std::optional<std::size_t>{0});
        CHECK(ver.coverage.excluded_intervals == std::optional<std::size_t>{0});
        check_near(ham.coverage.fraction, 1, 1e-9);
        check_near(ver.coverage.fraction, 1, 1e-9);
        check_near(ham.coverage.max_dt_seconds, 0.400, 1e-6);
        check_near(ver.coverage.max_dt_seconds, 0.477, 1e-6);

        check_near(ham.timing.lap_seconds, 91.716, 1e-6);
        check_near(ver.timing.lap_seconds, 92.200, 1e-6);
        check_near(compared.recorded_lap_delta_seconds, -0.484, 1e-6);
        constexpr std::array ham_sectors{29.287, 37.133, 25.296};
        constexpr std::array ver_sectors{29.672, 37.216, 25.312};
        constexpr std::array sector_deltas{-0.385, -0.083, -0.016};
        for (std::size_t i = 0; i < sector_deltas.size(); ++i)
        {
            CAPTURE(i);
            check_near(ham.timing.sector_seconds[i], ham_sectors[i], 1e-6);
            check_near(ver.timing.sector_seconds[i], ver_sectors[i], 1e-6);
            check_near(compared.recorded_sector_delta_seconds[i], sector_deltas[i], 1e-6);
        }
        CHECK(ham.peak_speed_kmh == std::optional{310.0});
        CHECK(ver.peak_speed_kmh == std::optional{298.0});
        CHECK(compared.peak_speed_delta_kmh == std::optional{12.0});
        check_near(ham.weighted_throttle_percent, 71.617, 0.002);
        check_near(ver.weighted_throttle_percent, 70.727, 0.002);
        check_near(compared.weighted_throttle_delta_points, 0.890, 0.002);
        check_near(ham.brake_active_fraction, 0.15742, 0.00002);
        check_near(ver.brake_active_fraction, 0.15572, 0.00002);
        check_near(compared.brake_active_fraction_delta, 0.00170, 0.00002);
    }
}
} // namespace f1_pulse::telemetry::test
