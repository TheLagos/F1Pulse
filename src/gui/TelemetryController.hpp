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

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>

namespace f1_pulse::gui
{
/// Driver A and B series of one channel, shared read-only with TraceChart through a QVariant.
struct ChartSeries
{
    std::shared_ptr<const telemetry::DistanceSeries> a;
    std::shared_ptr<const telemetry::DistanceSeries> b;
};

/// Everything the view needs for one selection. Built on the thread pool, consumed on the GUI thread.
struct LapView
{
    telemetry::LapComparison comparison;
    std::shared_ptr<const assistant::ContextDoc> context; // the chat's grounding document
    ChartSeries speed;
    ChartSeries throttle;
    ChartSeries brake;
    double lap_distance_m{0.0};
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
    Q_PROPERTY(QStringList drivers READ drivers NOTIFY raceChanged)
    Q_PROPERTY(QVariantList laps READ laps NOTIFY selectionChanged)
    Q_PROPERTY(QString driverA READ driverA NOTIFY selectionChanged)
    Q_PROPERTY(QString driverB READ driverB NOTIFY selectionChanged)
    Q_PROPERTY(int lap READ lap NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList timingRows READ timingRows NOTIFY viewChanged)
    Q_PROPERTY(QVariantList summaryRows READ summaryRows NOTIFY viewChanged)
    Q_PROPERTY(QStringList warnings READ warnings NOTIFY viewChanged)
    Q_PROPERTY(QVariant speedSeries READ speedSeries NOTIFY viewChanged)
    Q_PROPERTY(QVariant throttleSeries READ throttleSeries NOTIFY viewChanged)
    Q_PROPERTY(QVariant brakeSeries READ brakeSeries NOTIFY viewChanged)
    Q_PROPERTY(double lapDistance READ lapDistance NOTIFY viewChanged)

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
    auto drivers() const -> QStringList;
    auto laps() const -> QVariantList;
    auto driverA() const -> QString;
    auto driverB() const -> QString;
    auto lap() const -> int;
    auto timingRows() const -> QVariantList;
    auto summaryRows() const -> QVariantList;
    auto warnings() const -> QStringList;
    auto speedSeries() const -> QVariant;
    auto throttleSeries() const -> QVariant;
    auto brakeSeries() const -> QVariant;
    /// Shared chart X extent in metres: the furthest kept sample of any shown series; 0 without a view.
    auto lapDistance() const -> double;

    /// Selects a comparison. Unknown drivers are ignored. The lap list follows driver A; a lap driver A did not
    /// record falls back to driver A's first lap. Supersedes any comparison still loading.
    Q_INVOKABLE void select(const QString& driver_a, const QString& driver_b, int lap);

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
    void onRaceLoaded(const std::expected<std::shared_ptr<const telemetry::Session>, std::string>& result);
    void onLapLoaded(std::uint64_t selection_id, const std::expected<LapView, std::string>& result);
    void clearView();
    /// Names the current selection {A, B, lap}: a different key starts a new chat.
    auto comparisonKey() const -> QString;
    auto comparisonLabel() const -> QString;

    std::filesystem::path m_race_root;
    State m_state{State::LoadingRace};
    QString m_error_text;
    std::shared_ptr<const telemetry::Session> m_session;
    QStringList m_drivers;
    QVariantList m_laps;
    QString m_driver_a;
    QString m_driver_b;
    int m_lap{0};
    std::uint64_t m_selection_id{0};
    std::shared_ptr<const LapView> m_view;
    QVariantList m_timing_rows;
    QVariantList m_summary_rows;
    QStringList m_warnings;
    bool m_closed{false};
    QThreadPool m_pool; // declared last: destroyed (and waited for) first
};
} // namespace f1_pulse::gui

Q_DECLARE_METATYPE(f1_pulse::gui::ChartSeries)
