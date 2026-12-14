#include "gui/TelemetryController.hpp"

#include "assistant/TelemetryContext.hpp"

#include <QFutureWatcher>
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
using RaceOutcome = std::expected<SessionPtr, std::string>;
using LapOutcome = std::expected<LapView, std::string>;

constexpr auto unavailable = "unavailable";
constexpr std::string_view race_title = "2024 British GP · Race";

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
        return std::make_shared<const telemetry::Session>(std::move(*session));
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

auto load_driver_lap(const telemetry::Session& session, const std::string& code, int lap)
    -> std::expected<DriverLap, std::string>
{
    const auto timing = telemetry::load_lap(session, code, lap);
    if (!timing)
    {
        return std::unexpected(describe(timing.error()));
    }
    auto trace = telemetry::load_trace(session, code, lap);
    if (!trace)
    {
        return std::unexpected(describe(trace.error()));
    }
    auto metrics = telemetry::analyze_lap(&*timing, &*trace);
    if (!metrics)
    {
        return std::unexpected(describe(metrics.error()));
    }
    return DriverLap{std::move(*metrics), std::move(*trace)};
}

auto chart_series(const DriverLap& a, const DriverLap& b, telemetry::Channel channel) -> ChartSeries
{
    return ChartSeries{std::make_shared<const telemetry::DistanceSeries>(telemetry::distance_series(a.trace, channel)),
                       std::make_shared<const telemetry::DistanceSeries>(telemetry::distance_series(b.trace, channel))};
}

auto build_lap_view(const SessionPtr& session, const std::string& code_a, const std::string& code_b, int lap)
    -> LapOutcome
{
    try
    {
        const auto a = load_driver_lap(*session, code_a, lap);
        if (!a)
        {
            return std::unexpected(std::format("Cannot load {} lap {}.\n{}", code_a, lap, a.error()));
        }
        const auto b = load_driver_lap(*session, code_b, lap);
        if (!b)
        {
            return std::unexpected(std::format("Cannot load {} lap {}.\n{}", code_b, lap, b.error()));
        }
        LapView view;
        view.comparison = telemetry::compare_laps(a->metrics, b->metrics);
        view.context = std::make_shared<const assistant::ContextDoc>(assistant::build_context_doc(
            view.comparison, driver_label(*session, code_a), driver_label(*session, code_b)));
        view.speed = chart_series(*a, *b, telemetry::Channel::Speed);
        view.throttle = chart_series(*a, *b, telemetry::Channel::Throttle);
        view.brake = chart_series(*a, *b, telemetry::Channel::Brake);
        for (const auto* chart : {&view.speed, &view.throttle, &view.brake})
        {
            for (const auto& series : {chart->a, chart->b})
            {
                if (!series->distance_m.empty())
                {
                    view.lap_distance_m = std::max(view.lap_distance_m, series->distance_m.back());
                }
            }
        }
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

auto summary_row(const QString& label, const QString& a, const QString& b, const QString& hint) -> QVariantMap
{
    return {{QStringLiteral("label"), label},
            {QStringLiteral("a"), a},
            {QStringLiteral("b"), b},
            {QStringLiteral("hint"), hint}};
}

auto lap_tag(const telemetry::LapMetrics& lap) -> std::string
{
    return std::format("{} L{}", lap.key.driver_code, lap.key.lap_number);
}

void add_lap_warnings(const telemetry::LapMetrics& lap, const ChartSeries& speed, const ChartSeries& throttle,
                      const ChartSeries& brake, bool is_a, QStringList& warnings)
{
    const auto tag = lap_tag(lap);
    for (const auto& diagnostic : lap.diagnostics)
    {
        auto text = std::format("{} · {}", tag, telemetry::to_string(diagnostic.code));
        if (!diagnostic.field.empty())
        {
            text += std::format(" · {}", diagnostic.field);
        }
        warnings << to_qstring(text);
    }
    if (!lap.clean_timing)
    {
        warnings << to_qstring(std::format("{} · timing not clean (deleted, pit or missing time)", tag));
    }
    const auto coverage = finite(lap.coverage.fraction);
    if (!coverage)
    {
        warnings << to_qstring(std::format("{} · coverage unavailable", tag));
    }
    else if (*coverage < 1.0)
    {
        warnings << to_qstring(std::format("{} · coverage {:.1f}%", tag, *coverage * 100.0));
    }
    const auto dropped = [&](const ChartSeries& series, std::string_view channel)
    {
        const auto& own = is_a ? series.a : series.b;
        if (own && own->dropped > 0)
        {
            warnings << to_qstring(std::format("{} · {} chart: {} samples skipped", tag, channel, own->dropped));
        }
    };
    dropped(speed, "speed");
    dropped(throttle, "throttle");
    dropped(brake, "brake");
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
    const auto revision = std::string_view(telemetry::RaceSource::declared_revision).substr(0, 7);
    return to_qstring(std::format("{} · {}", race_title, revision));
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

auto TelemetryController::lapDistance() const -> double
{
    return m_view ? m_view->lap_distance_m : 0.0;
}

void TelemetryController::select(const QString& driver_a, const QString& driver_b, int lap)
{
    if (m_closed || !m_session || !m_drivers.contains(driver_a) || !m_drivers.contains(driver_b))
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
    emit comparisonChanged({nullptr, comparisonKey(), comparisonLabel(), assistant::ContextMode::Comparison});

    const auto laps_b = m_session->lap_numbers(code_b);
    if (std::ranges::find(laps_b, lap) == laps_b.end())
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
    m_session = *result;
    QStringList drivers;
    for (const auto& [code, driver] : m_session->drivers())
    {
        if (!m_session->lap_numbers(code).empty())
        {
            drivers << to_qstring(code);
        }
    }
    m_drivers = std::move(drivers);
    emit raceChanged();

    if (m_drivers.isEmpty())
    {
        setState(State::RaceError, QStringLiteral("The Race contains no recorded laps.\nSee data/README.md."));
        return;
    }
    const auto pick = [this](const QString& preferred, qsizetype fallback)
    { return m_drivers.contains(preferred) ? preferred : m_drivers.at(std::min(fallback, m_drivers.size() - 1)); };
    select(pick(QStringLiteral("HAM"), 0), pick(QStringLiteral("VER"), 1), default_lap);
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
    QStringList warnings;
    add_lap_warnings(a, m_view->speed, m_view->throttle, m_view->brake, true, warnings);
    add_lap_warnings(b, m_view->speed, m_view->throttle, m_view->brake, false, warnings);
    m_warnings = std::move(warnings);

    setState(State::Ready);
    emit viewChanged();
    emit comparisonChanged({m_view->context, comparisonKey(), comparisonLabel(), assistant::ContextMode::Comparison});
}

auto TelemetryController::comparisonKey() const -> QString
{
    return QStringLiteral("%1|%2|%3").arg(m_driver_a, m_driver_b).arg(m_lap);
}

auto TelemetryController::comparisonLabel() const -> QString
{
    return QStringLiteral("%1 vs %2 · Lap %3").arg(m_driver_a, m_driver_b).arg(m_lap);
}

void TelemetryController::clearView()
{
    m_view.reset();
    m_timing_rows.clear();
    m_summary_rows.clear();
    m_warnings.clear();
    emit viewChanged();
}
} // namespace f1_pulse::gui
