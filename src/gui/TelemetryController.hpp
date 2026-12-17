#pragma once

#include "gui/ComparisonContext.hpp"
#include "telemetry/Telemetry.hpp"

#include <QMetaType>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace f1_pulse::gui
{
/// Driver A and B series of one channel, shared read-only with TraceChart through a QVariant.
struct ChartSeries
{
    std::shared_ptr<const telemetry::DistanceSeries> a;
    std::shared_ptr<const telemetry::DistanceSeries> b;
};

/// Maps the source's planar coordinates into the unit square: scaled by the longer side of A's bounds, the shorter
/// axis centred. y is flipped to point down (screen frame) for the outline, the sector ticks and positionAt alike.
struct TrackFrame
{
    double min_x{};
    double max_y{}; // source y grows up; the unit frame's y grows down, so y is measured from the top
    double scale{1.0};
    double offset_x{};
    double offset_y{};
};

/// Everything the view needs for one selection. Built on the thread pool, consumed on the GUI thread.
/// Solo (no driver B) and a driver B without a trace both leave `comparison.b` empty and `has_b` false.
struct LapView
{
    telemetry::LapComparison comparison;
    bool has_b{false};
    bool b_missing_telemetry{false};                      // driver B was selected but has no trace for the lap (E3)
    std::shared_ptr<const assistant::ContextDoc> context; // the chat's grounding document
    assistant::ContextMode mode{assistant::ContextMode::Comparison};
    ChartSeries speed;
    ChartSeries throttle;
    ChartSeries brake;
    std::optional<double> lap_distance_m; // none when no charted series has a sample
    std::optional<std::array<double, 2>> sector_boundaries; // from A's trace and A's recorded S1, S2
    std::vector<telemetry::Span> gaps_a;
    std::vector<telemetry::Span> gaps_b;
    telemetry::TrackOutline outline;     // A's, decimated for drawing
    telemetry::TrackOutline positions_a; // A's, every usable sample
    telemetry::TrackOutline positions_b; // B's, every usable sample; empty without B
    std::optional<TrackFrame> frame;     // nullopt when A has no usable positions
};

/// The loaded Race and the drivers whose files cannot be read, as {code, reason}. Built on the thread pool.
struct RaceData
{
    std::shared_ptr<const telemetry::Session> session;
    std::vector<std::pair<std::string, std::string>> unavailable;
};

/// Loads the Race and the selected lap pair off the GUI thread and exposes display-ready values to QML
/// (TASK-007 §3.1 T7, §4.2). Every number QML shows is formatted here.
class TelemetryController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY stateChanged)
    Q_PROPERTY(QString sourceLine READ sourceLine NOTIFY raceChanged)
    Q_PROPERTY(QString raceTitle READ raceTitle NOTIFY raceChanged)
    /// The data revision the loader declares, as a 7-character SHA, for the settings footer (S14).
    Q_PROPERTY(QString dataRevision READ dataRevision CONSTANT)
    Q_PROPERTY(QStringList drivers READ drivers NOTIFY raceChanged)
    Q_PROPERTY(QVariantList laps READ laps NOTIFY selectionChanged)
    Q_PROPERTY(QString driverA READ driverA NOTIFY selectionChanged)
    Q_PROPERTY(QString driverB READ driverB NOTIFY selectionChanged)
    Q_PROPERTY(int lap READ lap NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList timingRows READ timingRows NOTIFY viewChanged)
    Q_PROPERTY(QVariantList summaryRows READ summaryRows NOTIFY viewChanged)
    /// Every data warning of the view as "HAM L3 · text", B without a trace first (S18B); the badge counts them.
    Q_PROPERTY(QStringList warnings READ warnings NOTIFY viewChanged)
    /// The same warnings for the tooltip: [{driver, items: [text]}], driver A first, a driver without warnings left
    /// out. Texts are in words (no code names) and do not repeat the driver.
    Q_PROPERTY(QVariantList warningGroups READ warningGroups NOTIFY viewChanged)
    Q_PROPERTY(QVariant speedSeries READ speedSeries NOTIFY viewChanged)
    Q_PROPERTY(QVariant throttleSeries READ throttleSeries NOTIFY viewChanged)
    Q_PROPERTY(QVariant brakeSeries READ brakeSeries NOTIFY viewChanged)
    /// The longest charted distance in metres; null without a loaded view or without any
    /// charted sample, so QML never takes 0 as an axis range.
    Q_PROPERTY(QVariant lapDistance READ lapDistance NOTIFY viewChanged)
    /// Driver B is None: a single-driver view.
    Q_PROPERTY(bool solo READ solo NOTIFY selectionChanged)
    /// Driver B has no trace for the lap: the view is shaped like solo and the first warning says so (S18B).
    Q_PROPERTY(bool bMissingTelemetry READ bMissingTelemetry NOTIFY viewChanged)
    /// [{code, reason}] for drivers whose files cannot be read (S03); they stay in `drivers` but cannot be selected.
    Q_PROPERTY(QVariantList unavailableDrivers READ unavailableDrivers NOTIFY raceChanged)
    /// {code: surname} from the race's driver list; a driver without a surname has no entry (S03).
    Q_PROPERTY(QVariantMap driverNames READ driverNames NOTIFY raceChanged)
    /// One row per lap of driver A: {lap, events: [{kind, driver|null}], delta|null, sign, warnings|null} (S04).
    /// kind is Start, Rain, Finish (the race's last lap, from session_info total_laps), PitIn or PitOut; race-wide
    /// events (driver null) come first.
    /// warnings is a count (0 included), null only for a lap with no loaded view and no shared-table row for A.
    /// Every row has the same keys. Solo: no B delta, events or warnings on any row. B without a trace
    /// (bMissingTelemetry): only the loaded lap's row hides B; the other rows keep B from the timing data, and are
    /// the same while the lap loads and once it is loaded.
    Q_PROPERTY(QVariantList lapRows READ lapRows NOTIFY viewChanged)
    /// null, or {boundaries: [m, m], sectors: [{label, value|null, text|null, sign}] x 3}.
    Q_PROPERTY(QVariant sectorBar READ sectorBar NOTIFY viewChanged)
    /// {a: [{start, end}], b: [...]}: stretches in metres with no sample for at least 50 m (S05).
    Q_PROPERTY(QVariant gapSpans READ gapSpans NOTIFY viewChanged)
    /// [{x, y}] of driver A's lap in the unit square, y down; empty without positions.
    Q_PROPERTY(QVariantList trackOutline READ trackOutline NOTIFY viewChanged)
    /// [{x, y, angle}] at each sector boundary; angle is the track direction in radians in the same frame.
    Q_PROPERTY(QVariantList sectorTicks READ sectorTicks NOTIFY viewChanged)

  public:
    enum class State
    {
        LoadingRace,
        RaceError,
        LoadingLap,
        Ready,
        InvalidSelection, // driver B has no such lap; errorText says which
        LapError,
        Closed,
    };
    Q_ENUM(State)

    static constexpr int default_lap = 3;

    /// Starts loading the Race at `race_root` on the controller's thread pool.
    explicit TelemetryController(std::filesystem::path race_root, QObject* parent = nullptr);
    ~TelemetryController() override;

    TelemetryController(const TelemetryController&) = delete;
    auto operator=(const TelemetryController&) -> TelemetryController& = delete;

    auto state() const -> State;
    auto errorText() const -> QString;
    auto sourceLine() const -> QString;
    /// The race name shown in the panel; sourceLine() adds the data revision.
    auto raceTitle() const -> QString;
    auto dataRevision() const -> QString;
    auto drivers() const -> QStringList;
    auto laps() const -> QVariantList;
    auto driverA() const -> QString;
    auto driverB() const -> QString;
    auto lap() const -> int;
    auto timingRows() const -> QVariantList;
    auto summaryRows() const -> QVariantList;
    auto warnings() const -> QStringList;
    auto warningGroups() const -> QVariantList;
    auto speedSeries() const -> QVariant;
    auto throttleSeries() const -> QVariant;
    auto brakeSeries() const -> QVariant;
    /// Shared chart X extent in metres: the furthest kept sample of any shown series; null without a view, or
    /// when no shown series has a sample (never 0).
    auto lapDistance() const -> QVariant;
    auto solo() const -> bool;
    auto bMissingTelemetry() const -> bool;
    auto unavailableDrivers() const -> QVariantList;
    auto driverNames() const -> QVariantMap;
    auto lapRows() const -> QVariantList;
    auto sectorBar() const -> QVariant;
    auto gapSpans() const -> QVariant;
    auto trackOutline() const -> QVariantList;
    auto sectorTicks() const -> QVariantList;

    /// Selects a comparison; an empty `driver_b` selects driver A alone. Unknown and unavailable drivers are
    /// ignored. The lap list follows driver A; a lap driver A did not record falls back to driver A's first lap.
    /// Supersedes any comparison still loading.
    Q_INVOKABLE void select(const QString& driver_a, const QString& driver_b, int lap);

    /// Where `driver` (A or B) was at `distance` metres, as {x, y} in trackOutline's frame. Up to 50 m before the
    /// driver's first sample or past the last one it is that sample. Null further out, for NaN, for another driver,
    /// or without positions.
    Q_INVOKABLE QVariant positionAt(const QString& driver, double distance) const;

    /// Idempotent: drops every later result and waits for running pool tasks.
    void shutdown();

  signals:
    void stateChanged();
    void raceChanged();
    void selectionChanged();
    void viewChanged();
    /// The selection the chat is about: emitted without a document as soon as a selection is made (its lap is
    /// loading, or it is invalid), and again with the document once the lap is loaded.
    void comparisonChanged(const f1_pulse::gui::ComparisonContext& context);

  private:
    void setState(State state, QString error_text = {});
    void onRaceLoaded(const std::expected<RaceData, std::string>& result);
    void onLapLoaded(std::uint64_t selection_id, const std::expected<LapView, std::string>& result);
    void clearView();
    /// Fills the rows for a view without driver B (solo, or B has no trace), then finishView().
    void showSingle();
    /// Publishes the loaded view: lap rows, Ready, viewChanged and the chat's comparison.
    void finishView();
    void buildLapRows();
    /// Fills warnings() and warningGroups() from {driver, texts} in display order.
    void setWarnings(const std::vector<std::pair<QString, QStringList>>& groups);
    /// Names the current selection {A, B, lap}: a different key starts a new chat. B is empty in solo mode.
    auto comparisonKey() const -> QString;
    /// "HAM vs VER · Lap 3", or "HAM · Lap 3" when only driver A is shown.
    auto comparisonLabel(bool single) const -> QString;

    std::filesystem::path m_race_root;
    State m_state{State::LoadingRace};
    QString m_error_text;
    std::shared_ptr<const telemetry::Session> m_session;
    QStringList m_drivers;
    QVariantList m_unavailable_drivers;
    QStringList m_unavailable_codes;
    QVariantMap m_driver_names;
    QVariantList m_laps;
    QString m_driver_a;
    QString m_driver_b;
    int m_lap{0};
    std::uint64_t m_selection_id{0};
    std::shared_ptr<const LapView> m_view;
    QVariantList m_timing_rows;
    QVariantList m_summary_rows;
    QVariantList m_lap_rows;
    QStringList m_warnings;
    QVariantList m_warning_groups;
    bool m_closed{false};
    QThreadPool m_pool; // declared last: destroyed (and waited for) first
};
} // namespace f1_pulse::gui

Q_DECLARE_METATYPE(f1_pulse::gui::ChartSeries)
