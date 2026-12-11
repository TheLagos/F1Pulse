#pragma once

#include "gui/TelemetryController.hpp"

#include <QColor>
#include <QQuickPaintedItem>
#include <QRectF>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include <optional>

class QPainter;

namespace f1_pulse::gui
{
/// One telemetry channel of drivers A and B along the lap distance (TASK-007 §4.3).
///
/// Charts that share `distanceMax` map a distance to the same x, so one `cursorDistance` set from any chart's
/// distanceAt() draws an aligned cursor through all of them. Readouts come from telemetry::value_at().
class TraceChart : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QVariant series READ series WRITE setSeries NOTIFY seriesChanged)
    Q_PROPERTY(Kind kind READ kind WRITE setKind NOTIFY appearanceChanged)
    Q_PROPERTY(QString title MEMBER m_title NOTIFY appearanceChanged)
    Q_PROPERTY(QString driverA MEMBER m_driver_a NOTIFY appearanceChanged)
    Q_PROPERTY(QString driverB MEMBER m_driver_b NOTIFY appearanceChanged)
    Q_PROPERTY(double distanceMax MEMBER m_distance_max NOTIFY appearanceChanged)
    Q_PROPERTY(double cursorDistance MEMBER m_cursor_distance NOTIFY appearanceChanged)
    Q_PROPERTY(bool showAxis MEMBER m_show_axis NOTIFY appearanceChanged)
    Q_PROPERTY(double axisHeight MEMBER m_axis_height NOTIFY appearanceChanged)
    Q_PROPERTY(QColor colorA MEMBER m_color_a NOTIFY appearanceChanged)
    Q_PROPERTY(QColor colorB MEMBER m_color_b NOTIFY appearanceChanged)
    Q_PROPERTY(QColor gridColor MEMBER m_grid_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor textColor MEMBER m_text_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor secondaryTextColor MEMBER m_secondary_text_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor cursorColor MEMBER m_cursor_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor badgeColor MEMBER m_badge_color NOTIFY appearanceChanged)

  public:
    enum class Kind
    {
        Speed,    // linear, auto range, filled
        Throttle, // linear, 0-100 %
        Brake,    // step, 0/1, filled blocks
    };
    Q_ENUM(Kind)

    explicit TraceChart(QQuickItem* parent = nullptr);

    auto series() const -> QVariant;
    void setSeries(const QVariant& series);
    auto kind() const -> Kind;
    void setKind(Kind kind);

    /// Lap distance in metres under item x, or -1 outside the plot area.
    Q_INVOKABLE double distanceAt(double x) const;

    void paint(QPainter* painter) override;

  signals:
    void seriesChanged();
    void appearanceChanged();

  private:
    struct Range
    {
        double low;
        double high;
    };

    auto plotRect() const -> QRectF;
    auto valueRange() const -> Range;
    auto readout(const std::optional<double>& value) const -> QString;
    void paintGrid(QPainter* painter, const QRectF& plot, const Range& range) const;
    void paintSeries(QPainter* painter, const QRectF& plot, const Range& range, const telemetry::DistanceSeries& series,
                     const QColor& color) const;
    void paintCursor(QPainter* painter, const QRectF& plot) const;
    void paintAxis(QPainter* painter, const QRectF& plot) const;

    ChartSeries m_series;
    Kind m_kind{Kind::Speed};
    QString m_title;
    QString m_driver_a;
    QString m_driver_b;
    double m_distance_max{0.0};
    double m_cursor_distance{-1.0};
    bool m_show_axis{false};
    double m_axis_height{26.0};
    QColor m_color_a;
    QColor m_color_b;
    QColor m_grid_color;
    QColor m_text_color;
    QColor m_secondary_text_color;
    QColor m_cursor_color;
    QColor m_badge_color;
};
} // namespace f1_pulse::gui
