#include "Telemetry.hpp"

#include <algorithm>
#include <cmath>

namespace f1_pulse::telemetry
{
namespace
{
constexpr double gap_threshold_seconds = 0.5;
constexpr double span_tolerance_seconds = 0.001;
// Allow for binary rounding of the archive's millisecond timestamps.
constexpr double time_roundoff_seconds = 1e-12;
constexpr std::array sector_fields{"s1", "s2", "s3"};

auto exceeds_time_threshold(double seconds, double threshold) -> bool
{
    return seconds > threshold + time_roundoff_seconds;
}

auto finite(std::optional<double> value) -> bool
{
    return value && std::isfinite(*value);
}

auto positive(std::optional<double> value) -> bool
{
    return finite(value) && *value > 0;
}

void trace_diagnostic(LapMetrics& metrics, const TelemetryTrace& trace, DiagnosticCode code, std::string_view field)
{
    // The loader may have already reported an invalid channel.
    const auto found = std::ranges::any_of(
        metrics.diagnostics, [&](const Diagnostic& diagnostic)
        { return diagnostic.code == code && diagnostic.lap == trace.key && diagnostic.file == trace.file; });
    if (!found)
    {
        metrics.diagnostics.push_back({code, trace.key, trace.file, std::string(field)});
    }
}

struct ValidChannels
{
    bool time{true};
    bool throttle{true};
    bool brake{true};
};

auto analyze_channels(const TelemetryTrace& trace, LapMetrics& metrics) -> ValidChannels
{
    ValidChannels channels;
    bool valid_speed = true;
    double peak = 0;
    bool invalid_distance = false;
    bool negative_distance = false;
    bool decreasing_distance = false;
    bool repeated_distance = false;
    std::optional<double> previous_distance;

    for (const auto& sample : trace.samples)
    {
        channels.time &= finite(sample.time_seconds);
        channels.throttle &=
            finite(sample.throttle_percent) && *sample.throttle_percent >= 0 && *sample.throttle_percent <= 100;
        channels.brake &= sample.brake_active.has_value();
        if (finite(sample.speed_kmh) && *sample.speed_kmh >= 0)
        {
            peak = std::max(peak, *sample.speed_kmh);
        }
        else
        {
            valid_speed = false;
        }

        if (finite(sample.distance_metres))
        {
            negative_distance |= *sample.distance_metres < 0;
            if (previous_distance)
            {
                decreasing_distance |= *sample.distance_metres < *previous_distance;
                repeated_distance |= *sample.distance_metres == *previous_distance;
            }
            previous_distance = sample.distance_metres;
        }
        else
        {
            invalid_distance = true;
            previous_distance.reset();
        }
    }

    if (valid_speed)
    {
        metrics.peak_speed_kmh = peak;
    }
    else
    {
        trace_diagnostic(metrics, trace, DiagnosticCode::InvalidSpeed, "speed");
    }
    if (!channels.time)
    {
        trace_diagnostic(metrics, trace, DiagnosticCode::InvalidTime, "time");
    }
    if (!channels.throttle)
    {
        trace_diagnostic(metrics, trace, DiagnosticCode::InvalidThrottle, "throttle");
    }
    if (!channels.brake)
    {
        trace_diagnostic(metrics, trace, DiagnosticCode::InvalidBrake, "brake");
    }
    if (invalid_distance)
    {
        trace_diagnostic(metrics, trace, DiagnosticCode::InvalidDistance, "distance");
    }
    if (negative_distance)
    {
        trace_diagnostic(metrics, trace, DiagnosticCode::NegativeDistance, "distance");
    }
    if (repeated_distance)
    {
        trace_diagnostic(metrics, trace, DiagnosticCode::RepeatedDistance, "distance");
    }
    if (decreasing_distance)
    {
        trace_diagnostic(metrics, trace, DiagnosticCode::DecreasingDistance, "distance");
    }
    return channels;
}

struct IntervalTotals
{
    std::size_t excluded{};
    double observed_seconds{};
    double included_seconds{};
    double max_dt_seconds{};
    double throttle_percent_seconds{};
    double brake_active_seconds{};
};

auto sum_intervals(const std::vector<TelemetrySample>& samples, ValidChannels channels) -> std::optional<IntervalTotals>
{
    IntervalTotals totals;
    for (std::size_t i = 0; i + 1 < samples.size(); ++i)
    {
        const auto& sample = samples[i];
        const auto dt = *samples[i + 1].time_seconds - *sample.time_seconds;
        if (!std::isfinite(dt) || dt <= 0)
        {
            return std::nullopt;
        }
        totals.observed_seconds += dt;
        totals.max_dt_seconds = std::max(totals.max_dt_seconds, dt);
        if (exceeds_time_threshold(dt, gap_threshold_seconds))
        {
            ++totals.excluded;
            continue;
        }
        totals.included_seconds += dt;
        if (channels.throttle)
        {
            totals.throttle_percent_seconds += *sample.throttle_percent * dt;
        }
        if (channels.brake && *sample.brake_active)
        {
            totals.brake_active_seconds += dt;
        }
    }
    return std::isfinite(totals.observed_seconds) ? std::optional{totals} : std::nullopt;
}

void analyze_trace(const TelemetryTrace& trace, LapMetrics& metrics)
{
    metrics.trace_file = trace.file;
    metrics.diagnostics.insert(metrics.diagnostics.end(), trace.diagnostics.begin(), trace.diagnostics.end());
    metrics.coverage.sample_count = trace.samples.size();
    const auto channels = analyze_channels(trace, metrics);
    if (trace.samples.size() == 1)
    {
        if (channels.time)
        {
            metrics.coverage.excluded_intervals = 0;
            metrics.coverage.observed_seconds = 0;
            metrics.coverage.included_seconds = 0;
        }
        trace_diagnostic(metrics, trace, DiagnosticCode::InsufficientSamples, "time");
        return;
    }
    if (!channels.time)
    {
        return;
    }

    const auto totals = sum_intervals(trace.samples, channels);
    if (!totals)
    {
        trace_diagnostic(metrics, trace, DiagnosticCode::InvalidTime, "time");
        return;
    }
    metrics.coverage.excluded_intervals = totals->excluded;
    metrics.coverage.observed_seconds = totals->observed_seconds;
    metrics.coverage.included_seconds = totals->included_seconds;
    metrics.coverage.max_dt_seconds = totals->max_dt_seconds;
    metrics.coverage.fraction = totals->included_seconds / totals->observed_seconds;
    if (totals->excluded > 0)
    {
        trace_diagnostic(metrics, trace, DiagnosticCode::SamplingGap, "time");
    }
    if (totals->included_seconds == 0)
    {
        trace_diagnostic(metrics, trace, DiagnosticCode::InsufficientCoverage, "time");
        return;
    }
    if (channels.throttle)
    {
        metrics.weighted_throttle_percent = totals->throttle_percent_seconds / totals->included_seconds;
    }
    if (channels.brake)
    {
        metrics.brake_active_fraction = totals->brake_active_seconds / totals->included_seconds;
    }
}

auto analyze_timing(const Lap& lap, LapMetrics& metrics) -> bool
{
    metrics.timing = lap.timing;
    metrics.clean_timing = lap.consistent_join && lap.timing.deleted == FlagState::Absent &&
                           lap.timing.pit_in == FlagState::Absent && lap.timing.pit_out == FlagState::Absent &&
                           positive(lap.timing.lap_seconds) && std::ranges::all_of(lap.timing.sector_seconds, positive);
    metrics.session_table = lap.session_table;
    metrics.driver_table = lap.driver_table;
    metrics.diagnostics = lap.diagnostics;
    bool missing_sector = false;
    for (std::size_t i = 0; i < sector_fields.size(); ++i)
    {
        if (!lap.timing.sector_seconds[i])
        {
            metrics.diagnostics.push_back({DiagnosticCode::MissingSector, lap.key, lap.driver_table, sector_fields[i]});
            missing_sector = true;
        }
    }
    return missing_sector;
}

auto delta(std::optional<double> a, std::optional<double> b) -> std::optional<double>
{
    if (!finite(a) || !finite(b))
    {
        return std::nullopt;
    }
    const auto difference = *a - *b;
    return std::isfinite(difference) ? std::optional{difference} : std::nullopt;
}
} // namespace

auto analyze_lap(const Lap* lap, const TelemetryTrace* trace) -> Result<LapMetrics>
{
    if (!lap && !trace)
    {
        return std::unexpected(TelemetryError{ErrorCode::NoLapData, {}, {}, {}});
    }
    if (lap && trace &&
        (lap->source.root != trace->source.root || lap->key != trace->key ||
         (!lap->source.date_text.empty() && !trace->source.date_text.empty() &&
          lap->source.date_text != trace->source.date_text) ||
         (lap->source.expected_laps && trace->source.expected_laps &&
          lap->source.expected_laps != trace->source.expected_laps)))
    {
        return std::unexpected(TelemetryError{ErrorCode::MismatchedInputs, trace->file, trace->key, {}});
    }
    if (trace && trace->samples.empty())
    {
        return std::unexpected(TelemetryError{ErrorCode::InvalidSchema, trace->file, trace->key, "tel"});
    }

    LapMetrics metrics;
    metrics.source = lap ? lap->source : trace->source;
    metrics.key = lap ? lap->key : trace->key;
    const auto missing_sector = lap && analyze_timing(*lap, metrics);
    bool span_mismatch = false;
    if (trace)
    {
        analyze_trace(*trace, metrics);
        if (metrics.coverage.sample_count >= 2)
        {
            metrics.trace_minus_lap_seconds = delta(metrics.coverage.observed_seconds, metrics.timing.lap_seconds);
            span_mismatch = metrics.trace_minus_lap_seconds &&
                            exceeds_time_threshold(std::abs(*metrics.trace_minus_lap_seconds), span_tolerance_seconds);
            if (span_mismatch)
            {
                trace_diagnostic(metrics, *trace, DiagnosticCode::TraceDurationMismatch, "time");
            }
        }
    }
    if (lap && lap->key.lap_number == 1 && (missing_sector || span_mismatch))
    {
        metrics.diagnostics.push_back({DiagnosticCode::FirstLapAnomaly, lap->key, lap->driver_table, {}});
    }
    return metrics;
}

auto compare_laps(const LapMetrics& a, const LapMetrics& b) -> LapComparison
{
    LapComparison result{a, b, {}, {}, {}, {}, {}};
    if (a.clean_timing && b.clean_timing)
    {
        result.recorded_lap_delta_seconds = delta(a.timing.lap_seconds, b.timing.lap_seconds);
        for (std::size_t i = 0; i < result.recorded_sector_delta_seconds.size(); ++i)
        {
            result.recorded_sector_delta_seconds[i] = delta(a.timing.sector_seconds[i], b.timing.sector_seconds[i]);
        }
    }
    result.peak_speed_delta_kmh = delta(a.peak_speed_kmh, b.peak_speed_kmh);
    result.weighted_throttle_delta_points = delta(a.weighted_throttle_percent, b.weighted_throttle_percent);
    result.brake_active_fraction_delta = delta(a.brake_active_fraction, b.brake_active_fraction);
    return result;
}
} // namespace f1_pulse::telemetry
