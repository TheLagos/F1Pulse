#include "gui/TrackMap.hpp"

#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QVariantMap>
#include <QtTest>

namespace
{
using f1_pulse::gui::TrackMap;

auto point(double x, double y) -> QVariant
{
    return QVariantMap{{QStringLiteral("x"), x}, {QStringLiteral("y"), y}};
}

auto tick(double x, double y, double angle) -> QVariant
{
    return QVariantMap{{QStringLiteral("x"), x}, {QStringLiteral("y"), y}, {QStringLiteral("angle"), angle}};
}

// A square circuit with its two sector boundaries on the right side and the top, so the S1-S3 chips are placed.
auto square_outline() -> QVariantList
{
    return {point(0.0, 1.0), point(0.5, 1.0), point(1.0, 1.0), point(1.0, 0.5), point(1.0, 0.0),
            point(0.5, 0.0), point(0.0, 0.0), point(0.0, 0.5), point(0.0, 0.99)};
}

auto square_ticks() -> QVariantList
{
    return {tick(1.0, 0.5, 1.5708), tick(0.5, 0.0, 3.1416)};
}

void paint(TrackMap& map)
{
    QImage image(static_cast<int>(map.width()), static_cast<int>(map.height()), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    map.paint(&painter);
}

class TrackMapTests final : public QObject
{
    Q_OBJECT

  private slots:
    void labelsArePlacedOnceAndNotOnCursorMoves();
};

// Review #1: the S1-S3 chip search depends only on the outline, the ticks, the item size and the font. A cursor move
// only moves the dots, so it repaints without placing the chips again.
void TrackMapTests::labelsArePlacedOnceAndNotOnCursorMoves()
{
    TrackMap map;
    map.setSize({300.0, 200.0});
    map.setOutline(square_outline());
    map.setTicks(square_ticks());
    QCOMPARE(map.labelPlacements(), std::size_t{0});

    paint(map);
    QCOMPARE(map.labelPlacements(), std::size_t{1});

    // Cursor moves, a focused sector and colours: repainted, not placed again.
    for (int i = 0; i < 5; ++i)
    {
        map.setDotA(point(0.1 * i, 1.0));
        map.setDotB(point(0.1 * i, 0.0));
        paint(map);
    }
    map.setProperty("focusedSector", 1);
    map.setProperty("lineColor", QColor(Qt::red));
    paint(map);
    QCOMPARE(map.labelPlacements(), std::size_t{1});

    // Each input of the search places them again, once, on the next paint.
    map.setSize({320.0, 200.0});
    paint(map);
    paint(map);
    QCOMPARE(map.labelPlacements(), std::size_t{2});

    map.setOutline(square_outline());
    paint(map);
    QCOMPARE(map.labelPlacements(), std::size_t{3});

    map.setTicks(square_ticks());
    paint(map);
    QCOMPARE(map.labelPlacements(), std::size_t{4});

    // A new family, not a new point size: a font set in pixels has no point size to change.
    QFont font = QGuiApplication::font();
    const QString family = QStringLiteral("F1Pulse Test Family");
    QVERIFY(font.family() != family);
    font.setFamily(family);
    QGuiApplication::setFont(font);
    paint(map);
    paint(map);
    QCOMPARE(map.labelPlacements(), std::size_t{5});
}
} // namespace

QTEST_MAIN(TrackMapTests)
#include "TrackMapTests.moc"
