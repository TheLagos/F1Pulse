#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace f1_pulse::telemetry
{
struct LapKey
{
    std::string driver_code;
    int lap_number{};
    auto operator<=>(const LapKey&) const = default;
};

struct RaceSource
{
    std::filesystem::path root;
    std::string date_text;
    std::optional<int> expected_laps;

    static constexpr std::string_view repository = "TracingInsights/2024";
    static constexpr std::string_view event = "British Grand Prix";
    static constexpr std::string_view session = "Race";
    static constexpr std::string_view declared_revision = "d1543a71370d9b617b627319f8ad80b2f85dfd5e";
};

struct Driver
{
    std::string code;
    std::optional<std::string> number;
    std::optional<std::string> first_name;
    std::optional<std::string> last_name;
    std::optional<std::string> team;
};

enum class FlagState
{
    Unknown,
    Absent,
    Present,
};

struct RecordedTiming
{
    std::optional<double> lap_seconds;
    std::array<std::optional<double>, 3> sector_seconds{};
    FlagState deleted{};
    FlagState pit_in{};
    FlagState pit_out{};
    // Shared table `wR`; nullopt when the column or the cell is absent or not a boolean. A present but malformed value
    // adds a MalformedValue diagnostic to the lap.
    std::optional<bool> rainfall;
};

enum class ErrorCode
{
    InvalidRoot,
    UnsupportedSession,
    InvalidSelection,
    UnknownDriver,
    UnknownLap,
    UnsafePath,
    MissingFile,
    UnreadableFile,
    FileTooLarge,
    InvalidJson,
    InvalidSchema,
    DuplicateKey,
    TooManyRows,
    TooManySamples,
    NoLapData,
    MismatchedInputs,
};

struct TelemetryError
{
    ErrorCode code;
    std::filesystem::path file;
    std::optional<LapKey> lap;
    std::string field;
};

template <typename T> using Result = std::expected<T, TelemetryError>;

enum class DiagnosticCode
{
    MissingDriverRow,
    ExtraDriverRow,
    InvalidDriverRow,
    DuplicateDriverRow,
    TimingMismatch,
    InvalidTime,
    InvalidDistance,
    InvalidSpeed,
    InvalidThrottle,
    InvalidBrake,
    SamplingGap,
    InsufficientSamples,
    InsufficientCoverage,
    NegativeDistance,
    RepeatedDistance,
    DecreasingDistance,
    MissingSector,
    TraceDurationMismatch,
    FirstLapAnomaly,
    // An auxiliary column (`x`, `y`, `wR`) is present but a cell, or the column itself, is not a usable value.
    // An absent column or an explicitly missing cell (null, "None") stays silent.
    MalformedValue,
};

/// Returns the enumerator name, e.g. "MissingFile". Never empty.
auto to_string(ErrorCode code) -> std::string_view;
/// Returns the enumerator name, e.g. "SamplingGap". Never empty.
auto to_string(DiagnosticCode code) -> std::string_view;

struct Diagnostic
{
    DiagnosticCode code;
    std::optional<LapKey> lap;
    std::filesystem::path file;
    std::string field;
    // Zero-based source table index for a row without a valid lap key.
    std::optional<std::size_t> source_row_index{};
};

struct Lap
{
    RaceSource source;
    LapKey key;
    RecordedTiming timing;
    bool consistent_join{};
    std::filesystem::path session_table;
    std::filesystem::path driver_table;
    std::vector<Diagnostic> diagnostics;
};

struct TelemetrySample
{
    std::optional<double> time_seconds;
    std::optional<double> distance_metres;
    std::optional<double> speed_kmh;
    std::optional<double> throttle_percent;
    std::optional<bool> brake_active;
    // Track position in the source's planar coordinates (`x`, `y`). Auxiliary: an absent or invalid cell is nullopt.
    // An absent column or a null cell adds no diagnostic; any other invalid cell or column adds one MalformedValue.
    std::optional<double> x;
    std::optional<double> y;
};

struct TelemetryTrace
{
    RaceSource source;
    LapKey key;
    std::filesystem::path file;
    std::vector<TelemetrySample> samples;
    std::vector<Diagnostic> diagnostics;
};

namespace detail
{
struct TimingRow
{
    RecordedTiming timing;
    std::optional<double> pit_in_marker;
    std::optional<double> pit_out_marker;
    bool rainfall_malformed{}; // the shared table's `wR` cell or column is present but not usable
};
} // namespace detail

/// Holds the shared metadata for one local Race. Keep the directory stable during each loader call.
class Session
{
  public:
    auto source() const -> const RaceSource&;
    auto drivers() const -> const std::map<std::string, Driver, std::less<>>&;
    /// Lap numbers recorded for `driver_code` in the shared timing table, ascending; empty for an unknown driver.
    auto lap_numbers(std::string_view driver_code) const -> std::vector<int>;
    /// Timing of one lap as recorded in the shared table only (no driver-table join); nullopt for an unknown key.
    auto recorded_timing(std::string_view driver_code, int lap_number) const -> std::optional<RecordedTiming>;

  private:
    Session() = default;
    RaceSource m_source;
    std::map<std::string, Driver, std::less<>> m_drivers;
    std::map<LapKey, detail::TimingRow> m_timing;

    friend auto load_session(const std::filesystem::path&) -> Result<Session>;
    friend auto load_lap(const Session&, std::string_view, int) -> Result<Lap>;
    friend auto load_trace(const Session&, std::string_view, int) -> Result<TelemetryTrace>;
};

auto load_session(const std::filesystem::path& race_root) -> Result<Session>;
auto load_lap(const Session& session, std::string_view driver_code, int lap_number) -> Result<Lap>;
auto load_trace(const Session& session, std::string_view driver_code, int lap_number) -> Result<TelemetryTrace>;

enum class LapEventKind
{
    Start,  // lap 1
    PitIn,  // the driver's row has a pit-in marker
    PitOut, // the driver's row has a pit-out marker (including a pit-lane start on lap 1)
    Rain,   // any driver's row on the lap reports rainfall
};

struct LapEvent
{
    LapEventKind kind;
    std::optional<std::string> driver; // nullopt for Start and Rain
    auto operator==(const LapEvent&) const -> bool = default;
};

/// Events of `lap_number` from the shared timing table: Start, then Rain, then pit-ins and pit-outs by driver code.
auto lap_events(const Session& session, int lap_number) -> std::vector<LapEvent>;

struct TelemetryCoverage
{
    std::size_t sample_count{};
    std::optional<std::size_t> excluded_intervals;
    std::optional<double> observed_seconds;
    std::optional<double> included_seconds;
    std::optional<double> max_dt_seconds;
    std::optional<double> fraction;
};

struct LapMetrics
{
    RaceSource source;
    LapKey key;
    RecordedTiming timing;
    bool clean_timing{};
    std::optional<double> peak_speed_kmh;
    std::optional<double> weighted_throttle_percent;
    std::optional<double> brake_active_fraction;
    TelemetryCoverage coverage;
    std::optional<double> trace_minus_lap_seconds;
    std::optional<std::filesystem::path> session_table;
    std::optional<std::filesystem::path> driver_table;
    std::optional<std::filesystem::path> trace_file;
    std::vector<Diagnostic> diagnostics;
};

struct LapComparison
{
    LapMetrics a;
    LapMetrics b;
    std::optional<double> recorded_lap_delta_seconds;
    std::array<std::optional<double>, 3> recorded_sector_delta_seconds{};
    std::optional<double> peak_speed_delta_kmh;
    std::optional<double> weighted_throttle_delta_points;
    std::optional<double> brake_active_fraction_delta;
};

/// Borrows at least one input for the call. Two inputs must identify the same local lap.
auto analyze_lap(const Lap* lap, const TelemetryTrace* trace) -> Result<LapMetrics>;
auto compare_laps(const LapMetrics& a, const LapMetrics& b) -> LapComparison;

/// One telemetry channel along the lap distance. `distance_m` is strictly increasing and parallel to `value`.
struct DistanceSeries
{
    std::vector<double> distance_m;
    std::vector<double> value;
    std::size_t dropped{}; // samples not kept, see distance_series()
};

enum class Channel
{
    Speed,     // km/h
    Throttle,  // percent
    Brake,     // 0 = off, 1 = on
    PositionX, // source planar coordinates
    PositionY,
};

/// Keeps the samples whose distance and channel value are present, whose distance is finite and non-negative, and
/// whose distance is strictly greater than the last kept one; counts every other sample in `dropped`. Raw traces are
/// never assumed to be monotonic.
auto distance_series(const TelemetryTrace& trace, Channel channel) -> DistanceSeries;

enum class Lookup
{
    Linear, // interpolate between neighbouring samples (speed, throttle)
    Step,   // last sample at or before the distance (brake)
};

/// Value of `series` at `distance_m`; nullopt on an empty series or outside [first, last] distance.
auto value_at(const DistanceSeries& series, double distance_m, Lookup lookup) -> std::optional<double>;

/// Distances at which the trace's elapsed time (from its first sample with time and distance) reaches S1 and S1+S2,
/// linearly interpolated over samples with finite, non-decreasing time and increasing distance. nullopt when a sector
/// time is missing or not positive, or when the trace does not reach S1+S2.
auto sector_boundaries(const TelemetryTrace& trace, std::optional<double> s1_seconds, std::optional<double> s2_seconds)
    -> std::optional<std::array<double, 2>>;

struct Span
{
    double start_m{};
    double end_m{};
};

/// Spans between consecutive kept samples that are at least `min_gap_m` apart.
auto sample_gaps(const DistanceSeries& series, double min_gap_m = 50.0) -> std::vector<Span>;

struct TrackPoint
{
    double x{};
    double y{};
    double distance_m{};
};

struct Bounds
{
    double min_x{};
    double min_y{};
    double max_x{};
    double max_y{};
};

/// Track shape of one lap in the source's planar coordinates, ordered by strictly increasing distance.
struct TrackOutline
{
    std::vector<TrackPoint> points;
    std::optional<Bounds> bounds; // over every usable sample; nullopt when there are none
};

/// Keeps samples with finite position and distance whose distance is strictly greater than the last kept one, then
/// decimates evenly to at most `max_points` (at least 2), always keeping the first and last points.
auto track_outline(const TelemetryTrace& reference, std::size_t max_points = 400) -> TrackOutline;

/// Position at `distance_m`, linearly interpolated between outline points; nullopt outside [first, last] distance.
auto point_at(const TrackOutline& outline, double distance_m) -> std::optional<TrackPoint>;
} // namespace f1_pulse::telemetry
