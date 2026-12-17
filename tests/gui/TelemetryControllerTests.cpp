#include "gui/TelemetryController.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <filesystem>
#include <string>

namespace
{
using f1_pulse::gui::ChartSeries;
using f1_pulse::gui::ComparisonContext;
using f1_pulse::gui::TelemetryController;
using State = TelemetryController::State;

constexpr auto session_info = R"({
    "t0_date":"2024-07-07T13:04:57.029000","total_laps":52,
    "session_info":{"Meeting":{"Name":"British Grand Prix"},"Type":"Race","Name":"Race"}
})";

constexpr auto drivers = R"({"drivers":[{"driver":"HAM","fn":"Lewis","ln":"Hamilton"},{"driver":"VER"}]})";

constexpr auto both_laps = R"({
    "drv":["HAM","HAM","VER","VER"],"lap":[3,4,3,4],"time":[90,91,92,93],
    "s1":[29,30,31,31],"s2":[36,36,36,37],"s3":[25,25,25,25],
    "del":[false,false,false,false],"pin":["None","None","None","None"],"pout":[null,null,null,null]
})";

constexpr auto ham_laps = R"({
    "drv":["HAM","HAM"],"lap":[3,4],"time":[90,91],"s1":[29,30],"s2":[36,36],"s3":[25,25],
    "del":[false,false],"pin":["None","None"],"pout":[null,null]
})";

constexpr auto ver_laps = R"({
    "drv":["VER","VER"],"lap":[3,4],"time":[92,93],"s1":[31,31],"s2":[36,37],"s3":[25,25],
    "del":[false,false],"pin":["None","None"],"pout":[null,null]
})";

constexpr auto trace = R"({"tel":{"time":[0,0.5,1],"distance":[0,20,40],"speed":[300,310,305],
    "throttle":[100,60,100],"brake":[0,1,0]}})";

// A trace that reaches both sector boundaries of lap 3 (S1 29 s, S1+S2 65 s) at 1,800 m and 4,200 m, with positions
// on a 1,000 x 500 rectangle and every sample more than 50 m from the next.
constexpr auto rich_trace = R"({"tel":{"time":[0,29,65,90],"distance":[0,1800,4200,5800],"speed":[300,310,305,290],
    "throttle":[100,60,100,90],"brake":[0,1,0,0],"x":[0,1000,1000,0],"y":[0,0,500,500]}})";

/// A minimal valid Race in a temporary directory.
class RaceDir
{
  public:
    RaceDir()
    {
        QVERIFY(m_dir.isValid());
        QVERIFY(QDir(m_dir.path()).mkpath(QStringLiteral("HAM")));
        QVERIFY(QDir(m_dir.path()).mkpath(QStringLiteral("VER")));
        write("session_info.json", session_info);
        write("drivers.json", drivers);
        write("session_laptimes.json", both_laps);
        write("HAM/laptimes.json", ham_laps);
        write("VER/laptimes.json", ver_laps);
        for (const auto* file : {"HAM/3_tel.json", "HAM/4_tel.json", "VER/3_tel.json", "VER/4_tel.json"})
        {
            write(file, trace);
        }
    }

    void write(const char* relative, const char* text) const
    {
        QFile file(m_dir.filePath(QString::fromUtf8(relative)));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QVERIFY(file.write(text) == qint64(std::char_traits<char>::length(text)));
    }

    auto root() const -> std::filesystem::path
    {
        return std::filesystem::path(m_dir.path().toStdWString());
    }

  private:
    QTemporaryDir m_dir;
};

auto row(const QVariantList& rows, qsizetype index) -> QVariantMap
{
    return rows.at(index).toMap();
}

auto point(const QVariant& value) -> QPointF
{
    const auto map = value.toMap();
    return {map.value(QStringLiteral("x")).toDouble(), map.value(QStringLiteral("y")).toDouble()};
}

auto near(QPointF actual, QPointF expected) -> bool
{
    return std::abs(actual.x() - expected.x()) < 1e-9 && std::abs(actual.y() - expected.y()) < 1e-9;
}
} // namespace

class TelemetryControllerTests final : public QObject
{
    Q_OBJECT

  private slots:
    void loadsRaceAndShowsDefaultComparison();
    void staleSelectionResultIsDropped();
    void lapErrorSetsErrorState();
    void lapMissingForDriverBIsAnInvalidSelection();
    void lapListFollowsDriverA();
    void raceErrorSetsRaceErrorState();
    void shutdownDropsLaterResults();
    void localRaceMatchesCliContext();
    void soloSelectionShowsDriverAOnly();
    void lapRowsCarryEventsDeltaAndWarnings();
    void sectorBarMatchesTheTimingRows();
    void driverBWithoutTraceLooksSolo();
    void trackOutlineAndPositionsAreNormalised();
    void positionHoldsTheEndSamplesWithin50Metres();
    void unavailableDriverIsListedWithItsReason();
    void driverNamesComeFromTheDriverList();
    void lapDistanceIsNullWhenNoSeriesHasSamples();
    void finalLapCarriesAFinishEvent();
    void warningGroupsAreReadableAndByDriver();
    void dataRevisionIsTheShortDeclaredSha();
};

void TelemetryControllerTests::loadsRaceAndShowsDefaultComparison()
{
    RaceDir race;
    TelemetryController controller(race.root());
    QSignalSpy comparisons(&controller, &TelemetryController::comparisonChanged);
    QCOMPARE(controller.state(), State::LoadingRace);

    QTRY_COMPARE(controller.state(), State::Ready);
    QCOMPARE(controller.drivers(), (QStringList{QStringLiteral("HAM"), QStringLiteral("VER")}));
    QCOMPARE(controller.driverA(), QStringLiteral("HAM"));
    QCOMPARE(controller.driverB(), QStringLiteral("VER"));
    QCOMPARE(controller.lap(), 3);
    QCOMPARE(controller.laps(), (QVariantList{3, 4}));
    QVERIFY(controller.sourceLine().startsWith(QStringLiteral("2024 British GP · Race · d1543a7")));
    QCOMPARE(controller.raceTitle(), QStringLiteral("2024 British GP · Race"));

    const auto timing = controller.timingRows();
    QCOMPARE(timing.size(), 4);
    QCOMPARE(row(timing, 0).value(QStringLiteral("a")).toString(), QStringLiteral("1:30.000"));
    QCOMPARE(row(timing, 0).value(QStringLiteral("b")).toString(), QStringLiteral("1:32.000"));
    QCOMPARE(row(timing, 0).value(QStringLiteral("delta")).toString(), QStringLiteral("-2.000"));
    QCOMPARE(row(timing, 0).value(QStringLiteral("sign")).toInt(), -1);
    QCOMPARE(row(timing, 2).value(QStringLiteral("delta")).toString(), QStringLiteral("+0.000"));
    QCOMPARE(row(timing, 2).value(QStringLiteral("sign")).toInt(), 0);
    QCOMPARE(row(timing, 0).value(QStringLiteral("gap")).toString(), QStringLiteral("2.000"));
    QCOMPARE(row(timing, 2).value(QStringLiteral("gap")).toString(), QStringLiteral("="));

    const auto summary = controller.summaryRows();
    QCOMPARE(summary.size(), 4);
    QCOMPARE(row(summary, 0).value(QStringLiteral("a")).toString(), QStringLiteral("310.0 km/h"));

    const auto speed = controller.speedSeries().value<ChartSeries>();
    QVERIFY(speed.a && speed.b);
    QCOMPARE(speed.a->distance_m.size(), std::size_t{3});
    QCOMPARE(controller.lapDistance(), QVariant(40.0));

    // The selection was announced without a context while the lap loaded, then with the context document.
    QCOMPARE(comparisons.count(), 2);
    const auto loading = comparisons.at(0).at(0).value<ComparisonContext>();
    QVERIFY(!loading.doc);
    QCOMPARE(loading.key, QStringLiteral("HAM|VER|3"));
    const auto last = comparisons.last().at(0).value<ComparisonContext>();
    QVERIFY(last.doc);
    QCOMPARE(last.key, QStringLiteral("HAM|VER|3"));
    QVERIFY(last.mode == f1_pulse::assistant::ContextMode::Comparison);
    QVERIFY(last.doc->text.find("driver: HAM") != std::string::npos);
    QVERIFY(last.doc->text.find("driver: VER") != std::string::npos);
    QVERIFY(!last.doc->sections.empty());
    QCOMPARE(last.label, QStringLiteral("HAM vs VER · Lap 3"));
}

void TelemetryControllerTests::staleSelectionResultIsDropped()
{
    RaceDir race;
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);

    QStringList labels;
    QObject::connect(&controller, &TelemetryController::comparisonChanged, this,
                     [&](const ComparisonContext& context)
                     {
                         if (context.doc)
                         {
                             labels << context.label;
                         }
                     });
    // No event processing between the two calls: lap 4's result can only arrive after lap 3 was selected.
    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 4);
    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 3);

    QTRY_COMPARE(controller.state(), State::Ready);
    QTRY_COMPARE(labels.size(), 1);
    QTest::qWait(100);
    QCOMPARE(labels, QStringList{QStringLiteral("HAM vs VER · Lap 3")});
    QCOMPARE(controller.lap(), 3);
    QCOMPARE(row(controller.timingRows(), 0).value(QStringLiteral("a")).toString(), QStringLiteral("1:30.000"));
}

void TelemetryControllerTests::lapErrorSetsErrorState()
{
    RaceDir race;
    race.write("HAM/4_tel.json", "{");
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);
    QSignalSpy comparisons(&controller, &TelemetryController::comparisonChanged);

    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 4);
    QTRY_COMPARE(controller.state(), State::LapError);
    QVERIFY(controller.errorText().contains(QStringLiteral("HAM lap 4")));
    QVERIFY(controller.errorText().contains(QStringLiteral("InvalidJson")));
    QVERIFY(controller.timingRows().isEmpty());
    QVERIFY(!controller.speedSeries().isValid());
    QVERIFY(controller.lapDistance().isNull()); // no view: unknown, not 0
    QCOMPARE(comparisons.count(), 1);
    // The chat has no context for a failed lap.
    QVERIFY(!comparisons.at(0).at(0).value<ComparisonContext>().doc);
}

void TelemetryControllerTests::lapMissingForDriverBIsAnInvalidSelection()
{
    RaceDir race;
    race.write("session_laptimes.json", R"({
        "drv":["HAM","HAM","VER"],"lap":[3,4,3],"time":[90,91,92],"s1":[29,30,31],"s2":[36,36,36],"s3":[25,25,25],
        "del":[false,false,false],"pin":["None","None","None"],"pout":[null,null,null]
    })");
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);

    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 4);
    QCOMPARE(controller.state(), State::InvalidSelection);
    QCOMPARE(controller.errorText(), QStringLiteral("Lap 4 not recorded for VER"));
    QCOMPARE(controller.lap(), 4);
    QVERIFY(controller.timingRows().isEmpty());
}

void TelemetryControllerTests::lapListFollowsDriverA()
{
    RaceDir race;
    race.write("session_laptimes.json", R"({
        "drv":["HAM","HAM","VER"],"lap":[3,4,3],"time":[90,91,92],"s1":[29,30,31],"s2":[36,36,36],"s3":[25,25,25],
        "del":[false,false,false],"pin":["None","None","None"],"pout":[null,null,null]
    })");
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);

    controller.select(QStringLiteral("VER"), QStringLiteral("HAM"), 4); // VER has no lap 4
    QCOMPARE(controller.laps(), QVariantList{3});
    QCOMPARE(controller.lap(), 3);
    QTRY_COMPARE(controller.state(), State::Ready);

    controller.select(QStringLiteral("XXX"), QStringLiteral("HAM"), 3); // unknown driver: ignored
    QCOMPARE(controller.driverA(), QStringLiteral("VER"));
}

void TelemetryControllerTests::raceErrorSetsRaceErrorState()
{
    QTemporaryDir empty;
    TelemetryController controller(std::filesystem::path(empty.path().toStdWString()) / "missing");
    QTRY_COMPARE(controller.state(), State::RaceError);
    QVERIFY(controller.errorText().contains(QStringLiteral("code: ")));
    QVERIFY(controller.errorText().contains(QStringLiteral("data/README.md")));
    QVERIFY(controller.drivers().isEmpty());
}

void TelemetryControllerTests::shutdownDropsLaterResults()
{
    RaceDir race;
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);
    QSignalSpy views(&controller, &TelemetryController::viewChanged);

    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 4);
    const auto cleared = views.count(); // selection clears the view synchronously
    controller.shutdown();
    controller.shutdown();
    QCOMPARE(controller.state(), State::Closed);

    QCoreApplication::processEvents();
    QTest::qWait(50);
    QCOMPARE(views.count(), cleared);
    QVERIFY(controller.timingRows().isEmpty());
    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 3); // ignored after shutdown
    QCOMPARE(controller.state(), State::Closed);
}

// Local data only, like telemetry's local_smoke suite: set F1_TELEMETRY_RACE_ROOT to the British GP Race directory.
// Expected values are the CLI context for HAM minus VER lap 3 (assistant::build_comparison_context).
void TelemetryControllerTests::localRaceMatchesCliContext()
{
    const auto root = qEnvironmentVariable("F1_TELEMETRY_RACE_ROOT");
    if (root.isEmpty())
    {
        QSKIP("F1_TELEMETRY_RACE_ROOT is not set");
    }
    TelemetryController controller(std::filesystem::path(root.toStdWString()));
    QTRY_COMPARE_WITH_TIMEOUT(controller.state(), State::Ready, 20000);
    QCOMPARE(controller.driverA(), QStringLiteral("HAM"));
    QCOMPARE(controller.driverB(), QStringLiteral("VER"));
    QCOMPARE(controller.lap(), 3);

    const auto timing = controller.timingRows();
    QCOMPARE(timing.size(), 4);
    const QStringList expected_a{"1:31.716", "29.287", "37.133", "25.296"};
    const QStringList expected_b{"1:32.200", "29.672", "37.216", "25.312"};
    const QStringList expected_delta{"-0.484", "-0.385", "-0.083", "-0.016"};
    const QStringList expected_gap{"0.484", "0.385", "0.083", "0.016"};
    for (qsizetype i = 0; i < 4; ++i)
    {
        QCOMPARE(row(timing, i).value(QStringLiteral("a")).toString(), expected_a.at(i));
        QCOMPARE(row(timing, i).value(QStringLiteral("b")).toString(), expected_b.at(i));
        QCOMPARE(row(timing, i).value(QStringLiteral("delta")).toString(), expected_delta.at(i));
        QCOMPARE(row(timing, i).value(QStringLiteral("sign")).toInt(), -1);
        QCOMPARE(row(timing, i).value(QStringLiteral("gap")).toString(), expected_gap.at(i));
    }

    const auto summary = controller.summaryRows();
    const QStringList summary_a{"310.0 km/h", "71.6 %", "15.7 %", "100.0 %"};
    const QStringList summary_b{"298.0 km/h", "70.7 %", "15.6 %", "100.0 %"};
    for (qsizetype i = 0; i < 4; ++i)
    {
        QCOMPARE(row(summary, i).value(QStringLiteral("a")).toString(), summary_a.at(i));
        QCOMPARE(row(summary, i).value(QStringLiteral("b")).toString(), summary_b.at(i));
    }
    QVERIFY(controller.warnings().isEmpty());              // both laps: clean timing, full coverage, no diagnostics
    QVERIFY(controller.lapDistance().toDouble() > 5000.0); // Silverstone is about 5.9 km

    // STATES.md: HAM's lap 3 sets the sector boundaries at about 1,815 m and 4,230 m; rain on laps 18-38 and 44-45.
    const auto boundaries = controller.sectorBar().toMap().value(QStringLiteral("boundaries")).toList();
    QCOMPARE(boundaries.size(), 2);
    qInfo() << "sector boundaries:" << boundaries.at(0).toDouble() << boundaries.at(1).toDouble();
    QVERIFY(std::abs(boundaries.at(0).toDouble() - 1815.0) < 15.0);
    QVERIFY(std::abs(boundaries.at(1).toDouble() - 4230.0) < 15.0);
    QVERIFY(controller.unavailableDrivers().isEmpty());
    QVERIFY(controller.trackOutline().size() > 100);
    QCOMPARE(controller.sectorTicks().size(), 2);
    QVERIFY(!controller.positionAt(QStringLiteral("VER"), 1000.0).isNull());
    QStringList rain_laps;
    for (const auto& lap_row : controller.lapRows())
    {
        for (const auto& event : lap_row.toMap().value(QStringLiteral("events")).toList())
        {
            if (event.toMap().value(QStringLiteral("kind")).toString() == QStringLiteral("Rain"))
            {
                rain_laps << lap_row.toMap().value(QStringLiteral("lap")).toString();
            }
        }
    }
    QCOMPARE(rain_laps.size(), 23);
    QCOMPARE(rain_laps.first(), QStringLiteral("18"));
    QCOMPARE(rain_laps.last(), QStringLiteral("45"));

    // The opening lap is not clean timing for either driver, so it feeds the warning badge.
    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 1);
    QTRY_COMPARE_WITH_TIMEOUT(controller.state(), State::Ready, 20000);
    qInfo().noquote() << "lap 1 warnings:" << controller.warnings().join(QStringLiteral(" | "));
    QVERIFY(!controller.warnings().isEmpty());
}

void TelemetryControllerTests::soloSelectionShowsDriverAOnly()
{
    RaceDir race;
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(!controller.solo());
    QSignalSpy comparisons(&controller, &TelemetryController::comparisonChanged);

    controller.select(QStringLiteral("HAM"), QString(), 4);
    QVERIFY(controller.solo());
    QCOMPARE(controller.driverB(), QString());
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(!controller.bMissingTelemetry());

    const auto timing = controller.timingRows();
    QCOMPARE(row(timing, 0).value(QStringLiteral("a")).toString(), QStringLiteral("1:31.000"));
    QVERIFY(row(timing, 0).value(QStringLiteral("b")).isNull());
    QVERIFY(row(timing, 0).value(QStringLiteral("delta")).isNull());
    QVERIFY(row(timing, 0).value(QStringLiteral("gap")).isNull());
    QCOMPARE(row(timing, 0).value(QStringLiteral("sign")).toInt(), 0);
    QVERIFY(row(controller.summaryRows(), 0).value(QStringLiteral("b")).isNull());
    const auto speed = controller.speedSeries().value<ChartSeries>();
    QVERIFY(speed.a && !speed.b);

    // The lap list: A's laps, no deltas.
    const auto laps = controller.lapRows();
    QCOMPARE(laps.size(), 2);
    QCOMPARE(row(laps, 0).value(QStringLiteral("lap")).toInt(), 3);
    QVERIFY(row(laps, 0).value(QStringLiteral("delta")).isNull());

    QCOMPARE(comparisons.count(), 2);
    const auto loading = comparisons.at(0).at(0).value<ComparisonContext>();
    QCOMPARE(loading.key, QStringLiteral("HAM||4"));
    QVERIFY(loading.mode == f1_pulse::assistant::ContextMode::Solo);
    const auto context = comparisons.at(1).at(0).value<ComparisonContext>();
    QVERIFY(context.doc);
    QCOMPARE(context.label, QStringLiteral("HAM · Lap 4"));
    QVERIFY(context.mode == f1_pulse::assistant::ContextMode::Solo);
    QVERIFY(context.doc->text.find("driver: HAM") != std::string::npos);
    QVERIFY(context.doc->text.find("VER") == std::string::npos);

    // Back to a pair.
    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 3);
    QVERIFY(!controller.solo());
    QTRY_COMPARE(controller.state(), State::Ready);
    QCOMPARE(row(controller.timingRows(), 0).value(QStringLiteral("b")).toString(), QStringLiteral("1:32.000"));
}

void TelemetryControllerTests::lapRowsCarryEventsDeltaAndWarnings()
{
    RaceDir race;
    // HAM's lap 4 is deleted; VER pits in on lap 4; lap 1 is the start; rain on lap 3.
    race.write("session_laptimes.json", R"({
        "drv":["HAM","HAM","HAM","VER","VER","VER"],"lap":[1,3,4,1,3,4],"time":[100,90,91,101,92,93],
        "s1":[35,29,30,35,31,31],"s2":[40,36,36,40,36,37],"s3":[25,25,25,26,25,25],
        "del":[false,false,true,false,false,false],"pin":["None","None","None","None","None",3600.5],
        "pout":[null,null,null,null,null,null],"wR":[false,true,false,false,true,false]
    })");
    race.write("HAM/laptimes.json", R"({
        "drv":["HAM","HAM","HAM"],"lap":[1,3,4],"time":[100,90,91],"s1":[35,29,30],"s2":[40,36,36],"s3":[25,25,25],
        "del":[false,false,true],"pin":["None","None","None"],"pout":[null,null,null]
    })");
    race.write("VER/laptimes.json", R"({
        "drv":["VER","VER","VER"],"lap":[1,3,4],"time":[101,92,93],"s1":[35,31,31],"s2":[40,36,37],"s3":[26,25,25],
        "del":[false,false,false],"pin":["None","None",3600.5],"pout":[null,null,null]
    })");
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);
    QCOMPARE(controller.lap(), 3);

    const auto laps = controller.lapRows();
    QCOMPARE(laps.size(), 3);
    const auto kinds = [](const QVariantMap& lap_row)
    {
        QStringList result;
        for (const auto& event : lap_row.value(QStringLiteral("events")).toList())
        {
            const auto map = event.toMap();
            const auto driver = map.value(QStringLiteral("driver"));
            result << map.value(QStringLiteral("kind")).toString() + QLatin1Char(':') +
                          (driver.isNull() ? QStringLiteral("ALL") : driver.toString());
        }
        return result;
    };
    QCOMPARE(row(laps, 0).value(QStringLiteral("lap")).toInt(), 1);
    QCOMPARE(kinds(row(laps, 0)), QStringList{QStringLiteral("Start:ALL")});
    QCOMPARE(row(laps, 0).value(QStringLiteral("delta")).toString(), QStringLiteral("-1.000"));
    QCOMPARE(row(laps, 0).value(QStringLiteral("sign")).toInt(), -1);
    // A clean lap has zero warnings, a known value: 0, not null.
    QCOMPARE(row(laps, 0).value(QStringLiteral("warnings")), QVariant(0));

    QCOMPARE(kinds(row(laps, 1)), QStringList{QStringLiteral("Rain:ALL")});
    QCOMPARE(row(laps, 1).value(QStringLiteral("delta")).toString(), QStringLiteral("-2.000"));

    // The pit lap: no delta, the event names its driver; HAM's deleted time is one warning from the shared table.
    QCOMPARE(kinds(row(laps, 2)), QStringList{QStringLiteral("PitIn:VER")});
    QVERIFY(row(laps, 2).value(QStringLiteral("delta")).isNull());
    QCOMPARE(row(laps, 2).value(QStringLiteral("sign")).toInt(), 0);
    QCOMPARE(row(laps, 2).value(QStringLiteral("warnings")).toInt(), 1);

    // The selected lap carries the full warning count of the loaded view.
    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 4);
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(controller.warnings().size() > 1);
    QCOMPARE(row(controller.lapRows(), 2).value(QStringLiteral("warnings")).toInt(), controller.warnings().size());

    // Solo: A's events only, race-wide events stay.
    controller.select(QStringLiteral("VER"), QString(), 4);
    QTRY_COMPARE(controller.state(), State::Ready);
    QCOMPARE(kinds(row(controller.lapRows(), 2)), QStringList{QStringLiteral("PitIn:VER")});
    controller.select(QStringLiteral("HAM"), QString(), 4);
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(kinds(row(controller.lapRows(), 2)).isEmpty());
    QCOMPARE(kinds(row(controller.lapRows(), 0)), QStringList{QStringLiteral("Start:ALL")});
}

void TelemetryControllerTests::sectorBarMatchesTheTimingRows()
{
    RaceDir race;
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(controller.sectorBar().isNull()); // the short trace never reaches S1: no boundaries, no bar

    race.write("HAM/3_tel.json", rich_trace);
    race.write("VER/3_tel.json", rich_trace);
    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 4);
    QTRY_COMPARE(controller.state(), State::Ready);
    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 3);
    QTRY_COMPARE(controller.state(), State::Ready);

    const auto bar = controller.sectorBar().toMap();
    QCOMPARE(bar.value(QStringLiteral("boundaries")).toList(), (QVariantList{1800.0, 4200.0}));
    const auto sectors = bar.value(QStringLiteral("sectors")).toList();
    QCOMPARE(sectors.size(), 3);
    const auto timing = controller.timingRows();
    for (qsizetype i = 0; i < 3; ++i)
    {
        const auto sector = sectors.at(i).toMap();
        QCOMPARE(sector.value(QStringLiteral("label")).toString(), QStringLiteral("S%1").arg(i + 1));
        QCOMPARE(sector.value(QStringLiteral("text")).toString(),
                 row(timing, i + 1).value(QStringLiteral("delta")).toString());
        QCOMPARE(sector.value(QStringLiteral("sign")).toInt(),
                 row(timing, i + 1).value(QStringLiteral("sign")).toInt());
    }
    QCOMPARE(sectors.at(0).toMap().value(QStringLiteral("value")).toDouble(), -2.0);

    // Solo: A's sector times.
    controller.select(QStringLiteral("HAM"), QString(), 3);
    QTRY_COMPARE(controller.state(), State::Ready);
    const auto solo = controller.sectorBar().toMap().value(QStringLiteral("sectors")).toList();
    QCOMPARE(solo.at(0).toMap().value(QStringLiteral("text")).toString(),
             row(controller.timingRows(), 1).value(QStringLiteral("a")).toString());
    QCOMPARE(solo.at(1).toMap().value(QStringLiteral("value")).toDouble(), 36.0);
    QCOMPARE(solo.at(1).toMap().value(QStringLiteral("sign")).toInt(), 0);

    // Gap spans: every rich sample is more than 50 m from the next; the short trace has none.
    const auto gaps = controller.gapSpans().toMap();
    const auto a_gaps = gaps.value(QStringLiteral("a")).toList();
    QCOMPARE(a_gaps.size(), 3);
    QCOMPARE(a_gaps.at(0).toMap().value(QStringLiteral("start")).toDouble(), 0.0);
    QCOMPARE(a_gaps.at(0).toMap().value(QStringLiteral("end")).toDouble(), 1800.0);
    QVERIFY(gaps.value(QStringLiteral("b")).toList().isEmpty());
    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 4);
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(controller.gapSpans().toMap().value(QStringLiteral("a")).toList().isEmpty());
}

// E3 / S18B
void TelemetryControllerTests::driverBWithoutTraceLooksSolo()
{
    RaceDir race;
    // VER's lap 3 time is deleted; VER pits in on lap 4, the lap whose trace is missing.
    race.write("session_laptimes.json", R"({
        "drv":["HAM","HAM","VER","VER"],"lap":[3,4,3,4],"time":[90,91,92,93],
        "s1":[29,30,31,31],"s2":[36,36,36,37],"s3":[25,25,25,25],
        "del":[false,false,true,false],"pin":["None","None","None",3600.5],"pout":[null,null,null,null]
    })");
    QVERIFY(QFile::remove(QString::fromStdWString((race.root() / "VER" / "4_tel.json").wstring())));
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(!controller.bMissingTelemetry());
    QSignalSpy comparisons(&controller, &TelemetryController::comparisonChanged);

    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 4);
    const auto loading_rows = controller.lapRows(); // built before the lap loads
    QCOMPARE(controller.state(), State::LoadingLap);
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(controller.bMissingTelemetry());
    QVERIFY(!controller.solo());
    QCOMPARE(controller.driverB(), QStringLiteral("VER"));
    QVERIFY(row(controller.timingRows(), 0).value(QStringLiteral("b")).isNull());
    QVERIFY(!controller.speedSeries().value<ChartSeries>().b);
    QCOMPARE(controller.warnings().first(),
             QStringLiteral("VER has no telemetry on lap 4. Showing HAM only. Pick another lap to compare."));
    const auto context = comparisons.last().at(0).value<ComparisonContext>();
    QVERIFY(context.doc);
    QVERIFY(context.mode == f1_pulse::assistant::ContextMode::Solo);
    QCOMPARE(context.key, QStringLiteral("HAM|VER|4"));

    // Only the selected lap's row hides B; the other rows keep B's delta, events and table warnings.
    const auto event_drivers = [](const QVariantMap& lap_row)
    {
        QStringList result;
        for (const auto& event : lap_row.value(QStringLiteral("events")).toList())
        {
            result << event.toMap().value(QStringLiteral("driver")).toString();
        }
        return result;
    };
    const auto rows = controller.lapRows();
    QCOMPARE(rows.size(), 2);
    const auto selected = row(rows, 1); // lap 4: VER has no trace
    QCOMPARE(selected.value(QStringLiteral("lap")).toInt(), 4);
    QVERIFY(selected.value(QStringLiteral("delta")).isNull());
    QCOMPARE(selected.value(QStringLiteral("sign")).toInt(), 0);
    QVERIFY(!event_drivers(selected).contains(QStringLiteral("VER"))); // VER's pit-in is hidden here
    QCOMPARE(selected.value(QStringLiteral("warnings")), QVariant(static_cast<int>(controller.warnings().size())));
    const auto other = row(rows, 0); // lap 3: from the timing data, B included
    QCOMPARE(other.value(QStringLiteral("delta")).toString(), QStringLiteral("-2.000"));
    QCOMPARE(other.value(QStringLiteral("warnings")), QVariant(1)); // VER's deleted lap 3
    // Every row has the same keys, and the other rows are the same while loading and once loaded.
    for (const auto& lap_row : rows)
    {
        QCOMPARE(lap_row.toMap().keys(), row(loading_rows, 0).keys());
    }
    QCOMPARE(row(loading_rows, 0), other);

    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 3);
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(!controller.bMissingTelemetry());
    const auto pair_rows = controller.lapRows();
    QCOMPARE(row(pair_rows, 0).value(QStringLiteral("delta")).toString(), QStringLiteral("-2.000"));
    QVERIFY(event_drivers(row(pair_rows, 1)).contains(QStringLiteral("VER")));
}

void TelemetryControllerTests::trackOutlineAndPositionsAreNormalised()
{
    RaceDir race;
    race.write("HAM/3_tel.json", rich_trace);
    race.write("VER/3_tel.json", R"({"tel":{"time":[0,29,65,90],"distance":[0,1800,4200,5800],
        "speed":[300,310,305,290],"throttle":[100,60,100,90],"brake":[0,1,0,0],
        "x":[500,1000,1000,0],"y":[0,0,500,500]}})");
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);

    // 1,000 x 500 scales by 1,000; the shorter axis is centred: y = 0.25 ... 0.75. The frame is a screen frame, y
    // pointing down: source y is flipped once here, so the circuit is not drawn mirrored.
    const auto outline = controller.trackOutline();
    QCOMPARE(outline.size(), 4);
    QVERIFY(near(point(outline.at(0)), {0.0, 0.75})); // source (0, 0): bottom left
    QVERIFY(near(point(outline.at(2)), {1.0, 0.25})); // source (1000, 500): top right

    const auto ticks = controller.sectorTicks();
    QCOMPARE(ticks.size(), 2);
    QVERIFY(near(point(ticks.at(0)), {1.0, 0.75}));
    QVERIFY(near(point(ticks.at(1)), {1.0, 0.25}));
    // At 1,800 m the track turns from +x to +y in the source; on screen +y is up, so the angle is negated.
    const double source_angle = std::atan2(500.0 / 2400.0, 1000.0 / 1800.0);
    QVERIFY(std::abs(ticks.at(0).toMap().value(QStringLiteral("angle")).toDouble() + source_angle) < 1e-6);

    // positionAt: inclusive at both ends of the lap, the end samples up to 50 m beyond them, per driver, in A's
    // frame.
    QVERIFY(near(point(controller.positionAt(QStringLiteral("HAM"), 0.0)), {0.0, 0.75}));
    QVERIFY(near(point(controller.positionAt(QStringLiteral("HAM"), 5800.0)), {0.0, 0.25}));
    QVERIFY(near(point(controller.positionAt(QStringLiteral("HAM"), 900.0)), {0.5, 0.75}));
    // One known point maps to the same spot through the outline and positionAt: source (1000, 500) at 4,200 m.
    QVERIFY(near(point(controller.positionAt(QStringLiteral("HAM"), 4200.0)), point(outline.at(2))));
    QVERIFY(near(point(controller.positionAt(QStringLiteral("HAM"), -0.1)), {0.0, 0.75}));
    QVERIFY(controller.positionAt(QStringLiteral("HAM"), -50.1).isNull());
    QVERIFY(near(point(controller.positionAt(QStringLiteral("HAM"), 5800.1)), {0.0, 0.25}));
    QVERIFY(near(point(controller.positionAt(QStringLiteral("VER"), 0.0)), {0.5, 0.75}));
    QVERIFY(controller.positionAt(QStringLiteral("XXX"), 0.0).isNull());

    // The short trace has no positions: no outline, no ticks, no points.
    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 4);
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(controller.trackOutline().isEmpty());
    QVERIFY(controller.sectorTicks().isEmpty());
    QVERIFY(controller.positionAt(QStringLiteral("HAM"), 0.0).isNull());

    // Solo: B has no position.
    race.write("HAM/4_tel.json", rich_trace);
    controller.select(QStringLiteral("HAM"), QString(), 3);
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(!controller.positionAt(QStringLiteral("HAM"), 0.0).isNull());
    QVERIFY(controller.positionAt(QStringLiteral("VER"), 0.0).isNull());
}

// Owner check, 2024 British GP lap 52: VER's samples end at 5,807 m, HAM's at 5,819 m. With the cursor between the
// two, the map still draws VER's dot, at VER's last sample; the chart readouts keep showing "—" there. The hold
// reaches 50 m beyond either end of a trace: further out the car was not recorded there, and its dot is hidden.
void TelemetryControllerTests::positionHoldsTheEndSamplesWithin50Metres()
{
    RaceDir race;
    race.write("HAM/3_tel.json", rich_trace); // ends at 5,800 m
    race.write("VER/3_tel.json", R"({"tel":{"time":[0,29,65,89],"distance":[20,1800,4200,5700],
        "speed":[300,310,305,290],"throttle":[100,60,100,90],"brake":[0,1,0,0],
        "x":[500,1000,1000,200],"y":[0,0,500,500]}})");
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);

    // In HAM's 1,000-wide frame, y flipped: VER's first sample is source (500, 0), its last (200, 500).
    const QPointF ver_first{0.5, 0.75};
    const QPointF ver_last{0.2, 0.25};
    QVERIFY(near(point(controller.positionAt(QStringLiteral("HAM"), 5800.0)), {0.0, 0.25}));

    // Near the end: up to 50 m past the last sample, the dot stays there.
    QVERIFY(near(point(controller.positionAt(QStringLiteral("VER"), 5700.0)), ver_last));
    QVERIFY(near(point(controller.positionAt(QStringLiteral("VER"), 5730.0)), ver_last));
    QVERIFY(near(point(controller.positionAt(QStringLiteral("VER"), 5750.0)), ver_last));
    // Far past the end: no position.
    QVERIFY(controller.positionAt(QStringLiteral("VER"), 5750.1).isNull());
    QVERIFY(controller.positionAt(QStringLiteral("VER"), 5800.0).isNull());

    // Near the start: up to 50 m before the first sample, the dot stays there.
    QVERIFY(near(point(controller.positionAt(QStringLiteral("VER"), 20.0)), ver_first));
    QVERIFY(near(point(controller.positionAt(QStringLiteral("VER"), 0.0)), ver_first));
    QVERIFY(near(point(controller.positionAt(QStringLiteral("VER"), -30.0)), ver_first));
    // Far before the start: no position.
    QVERIFY(controller.positionAt(QStringLiteral("VER"), -30.1).isNull());
    QVERIFY(controller.positionAt(QStringLiteral("VER"), -100.0).isNull());

    // A non-number has no position.
    QVERIFY(controller.positionAt(QStringLiteral("VER"), std::nan("")).isNull());
}

// E2 / S03
void TelemetryControllerTests::unavailableDriverIsListedWithItsReason()
{
    RaceDir race;
    race.write("VER/laptimes.json", "{");
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);

    QCOMPARE(controller.drivers(), (QStringList{QStringLiteral("HAM"), QStringLiteral("VER")}));
    const auto unavailable = controller.unavailableDrivers();
    QCOMPARE(unavailable.size(), 1);
    QCOMPARE(row(unavailable, 0).value(QStringLiteral("code")).toString(), QStringLiteral("VER"));
    QCOMPARE(row(unavailable, 0).value(QStringLiteral("reason")).toString(),
             QStringLiteral("data unreadable (InvalidJson)"));

    // The default selection avoids it: HAM alone.
    QCOMPARE(controller.driverA(), QStringLiteral("HAM"));
    QVERIFY(controller.solo());
    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 3); // ignored, like an unknown driver
    QVERIFY(controller.solo());
    controller.select(QStringLiteral("VER"), QString(), 3);
    QCOMPARE(controller.driverA(), QStringLiteral("HAM"));
}

void TelemetryControllerTests::driverNamesComeFromTheDriverList()
{
    RaceDir race;
    TelemetryController controller(race.root());
    QVERIFY(controller.driverNames().isEmpty()); // nothing before the race loads
    QSignalSpy race_changed(&controller, &TelemetryController::raceChanged);
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(race_changed.count() >= 1);

    // HAM has a surname in drivers.json; VER has none, so it has no entry (the list shows the code alone).
    const auto names = controller.driverNames();
    QCOMPARE(names.value(QStringLiteral("HAM")).toString(), QStringLiteral("Hamilton"));
    QVERIFY(!names.contains(QStringLiteral("VER")));
    QCOMPARE(names.size(), 1);
}

void TelemetryControllerTests::lapDistanceIsNullWhenNoSeriesHasSamples()
{
    // Distances, but no speed, throttle or brake value: every chart series drops all its samples.
    RaceDir race;
    for (const auto* file : {"HAM/4_tel.json", "VER/4_tel.json"})
    {
        race.write(file, R"({"tel":{"time":[0,0.5,1],"distance":[0,20,40],"speed":[null,null,null],
            "throttle":[null,null,null],"brake":[null,null,null]}})");
    }
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);
    QCOMPARE(controller.lapDistance(), QVariant(40.0));

    controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 4);
    QTRY_COMPARE(controller.lap(), 4);
    QTRY_COMPARE(controller.state(), State::Ready);
    QVERIFY(controller.lapDistance().isNull()); // a loaded view with no charted distance: unknown, not 0
}

void TelemetryControllerTests::finalLapCarriesAFinishEvent()
{
    const auto kinds = [](const QVariantMap& lap_row)
    {
        QStringList result;
        for (const auto& event : lap_row.value(QStringLiteral("events")).toList())
        {
            const auto map = event.toMap();
            const auto driver = map.value(QStringLiteral("driver"));
            result << map.value(QStringLiteral("kind")).toString() + QLatin1Char(':') +
                          (driver.isNull() ? QStringLiteral("ALL") : driver.toString());
        }
        return result;
    };
    RaceDir race;
    // The race is 4 laps long and VER pits in on the last one: Finish is race-wide and comes before pit events.
    race.write("session_info.json", R"({
        "t0_date":"2024-07-07T13:04:57.029000","total_laps":4,
        "session_info":{"Meeting":{"Name":"British Grand Prix"},"Type":"Race","Name":"Race"}
    })");
    race.write("session_laptimes.json", R"({
        "drv":["HAM","HAM","VER","VER"],"lap":[3,4,3,4],"time":[90,91,92,93],
        "s1":[29,30,31,31],"s2":[36,36,36,37],"s3":[25,25,25,25],
        "del":[false,false,false,false],"pin":["None","None","None",3600.5],"pout":[null,null,null,null]
    })");
    {
        TelemetryController controller(race.root());
        QTRY_COMPARE(controller.state(), State::Ready);
        const auto laps = controller.lapRows();
        QCOMPARE(laps.size(), 2);
        QVERIFY(kinds(row(laps, 0)).isEmpty());
        QCOMPARE(kinds(row(laps, 1)), (QStringList{QStringLiteral("Finish:ALL"), QStringLiteral("PitIn:VER")}));
    }

    // Without a race length there is no final lap to mark.
    race.write("session_info.json", R"({
        "t0_date":"2024-07-07T13:04:57.029000",
        "session_info":{"Meeting":{"Name":"British Grand Prix"},"Type":"Race","Name":"Race"}
    })");
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);
    QCOMPARE(kinds(row(controller.lapRows(), 1)), QStringList{QStringLiteral("PitIn:VER")});
}

// S18B: the warnings tooltip lists each driver's warnings under the driver, in words rather than code names.
void TelemetryControllerTests::warningGroupsAreReadableAndByDriver()
{
    const auto groups_of = [](const TelemetryController& controller)
    {
        QList<std::pair<QString, QStringList>> result;
        for (const auto& group : controller.warningGroups())
        {
            const auto map = group.toMap();
            result.append(
                {map.value(QStringLiteral("driver")).toString(), map.value(QStringLiteral("items")).toStringList()});
        }
        return result;
    };
    const QRegularExpression code_name(QStringLiteral("[a-z][A-Z]")); // SamplingGap, InsufficientCoverage, ...

    RaceDir race;
    // HAM's lap 3 is deleted; the short test trace covers little of either lap.
    race.write("session_laptimes.json", R"({
        "drv":["HAM","HAM","VER","VER"],"lap":[3,4,3,4],"time":[90,91,92,93],
        "s1":[29,30,31,31],"s2":[36,36,36,37],"s3":[25,25,25,25],
        "del":[true,false,false,false],"pin":["None","None","None","None"],"pout":[null,null,null,null]
    })");
    QVERIFY(QFile::remove(QString::fromStdWString((race.root() / "VER" / "4_tel.json").wstring())));
    {
        TelemetryController controller(race.root());
        QTRY_COMPARE(controller.state(), State::Ready);
        const auto groups = groups_of(controller);
        QCOMPARE(groups.size(), 2);
        QCOMPARE(groups.at(0).first, QStringLiteral("HAM")); // driver A first
        QCOMPARE(groups.at(1).first, QStringLiteral("VER"));
        QVERIFY(groups.at(0).second.contains(QStringLiteral("Lap time not clean (deleted, pit or missing)")));
        qsizetype items = 0;
        for (const auto& [driver, texts] : groups)
        {
            QVERIFY(!texts.isEmpty());
            for (const auto& text : texts)
            {
                QVERIFY2(!text.contains(code_name), qPrintable(text));
                QVERIFY2(!text.startsWith(driver), qPrintable(text)); // the group already names the driver
            }
            items += texts.size();
        }
        QCOMPARE(items, controller.warnings().size()); // the badge counts the same warnings

        // E3: driver B without a trace is one sentence in B's group, after A's.
        controller.select(QStringLiteral("HAM"), QStringLiteral("VER"), 4);
        QTRY_COMPARE(controller.state(), State::Ready);
        QVERIFY(controller.bMissingTelemetry());
        const auto missing = groups_of(controller);
        QCOMPARE(missing.last().first, QStringLiteral("VER"));
        QCOMPARE(missing.last().second,
                 QStringList{QStringLiteral("No telemetry on lap 4. Showing HAM only. Pick another lap to compare.")});
    }
}

// S14 footer: the data revision moved here from the left panel's source line (UI-SPEC §3).
void TelemetryControllerTests::dataRevisionIsTheShortDeclaredSha()
{
    RaceDir race;
    TelemetryController controller(race.root());
    QCOMPARE(controller.dataRevision(), QStringLiteral("d1543a7"));
}

QTEST_GUILESS_MAIN(TelemetryControllerTests)
#include "TelemetryControllerTests.moc"
