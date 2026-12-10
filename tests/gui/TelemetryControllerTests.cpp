#include "gui/TelemetryController.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <filesystem>
#include <string>

namespace
{
using f1_pulse::gui::ChartSeries;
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

    const auto timing = controller.timingRows();
    QCOMPARE(timing.size(), 4);
    QCOMPARE(row(timing, 0).value(QStringLiteral("a")).toString(), QStringLiteral("1:30.000"));
    QCOMPARE(row(timing, 0).value(QStringLiteral("b")).toString(), QStringLiteral("1:32.000"));
    QCOMPARE(row(timing, 0).value(QStringLiteral("delta")).toString(), QStringLiteral("-2.000"));
    QCOMPARE(row(timing, 0).value(QStringLiteral("sign")).toInt(), -1);
    QCOMPARE(row(timing, 2).value(QStringLiteral("delta")).toString(), QStringLiteral("+0.000"));
    QCOMPARE(row(timing, 2).value(QStringLiteral("sign")).toInt(), 0);

    const auto summary = controller.summaryRows();
    QCOMPARE(summary.size(), 4);
    QCOMPARE(row(summary, 0).value(QStringLiteral("a")).toString(), QStringLiteral("310.0 km/h"));

    const auto speed = controller.speedSeries().value<ChartSeries>();
    QVERIFY(speed.a && speed.b);
    QCOMPARE(speed.a->distance_m.size(), std::size_t{3});

    // The chat was cleared on selection, then received the new context.
    QVERIFY(!comparisons.isEmpty());
    const auto last = comparisons.last();
    QVERIFY(last.at(0).toString().contains(QStringLiteral("driver: HAM")));
    QVERIFY(last.at(0).toString().contains(QStringLiteral("driver: VER")));
    QCOMPARE(last.at(1).toString(), QStringLiteral("HAM vs VER · Lap 3"));
}

void TelemetryControllerTests::staleSelectionResultIsDropped()
{
    RaceDir race;
    TelemetryController controller(race.root());
    QTRY_COMPARE(controller.state(), State::Ready);

    QStringList labels;
    QObject::connect(&controller, &TelemetryController::comparisonChanged, this,
                     [&](const QString& context, const QString& label)
                     {
                         if (!context.isEmpty())
                         {
                             labels << label;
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
    QCOMPARE(comparisons.count(), 1);
    QVERIFY(comparisons.at(0).at(0).toString().isEmpty()); // the chat has no context for a failed lap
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

QTEST_GUILESS_MAIN(TelemetryControllerTests)
#include "TelemetryControllerTests.moc"
