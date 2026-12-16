#include "gui/TelemetryController.hpp"

#include "assistant/TelemetryContext.hpp"

#include <QFutureWatcher>
#include <QPointF>
#include <QRegularExpression>
#include <QVariantMap>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

namespace f1_pulse::gui
{
namespace
{
namespace telemetry = f1_pulse::telemetry;
using SessionPtr = std::shared_ptr<const telemetry::Session>;
using RaceOutcome = std::expected<RaceData, std::string>;
using LapOutcome = std::expected<LapView, std::string>;

constexpr auto unavailable = "unavailable";
constexpr std::string_view race_title = "2024 British GP · Race";
// How far before a trace's first sample or past its last one positionAt() still holds the dot at that sample.
constexpr double position_hold_m = 50.0;

auto to_qstring(std::string_view text) -> QString
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

auto to_utf8(const std::filesystem::path& path) -> std::string
{
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

auto describe(const telemetry::TelemetryError& error) -> std::string
{
    auto text = std::format("code: {}", telemetry::to_string(error.code));
    if (!error.file.empty())
    {
        text += std::format("\nfile: {}", to_utf8(error.file));
    }
    if (!error.field.empty())
    {
        text += std::format("\nfield: {}", error.field);
    }
    if (error.lap)
    {
        text += std::format("\nlap: {} {}", error.lap->driver_code, error.lap->lap_number);
    }
    return text;
}

// ---- pool tasks: plain values in, plain values out; never touch a QObject ----------------------------------

auto load_race(const std::filesystem::path& root) -> RaceOutcome
{
    try
    {
        auto session = telemetry::load_session(root);
        if (!session)
        {
            return std::unexpected(std::format("Cannot load the local Race telemetry.\nrace: {}\n{}\nSee "
                                               "data/README.md for the expected Race layout, or pass --race <dir>.",
                                               to_utf8(root), describe(session.error())));
        }
        RaceData race{std::make_shared<const telemetry::Session>(std::move(*session)), {}};
        // E2: a driver whose own files cannot be read is listed, not fatal. Reading one lap reads the driver table.
        for (const auto& [code, driver] : race.session->drivers())
        {
            const auto laps = race.session->lap_numbers(code);
            if (laps.empty())
            {
                continue;
            }
            if (const auto lap = telemetry::load_lap(*race.session, code, laps.front()); !lap)
            {
                race.unavailable.emplace_back(
                    code, std::format("data unreadable ({})", telemetry::to_string(lap.error().code)));
            }
        }
        return race;
    }
    catch (const std::exception& error)
    {
        return std::unexpected(std::format("Cannot load the local Race telemetry: {}", error.what()));
    }
}

auto driver_label(const telemetry::Session& session, std::string_view code) -> std::optional<assistant::DriverLabel>
{
    const auto found = session.drivers().find(code);
    if (found == session.drivers().end())
    {
        return std::nullopt;
    }
    const auto& driver = found->second;
    std::optional<std::string> full_name;
    if (driver.first_name && driver.last_name)
    {
        full_name = *driver.first_name + " " + *driver.last_name;
    }
    else
    {
        full_name = driver.first_name ? driver.first_name : driver.last_name;
    }
    return assistant::DriverLabel{full_name, driver.team};
}

struct DriverLap
{
    telemetry::LapMetrics metrics;
    telemetry::TelemetryTrace trace;
};

struct LapFailure
{
    std::string text;
    bool missing_trace{false}; // the timing loaded, the trace file does not exist (E3)
};

auto load_driver_lap(const telemetry::Session& session, const std::string& code, int lap)
    -> std::expected<DriverLap, LapFailure>
{
    const auto timing = telemetry::load_lap(session, code, lap);
    if (!timing)
    {
        return std::unexpected(LapFailure{describe(timing.error())});
    }
    auto trace = telemetry::load_trace(session, code, lap);
    if (!trace)
    {
        return std::unexpected(
            LapFailure{describe(trace.error()), trace.error().code == telemetry::ErrorCode::MissingFile});
    }
    auto metrics = telemetry::analyze_lap(&*timing, &*trace);
    if (!metrics)
    {
        return std::unexpected(LapFailure{describe(metrics.error())});
    }
    return DriverLap{std::move(*metrics), std::move(*trace)};
}

auto series_of(const DriverLap* lap, telemetry::Channel channel) -> std::shared_ptr<const telemetry::DistanceSeries>
{
    return lap ? std::make_shared<const telemetry::DistanceSeries>(telemetry::distance_series(lap->trace, channel))
               : nullptr;
}

auto chart_series(const DriverLap& a, const DriverLap* b, telemetry::Channel channel) -> ChartSeries
{
    return ChartSeries{series_of(&a, channel), series_of(b, channel)};
}

/// Every usable position sample, for positionAt.
auto positions(const telemetry::TelemetryTrace& trace) -> telemetry::TrackOutline
{
    return telemetry::track_outline(trace, std::max<std::size_t>(trace.samples.size(), 2));
}

auto track_frame(const std::optional<telemetry::Bounds>& bounds) -> std::optional<TrackFrame>
{
    if (!bounds)
    {
        return std::nullopt;
    }
    const auto width = bounds->max_x - bounds->min_x;
    const auto height = bounds->max_y - bounds->min_y;
    const auto scale = std::max(width, height);
    if (!std::isfinite(scale) || scale <= 0.0)
    {
        return std::nullopt;
    }
    return TrackFrame{bounds->min_x, bounds->max_y, scale, (1.0 - width / scale) / 2.0, (1.0 - height / scale) / 2.0};
}

auto build_lap_view(const SessionPtr& session, const std::string& code_a, const std::string& code_b, int lap)
    -> LapOutcome
{
    try
    {
        const auto a = load_driver_lap(*session, code_a, lap);
        if (!a)
        {
            return std::unexpected(std::format("Cannot load {} lap {}.\n{}", code_a, lap, a.error().text));
        }
        LapView view;
        std::optional<DriverLap> b;
        if (!code_b.empty())
        {
            auto loaded = load_driver_lap(*session, code_b, lap);
            if (loaded)
            {
                b = std::move(*loaded);
            }
            else if (loaded.error().missing_trace)
            {
                view.b_missing_telemetry = true; // E3: show A alone
            }
            else
            {
                return std::unexpected(std::format("Cannot load {} lap {}.\n{}", code_b, lap, loaded.error().text));
            }
        }
        const auto* lap_b = b ? &*b : nullptr;
        view.has_b = lap_b != nullptr;
        if (lap_b)
        {
            view.comparison = telemetry::compare_laps(a->metrics, lap_b->metrics);
            view.context = std::make_shared<const assistant::ContextDoc>(assistant::build_context_doc(
                view.comparison, driver_label(*session, code_a), driver_label(*session, code_b)));
            view.mode = assistant::ContextMode::Comparison;
        }
        else
        {
            view.comparison.a = a->metrics;
            view.context = std::make_shared<const assistant::ContextDoc>(
                assistant::build_context_doc(a->metrics, driver_label(*session, code_a)));
            view.mode = assistant::ContextMode::Solo;
        }
        view.speed = chart_series(*a, lap_b, telemetry::Channel::Speed);
        view.throttle = chart_series(*a, lap_b, telemetry::Channel::Throttle);
        view.brake = chart_series(*a, lap_b, telemetry::Channel::Brake);
        for (const auto* chart : {&view.speed, &view.throttle, &view.brake})
        {
            for (const auto& series : {chart->a, chart->b})
            {
                if (series && !series->distance_m.empty())
                {
                    view.lap_distance_m = std::max(view.lap_distance_m.value_or(0.0), series->distance_m.back());
                }
            }
        }
        const auto& sectors = a->metrics.timing.sector_seconds;
        view.sector_boundaries = telemetry::sector_boundaries(a->trace, sectors[0], sectors[1]);
        view.gaps_a = telemetry::sample_gaps(*view.speed.a);
        if (view.speed.b)
        {
            view.gaps_b = telemetry::sample_gaps(*view.speed.b);
        }
        view.outline = telemetry::track_outline(a->trace);
        view.positions_a = positions(a->trace);
        if (lap_b)
        {
            view.positions_b = positions(lap_b->trace);
        }
        view.frame = track_frame(view.positions_a.bounds);
        return view;
    }
    catch (const std::exception& error)
    {
        return std::unexpected(std::format("Cannot load lap {}: {}", lap, error.what()));
    }
}

// ---- display formatting (TASK-007 R3: QML shows these strings as they are) ---------------------------------

auto finite(std::optional<double> value) -> std::optional<double>
{
    return value && std::isfinite(*value) ? value : std::nullopt;
}

auto fixed(std::optional<double> value, int precision, std::string_view unit = {}) -> QString
{
    if (!finite(value))
    {
        return QString::fromLatin1(unavailable);
    }
    auto text = std::format("{:.{}f}", *value, precision);
    if (!unit.empty())
    {
        text += std::format(" {}", unit);
    }
    return to_qstring(text);
}

auto percent(std::optional<double> fraction) -> QString
{
    return fixed(finite(fraction).transform([](double value) { return value * 100.0; }), 1, "%");
}

/// m:ss.sss from one minute up, ss.sss below.
auto lap_time(std::optional<double> seconds) -> QString
{
    if (!finite(seconds) || *seconds < 0.0)
    {
        return fixed(seconds, 3);
    }
    const auto millis = static_cast<long long>(std::llround(*seconds * 1000.0));
    if (millis < 60'000)
    {
        return fixed(seconds, 3);
    }
    return to_qstring(std::format("{}:{:02}.{:03}", millis / 60'000, (millis / 1000) % 60, millis % 1000));
}

auto signed_delta(std::optional<double> seconds) -> QString
{
    return finite(seconds) ? to_qstring(std::format("{:+.3f}", *seconds)) : QString::fromLatin1(unavailable);
}

/// -1: A faster (gain), +1: A slower (loss), 0: unavailable or rounds to ±0.000.
auto delta_sign(std::optional<double> seconds) -> int
{
    if (!finite(seconds))
    {
        return 0;
    }
    const auto millis = std::llround(*seconds * 1000.0);
    return millis < 0 ? -1 : (millis > 0 ? 1 : 0);
}

/// Unsigned size of an A-B delta for the gap display: "0.300", "=" when it rounds to ±0.000, or unavailable.
/// The faster driver is told by delta_sign(); the signed value stays in "delta" and in the chat context.
auto gap_magnitude(std::optional<double> seconds) -> QString
{
    if (!finite(seconds))
    {
        return QString::fromLatin1(unavailable);
    }
    if (delta_sign(seconds) == 0)
    {
        return QStringLiteral("=");
    }
    return fixed(std::abs(*seconds), 3);
}

/// A number for QML, or null when it is missing or not finite.
auto number_or_null(std::optional<double> value) -> QVariant
{
    return finite(value) ? QVariant(*value) : QVariant();
}

/// A single-driver row: driver B, the delta and the gap are null.
auto solo_timing_row(const QString& label, std::optional<double> a, bool as_lap_time) -> QVariantMap
{
    return {{QStringLiteral("label"), label},  {QStringLiteral("a"), as_lap_time ? lap_time(a) : fixed(a, 3)},
            {QStringLiteral("b"), QVariant()}, {QStringLiteral("delta"), QVariant()},
            {QStringLiteral("sign"), 0},       {QStringLiteral("gap"), QVariant()}};
}

auto timing_row(const QString& label, std::optional<double> a, std::optional<double> b, std::optional<double> delta,
                bool as_lap_time) -> QVariantMap
{
    return {{QStringLiteral("label"), label},
            {QStringLiteral("a"), as_lap_time ? lap_time(a) : fixed(a, 3)},
            {QStringLiteral("b"), as_lap_time ? lap_time(b) : fixed(b, 3)},
            {QStringLiteral("delta"), signed_delta(delta)},
            {QStringLiteral("sign"), delta_sign(delta)},
            {QStringLiteral("gap"), gap_magnitude(delta)}};
}

auto summary_row(const QString& label, const QString& a, const QVariant& b, const QString& hint) -> QVariantMap
{
    return {{QStringLiteral("label"), label},
            {QStringLiteral("a"), a},
            {QStringLiteral("b"), b},
            {QStringLiteral("hint"), hint}};
}

/// A diagnostic in words for the warnings tooltip (S18B); the code names stay in the chat context and the CLI.
auto diagnostic_text(telemetry::DiagnosticCode code) -> std::string_view
{
    using telemetry::DiagnosticCode;
    switch (code)
    {
    case DiagnosticCode::MissingDriverRow:
        return "Lap missing from the driver's timing file";
    case DiagnosticCode::ExtraDriverRow:
        return "Extra lap in the driver's timing file";
    case DiagnosticCode::InvalidDriverRow:
        return "Unreadable row in the driver's timing file";
    case DiagnosticCode::DuplicateDriverRow:
        return "Lap listed twice in the driver's timing file";
    case DiagnosticCode::TimingMismatch:
        return "Lap time differs between the timing files";
    case DiagnosticCode::InvalidTime:
        return "Invalid time in telemetry";
    case DiagnosticCode::InvalidDistance:
        return "Invalid distance in telemetry";
    case DiagnosticCode::InvalidSpeed:
        return "Invalid speed in telemetry";
    case DiagnosticCode::InvalidThrottle:
        return "Invalid throttle in telemetry";
    case DiagnosticCode::InvalidBrake:
        return "Invalid brake in telemetry";
    case DiagnosticCode::SamplingGap:
        return "Sampling gap in telemetry";
    case DiagnosticCode::InsufficientSamples:
        return "Too few telemetry samples";
    case DiagnosticCode::InsufficientCoverage:
        return "Telemetry covers too little of the lap";
    case DiagnosticCode::NegativeDistance:
        return "Negative distance in telemetry";
    case DiagnosticCode::RepeatedDistance:
        return "Repeated distance in telemetry";
    case DiagnosticCode::DecreasingDistance:
        return "Distance goes backwards in telemetry";
    case DiagnosticCode::MissingSector:
        return "Sector time missing";
    case DiagnosticCode::TraceDurationMismatch:
        return "Telemetry length differs from the lap time";
    case DiagnosticCode::FirstLapAnomaly:
        return "Opening lap: timing starts from the grid";
    case DiagnosticCode::MalformedValue:
        return "Unreadable value in an extra telemetry column";
    }
    return "Data warning";
}

/// One lap's warnings in words, without the driver: the tooltip groups them under it.
auto lap_warnings(const telemetry::LapMetrics& lap, const ChartSeries& speed, const ChartSeries& throttle,
                  const ChartSeries& brake, bool is_a) -> QStringList
{
    QStringList warnings;
    for (const auto& diagnostic : lap.diagnostics)
    {
        // The field only where the text does not already name it: "Sector time missing (S1)", not "Negative
        // distance in telemetry (distance)".
        auto text = to_qstring(diagnostic_text(diagnostic.code));
        auto field = to_qstring(diagnostic.field);
        if (!field.isEmpty() && !text.contains(field, Qt::CaseInsensitive))
        {
            static const QRegularExpression sector(QStringLiteral("^s[1-3]$"));
            text += QStringLiteral(" (%1)").arg(sector.match(field).hasMatch() ? field.toUpper() : field);
        }
        warnings << text;
    }
    if (!lap.clean_timing)
    {
        warnings << QStringLiteral("Lap time not clean (deleted, pit or missing)");
    }
    const auto coverage = finite(lap.coverage.fraction);
    if (!coverage)
    {
        warnings << QStringLiteral("Coverage unavailable");
    }
    else if (*coverage < 1.0)
    {
        warnings << to_qstring(std::format("Coverage {:.1f}%", *coverage * 100.0));
    }
    const auto dropped = [&](const ChartSeries& series, std::string_view channel)
    {
        const auto& own = is_a ? series.a : series.b;
        if (own && own->dropped > 0)
        {
            warnings << to_qstring(std::format("{} chart: {} samples skipped", channel, own->dropped));
        }
    };
    dropped(speed, "Speed");
    dropped(throttle, "Throttle");
    dropped(brake, "Brake");
    return warnings;
}

auto warning_group(const QString& driver, const QStringList& items) -> QVariantMap
{
    return {{QStringLiteral("driver"), driver}, {QStringLiteral("items"), items}};
}
auto event_kind(telemetry::LapEventKind kind) -> QString
{
    switch (kind)
    {
    case telemetry::LapEventKind::Start:
        return QStringLiteral("Start");
    case telemetry::LapEventKind::PitIn:
        return QStringLiteral("PitIn");
    case telemetry::LapEventKind::PitOut:
        return QStringLiteral("PitOut");
    case telemetry::LapEventKind::Rain:
        break;
    }
    return QStringLiteral("Rain");
}

auto pitted(const telemetry::RecordedTiming& timing) -> bool
{
    return timing.pit_in == telemetry::FlagState::Present || timing.pit_out == telemetry::FlagState::Present;
}

/// Decision 3: what the shared table alone tells about a lap: missing lap or sector times and a deleted time.
auto table_warnings(const std::optional<telemetry::RecordedTiming>& timing) -> int
{
    if (!timing)
    {
        return 0;
    }
    int count = finite(timing->lap_seconds) ? 0 : 1;
    for (const auto& sector : timing->sector_seconds)
    {
        count += finite(sector) ? 0 : 1;
    }
    return count + (timing->deleted == telemetry::FlagState::Present ? 1 : 0);
}

/// Source coordinates to the unit square with y pointing down, as QML draws: the only place y is flipped.
auto to_unit(const TrackFrame& frame, double x, double y) -> QPointF
{
    return {(x - frame.min_x) / frame.scale + frame.offset_x, (frame.max_y - y) / frame.scale + frame.offset_y};
}

auto point_map(QPointF point) -> QVariantMap
{
    return {{QStringLiteral("x"), point.x()}, {QStringLiteral("y"), point.y()}};
}

auto span_list(const std::vector<telemetry::Span>& spans) -> QVariantList
{
    QVariantList list;
    for (const auto& span : spans)
    {
        list << QVariantMap{{QStringLiteral("start"), span.start_m}, {QStringLiteral("end"), span.end_m}};
    }
    return list;
}
} // namespace

TelemetryController::TelemetryController(std::filesystem::path race_root, QObject* parent)
    : QObject(parent), m_race_root(std::move(race_root))
{
    auto* watcher = new QFutureWatcher<RaceOutcome>(this);
    connect(watcher, &QFutureWatcherBase::finished, this,
            [this, watcher]
            {
                const auto result = watcher->result();
                watcher->deleteLater();
                onRaceLoaded(result);
            });
    watcher->setFuture(QtConcurrent::run(&m_pool, load_race, m_race_root));
}

TelemetryController::~TelemetryController()
{
    shutdown();
}

auto TelemetryController::state() const -> State
{
    return m_state;
}

auto TelemetryController::errorText() const -> QString
{
    return m_error_text;
}

auto TelemetryController::sourceLine() const -> QString
{
    return to_qstring(race_title) + QStringLiteral(" · ") + dataRevision();
}

auto TelemetryController::dataRevision() const -> QString
{
    return to_qstring(std::string_view(telemetry::RaceSource::declared_revision).substr(0, 7));
}

auto TelemetryController::raceTitle() const -> QString
{
    return to_qstring(race_title);
}

auto TelemetryController::drivers() const -> QStringList
{
    return m_drivers;
}

auto TelemetryController::laps() const -> QVariantList
{
    return m_laps;
}

auto TelemetryController::driverA() const -> QString
{
    return m_driver_a;
}

auto TelemetryController::driverB() const -> QString
{
    return m_driver_b;
}

auto TelemetryController::lap() const -> int
{
    return m_lap;
}

auto TelemetryController::timingRows() const -> QVariantList
{
    return m_timing_rows;
}

auto TelemetryController::summaryRows() const -> QVariantList
{
    return m_summary_rows;
}

auto TelemetryController::warnings() const -> QStringList
{
    return m_warnings;
}

auto TelemetryController::warningGroups() const -> QVariantList
{
    return m_warning_groups;
}

auto TelemetryController::speedSeries() const -> QVariant
{
    return m_view ? QVariant::fromValue(m_view->speed) : QVariant{};
}

auto TelemetryController::throttleSeries() const -> QVariant
{
    return m_view ? QVariant::fromValue(m_view->throttle) : QVariant{};
}

auto TelemetryController::brakeSeries() const -> QVariant
{
    return m_view ? QVariant::fromValue(m_view->brake) : QVariant{};
}

auto TelemetryController::lapDistance() const -> QVariant
{
    return m_view && m_view->lap_distance_m ? QVariant(*m_view->lap_distance_m) : QVariant{};
}

auto TelemetryController::solo() const -> bool
{
    return !m_driver_a.isEmpty() && m_driver_b.isEmpty();
}

auto TelemetryController::bMissingTelemetry() const -> bool
{
    return m_view && m_view->b_missing_telemetry;
}

auto TelemetryController::driverNames() const -> QVariantMap
{
    return m_driver_names;
}

auto TelemetryController::unavailableDrivers() const -> QVariantList
{
    return m_unavailable_drivers;
}

auto TelemetryController::lapRows() const -> QVariantList
{
    return m_lap_rows;
}

auto TelemetryController::sectorBar() const -> QVariant
{
    if (!m_view || !m_view->sector_boundaries)
    {
        return {};
    }
    const auto& comparison = m_view->comparison;
    QVariantList sectors;
    for (std::size_t i = 0; i < 3; ++i)
    {
        // A minus B; A's own sector time when B is not shown.
        const auto value =
            finite(m_view->has_b ? comparison.recorded_sector_delta_seconds[i] : comparison.a.timing.sector_seconds[i]);
        QVariant text;
        if (value)
        {
            text = m_view->has_b ? signed_delta(value) : fixed(value, 3);
        }
        sectors << QVariantMap{{QStringLiteral("label"), QStringLiteral("S%1").arg(i + 1)},
                               {QStringLiteral("value"), number_or_null(value)},
                               {QStringLiteral("text"), text},
                               {QStringLiteral("sign"), m_view->has_b ? delta_sign(value) : 0}};
    }
    const auto& [first, second] = *m_view->sector_boundaries;
    return QVariantMap{{QStringLiteral("boundaries"), QVariantList{first, second}},
                       {QStringLiteral("sectors"), sectors}};
}

auto TelemetryController::gapSpans() const -> QVariant
{
    if (!m_view)
    {
        return {};
    }
    return QVariantMap{{QStringLiteral("a"), span_list(m_view->gaps_a)},
                       {QStringLiteral("b"), span_list(m_view->gaps_b)}};
}

auto TelemetryController::trackOutline() const -> QVariantList
{
    QVariantList points;
    if (!m_view || !m_view->frame)
    {
        return points;
    }
    for (const auto& point : m_view->outline.points)
    {
        points << point_map(to_unit(*m_view->frame, point.x, point.y));
    }
    return points;
}

auto TelemetryController::sectorTicks() const -> QVariantList
{
    QVariantList ticks;
    if (!m_view || !m_view->frame || !m_view->sector_boundaries)
    {
        return ticks;
    }
    const auto& positions = m_view->positions_a;
    for (const double distance : *m_view->sector_boundaries)
    {
        const auto at = telemetry::point_at(positions, distance);
        if (!at)
        {
            continue;
        }
        // The track direction from the positions one metre either side, or from the boundary itself at an end.
        constexpr double step_m = 1.0;
        const auto before = telemetry::point_at(positions, distance - step_m).value_or(*at);
        const auto after = telemetry::point_at(positions, distance + step_m).value_or(*at);
        auto tick = point_map(to_unit(*m_view->frame, at->x, at->y));
        // Negated dy: the same y flip as to_unit, so the angle is in the unit frame.
        tick.insert(QStringLiteral("angle"), std::atan2(-(after.y - before.y), after.x - before.x));
        ticks << tick;
    }
    return ticks;
}

QVariant TelemetryController::positionAt(const QString& driver, double distance) const
{
    if (!m_view || !m_view->frame || driver.isEmpty())
    {
        return {};
    }
    const telemetry::TrackOutline* positions = nullptr;
    if (driver == m_driver_a)
    {
        positions = &m_view->positions_a;
    }
    else if (driver == m_driver_b && m_view->has_b)
    {
        positions = &m_view->positions_b;
    }
    if (!positions || positions->points.empty())
    {
        return {};
    }
    // Up to position_hold_m before the driver's first sample or past the last one, the dot stays at that sample: one
    // trace can start or end a few metres from the other, and the map would otherwise drop that driver's dot there.
    // Further out the car was not recorded, so there is no position. NaN fails every comparison and stays null.
    const auto& first = positions->points.front();
    const auto& last = positions->points.back();
    std::optional<telemetry::TrackPoint> at;
    if (distance < first.distance_m)
    {
        at = distance >= first.distance_m - position_hold_m ? std::optional{first} : std::nullopt;
    }
    else if (distance > last.distance_m)
    {
        at = distance <= last.distance_m + position_hold_m ? std::optional{last} : std::nullopt;
    }
    else
    {
        at = telemetry::point_at(*positions, distance);
    }
    return at ? QVariant(point_map(to_unit(*m_view->frame, at->x, at->y))) : QVariant();
}

void TelemetryController::select(const QString& driver_a, const QString& driver_b, int lap)
{
    const auto selectable = [this](const QString& code)
    { return m_drivers.contains(code) && !m_unavailable_codes.contains(code); };
    if (m_closed || !m_session || !selectable(driver_a) || (!driver_b.isEmpty() && !selectable(driver_b)))
    {
        return;
    }
    const auto code_a = driver_a.toStdString();
    const auto code_b = driver_b.toStdString();
    const auto laps_a = m_session->lap_numbers(code_a);
    if (std::ranges::find(laps_a, lap) == laps_a.end())
    {
        lap = laps_a.front(); // m_drivers holds only drivers with at least one lap
    }

    QVariantList laps;
    for (const int number : laps_a)
    {
        laps << number;
    }
    m_laps = std::move(laps);
    m_driver_a = driver_a;
    m_driver_b = driver_b;
    m_lap = lap;
    const auto selection_id = ++m_selection_id; // supersedes every comparison still loading
    emit selectionChanged();

    clearView();
    // The chat must not answer about the previous selection meanwhile.
    const auto mode = solo() ? assistant::ContextMode::Solo : assistant::ContextMode::Comparison;
    emit comparisonChanged({nullptr, comparisonKey(), comparisonLabel(solo()), mode});

    const auto laps_b = m_session->lap_numbers(code_b);
    if (!solo() && std::ranges::find(laps_b, lap) == laps_b.end())
    {
        setState(State::InvalidSelection, QStringLiteral("Lap %1 not recorded for %2").arg(lap).arg(driver_b));
        return;
    }

    setState(State::LoadingLap);
    auto* watcher = new QFutureWatcher<LapOutcome>(this);
    connect(watcher, &QFutureWatcherBase::finished, this,
            [this, watcher, selection_id]
            {
                const auto result = watcher->result();
                watcher->deleteLater();
                onLapLoaded(selection_id, result);
            });
    // T7: the task captures the shared session and plain values, never `this`.
    watcher->setFuture(QtConcurrent::run(&m_pool, build_lap_view, m_session, code_a, code_b, lap));
}

void TelemetryController::shutdown()
{
    if (m_closed)
    {
        return;
    }
    m_closed = true;
    ++m_selection_id;
    m_pool.waitForDone();
    setState(State::Closed);
}

void TelemetryController::setState(State state, QString error_text)
{
    if (m_state == state && m_error_text == error_text)
    {
        return;
    }
    m_state = state;
    m_error_text = std::move(error_text);
    emit stateChanged();
}

void TelemetryController::onRaceLoaded(const RaceOutcome& result)
{
    if (m_closed)
    {
        return;
    }
    if (!result)
    {
        setState(State::RaceError, to_qstring(result.error()));
        return;
    }
    m_session = result->session;
    QStringList drivers;
    for (const auto& [code, driver] : m_session->drivers())
    {
        if (!m_session->lap_numbers(code).empty())
        {
            drivers << to_qstring(code);
        }
        if (driver.last_name && !driver.last_name->empty())
        {
            m_driver_names.insert(to_qstring(code), to_qstring(*driver.last_name));
        }
    }
    m_drivers = std::move(drivers);
    for (const auto& [code, reason] : result->unavailable)
    {
        m_unavailable_codes << to_qstring(code);
        m_unavailable_drivers << QVariantMap{{QStringLiteral("code"), to_qstring(code)},
                                             {QStringLiteral("reason"), to_qstring(reason)}};
    }
    emit raceChanged();

    if (m_drivers.isEmpty())
    {
        setState(State::RaceError, QStringLiteral("The Race contains no recorded laps.\nSee data/README.md."));
        return;
    }
    QStringList available = m_drivers;
    available.removeIf([this](const QString& code) { return m_unavailable_codes.contains(code); });
    if (available.isEmpty())
    {
        setState(State::RaceError, QStringLiteral("No driver's data can be read.\nSee data/README.md."));
        return;
    }
    const auto driver_a = available.contains(QStringLiteral("HAM")) ? QStringLiteral("HAM") : available.first();
    available.removeAll(driver_a);
    const auto driver_b = available.contains(QStringLiteral("VER"))
                              ? QStringLiteral("VER")
                              : (available.isEmpty() ? QString() : available.first());
    select(driver_a, driver_b, default_lap);
}

void TelemetryController::onLapLoaded(std::uint64_t selection_id, const LapOutcome& result)
{
    if (m_closed || selection_id != m_selection_id)
    {
        return; // stale: a newer selection is loading or shown
    }
    if (!result)
    {
        setState(State::LapError, to_qstring(result.error()));
        return;
    }

    m_view = std::make_shared<const LapView>(*result);
    const auto& comparison = m_view->comparison;
    const auto& a = comparison.a;
    const auto& b = comparison.b;

    if (!m_view->has_b)
    {
        showSingle();
        return;
    }
    m_timing_rows = {
        timing_row(QStringLiteral("Lap"), a.timing.lap_seconds, b.timing.lap_seconds,
                   comparison.recorded_lap_delta_seconds, true),
        timing_row(QStringLiteral("S1"), a.timing.sector_seconds[0], b.timing.sector_seconds[0],
                   comparison.recorded_sector_delta_seconds[0], false),
        timing_row(QStringLiteral("S2"), a.timing.sector_seconds[1], b.timing.sector_seconds[1],
                   comparison.recorded_sector_delta_seconds[1], false),
        timing_row(QStringLiteral("S3"), a.timing.sector_seconds[2], b.timing.sector_seconds[2],
                   comparison.recorded_sector_delta_seconds[2], false),
    };
    m_summary_rows = {
        summary_row(QStringLiteral("Peak Speed"), fixed(a.peak_speed_kmh, 1, "km/h"),
                    fixed(b.peak_speed_kmh, 1, "km/h"), {}),
        summary_row(QStringLiteral("Avg Throttle"), fixed(a.weighted_throttle_percent, 1, "%"),
                    fixed(b.weighted_throttle_percent, 1, "%"), QStringLiteral("time-weighted")),
        summary_row(QStringLiteral("Braking"), percent(a.brake_active_fraction), percent(b.brake_active_fraction),
                    QStringLiteral("share of sampled lap time with the brake on")),
        summary_row(QStringLiteral("Coverage"), percent(a.coverage.fraction), percent(b.coverage.fraction),
                    QStringLiteral("share of the lap covered by telemetry samples")),
    };
    setWarnings({{m_driver_a, lap_warnings(a, m_view->speed, m_view->throttle, m_view->brake, true)},
                 {m_driver_b, lap_warnings(b, m_view->speed, m_view->throttle, m_view->brake, false)}});
    finishView();
}

void TelemetryController::showSingle()
{
    const auto& a = m_view->comparison.a;
    m_timing_rows = {
        solo_timing_row(QStringLiteral("Lap"), a.timing.lap_seconds, true),
        solo_timing_row(QStringLiteral("S1"), a.timing.sector_seconds[0], false),
        solo_timing_row(QStringLiteral("S2"), a.timing.sector_seconds[1], false),
        solo_timing_row(QStringLiteral("S3"), a.timing.sector_seconds[2], false),
    };
    m_summary_rows = {
        summary_row(QStringLiteral("Peak Speed"), fixed(a.peak_speed_kmh, 1, "km/h"), {}, {}),
        summary_row(QStringLiteral("Avg Throttle"), fixed(a.weighted_throttle_percent, 1, "%"), {},
                    QStringLiteral("time-weighted")),
        summary_row(QStringLiteral("Braking"), percent(a.brake_active_fraction), {},
                    QStringLiteral("share of sampled lap time with the brake on")),
        summary_row(QStringLiteral("Coverage"), percent(a.coverage.fraction), {},
                    QStringLiteral("share of the lap covered by telemetry samples")),
    };
    std::vector<std::pair<QString, QStringList>> groups{
        {m_driver_a, lap_warnings(a, m_view->speed, m_view->throttle, m_view->brake, true)}};
    if (m_view->b_missing_telemetry)
    {
        // S18B: one warning that names the lap, in B's group.
        groups.emplace_back(m_driver_b,
                            QStringList{QStringLiteral("No telemetry on lap %1. Showing %2 only. Pick another lap to "
                                                       "compare.")
                                            .arg(m_lap)
                                            .arg(m_driver_a)});
    }
    setWarnings(groups);
    finishView();
}

void TelemetryController::setWarnings(const std::vector<std::pair<QString, QStringList>>& groups)
{
    m_warnings.clear();
    m_warning_groups.clear();
    for (const auto& [driver, items] : groups)
    {
        if (items.isEmpty())
        {
            continue;
        }
        m_warning_groups << warning_group(driver, items);
        for (const auto& item : items)
        {
            m_warnings << QStringLiteral("%1 L%2 · %3").arg(driver).arg(m_lap).arg(item);
        }
    }
    // S18B: B without a trace leads the flat list, as the sentence the badge's accessible name reads first.
    if (m_view && m_view->b_missing_telemetry)
    {
        m_warnings.move(m_warnings.size() - 1, 0);
        m_warnings.first() = QStringLiteral("%1 has no telemetry on lap %2. Showing %3 only. Pick another lap to "
                                            "compare.")
                                 .arg(m_driver_b)
                                 .arg(m_lap)
                                 .arg(m_driver_a);
    }
}

void TelemetryController::finishView()
{
    buildLapRows(); // the selected lap now has its full warning count
    setState(State::Ready);
    emit viewChanged();
    emit comparisonChanged({m_view->context, comparisonKey(), comparisonLabel(!m_view->has_b), m_view->mode});
}

void TelemetryController::buildLapRows()
{
    m_lap_rows.clear();
    if (!m_session || m_driver_a.isEmpty())
    {
        return;
    }
    const auto code_a = m_driver_a.toStdString();
    const auto code_b = m_driver_b.toStdString();
    const int final_lap = m_session->source().expected_laps.value_or(-1); // no race length: no Finish
    for (const int lap : m_session->lap_numbers(code_a))
    {
        // S18B: B without a trace hides B on the loaded lap's row only; other rows keep B from the timing data.
        const bool single = solo() || (lap == m_lap && m_view && m_view->b_missing_telemetry);
        QVariantList events;
        bool finish_added = false;
        for (const auto& event : telemetry::lap_events(*m_session, lap))
        {
            // Race-wide events, and pit events of the shown drivers only.
            if (event.driver && *event.driver != code_a && (single || *event.driver != code_b))
            {
                continue;
            }
            // The race's last lap (session_info total_laps) closes the race-wide events, before any pit event.
            if (event.driver && !finish_added && lap == final_lap)
            {
                events << QVariantMap{{QStringLiteral("kind"), QStringLiteral("Finish")},
                                      {QStringLiteral("driver"), QVariant()}};
                finish_added = true;
            }
            events << QVariantMap{
                {QStringLiteral("kind"), event_kind(event.kind)},
                {QStringLiteral("driver"), event.driver ? QVariant(to_qstring(*event.driver)) : QVariant()}};
        }
        if (!finish_added && lap == final_lap)
        {
            events << QVariantMap{{QStringLiteral("kind"), QStringLiteral("Finish")},
                                  {QStringLiteral("driver"), QVariant()}};
        }
        const auto timing_a = m_session->recorded_timing(code_a, lap);
        // Assigned in a branch, not through `single ? std::nullopt : ...`: GCC 13 reports the conditional's copy as
        // maybe-uninitialized where table_warnings() reads it.
        std::optional<telemetry::RecordedTiming> timing_b;
        if (!single)
        {
            timing_b = m_session->recorded_timing(code_b, lap);
        }
        // S04: a pit stop on the lap measures the stop, not the driving.
        std::optional<double> delta;
        if (timing_a && timing_b && !pitted(*timing_a) && !pitted(*timing_b) && finite(timing_a->lap_seconds) &&
            finite(timing_b->lap_seconds))
        {
            delta = *timing_a->lap_seconds - *timing_b->lap_seconds;
        }
        // A real 0 is a value; null only when nothing tells: no loaded view and no shared-table row for A.
        QVariant warnings;
        if (lap == m_lap && m_view)
        {
            warnings = static_cast<int>(m_warnings.size());
        }
        else if (timing_a)
        {
            warnings = table_warnings(timing_a) + table_warnings(timing_b);
        }
        m_lap_rows << QVariantMap{{QStringLiteral("lap"), lap},
                                  {QStringLiteral("events"), events},
                                  {QStringLiteral("delta"), delta ? QVariant(signed_delta(delta)) : QVariant()},
                                  {QStringLiteral("sign"), delta_sign(delta)},
                                  {QStringLiteral("warnings"), warnings}};
    }
}

auto TelemetryController::comparisonKey() const -> QString
{
    return QStringLiteral("%1|%2|%3").arg(m_driver_a, m_driver_b).arg(m_lap);
}

auto TelemetryController::comparisonLabel(bool single) const -> QString
{
    return single ? QStringLiteral("%1 · Lap %2").arg(m_driver_a).arg(m_lap)
                  : QStringLiteral("%1 vs %2 · Lap %3").arg(m_driver_a, m_driver_b).arg(m_lap);
}

void TelemetryController::clearView()
{
    m_view.reset();
    m_timing_rows.clear();
    m_summary_rows.clear();
    m_warnings.clear();
    m_warning_groups.clear();
    buildLapRows(); // the selection's laps, with warning counts from the shared table
    emit viewChanged();
}
} // namespace f1_pulse::gui
