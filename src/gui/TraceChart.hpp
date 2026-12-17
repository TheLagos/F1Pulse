#pragma once

#include "gui/ChartGeometry.hpp"
#include "gui/TelemetryController.hpp"

#include <QColor>
#include <QQuickPaintedItem>
#include <QRectF>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include <array>
#include <optional>
#include <vector>

class QPainter;

namespace f1_pulse::gui
{
/// One telemetry channel of drivers A and B along the lap distance (UI-SPEC §6, STATES S02-S07).
///
/// Charts that share `lapDistance` and width map a distance to the same x, so one `cursorDistance` set from any
/// chart's distanceAt() draws an aligned cursor through all of them. Every distance-to-pixel mapping happens here;
/// QML passes the controller's values through unchanged. Readouts come from telemetry::value_at(). The chart that
/// has `sectorBarHeight > 0` also paints the sector bar above its plot; sectorAt() tells which segment was hit.
class TraceChart : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QVariant series READ series WRITE setSeries NOTIFY seriesChanged)
    Q_PROPERTY(Kind kind READ kind WRITE setKind NOTIFY appearanceChanged)
    Q_PROPERTY(QString title MEMBER m_title NOTIFY appearanceChanged)
    Q_PROPERTY(QString hint MEMBER m_hint NOTIFY appearanceChanged)
    Q_PROPERTY(QString driverA MEMBER m_driver_a NOTIFY appearanceChanged)
    Q_PROPERTY(QString driverB MEMBER m_driver_b NOTIFY appearanceChanged)
    /// TelemetryController.lapDistance: metres, or null when unknown (then nothing is plotted).
    Q_PROPERTY(QVariant lapDistance READ lapDistance WRITE setLapDistance NOTIFY appearanceChanged)
    Q_PROPERTY(double cursorDistance MEMBER m_cursor_distance NOTIFY appearanceChanged)
    /// TelemetryController.sectorBar: boundaries for the lines and the focus, sectors for the bar.
    Q_PROPERTY(QVariant sectorBar READ sectorBar WRITE setSectorBar NOTIFY appearanceChanged)
    Q_PROPERTY(int focusedSector MEMBER m_focused_sector NOTIFY appearanceChanged)
    Q_PROPERTY(double sectorBarHeight MEMBER m_sector_bar_height NOTIFY appearanceChanged)
    /// TelemetryController.gapSpans: {a: [{start, end}], b: [...]}.
    Q_PROPERTY(QVariant gapSpans READ gapSpans WRITE setGapSpans NOTIFY appearanceChanged)
    Q_PROPERTY(bool showGapLabels MEMBER m_show_gap_labels NOTIFY appearanceChanged)
    /// The distance under the pointer while it is over the charts, -1 otherwise: only the band it falls in shows its
    /// label; every band keeps its faint tint.
    Q_PROPERTY(double gapHoverDistance MEMBER m_gap_hover_distance NOTIFY appearanceChanged)
    Q_PROPERTY(bool showAxis MEMBER m_show_axis NOTIFY appearanceChanged)
    Q_PROPERTY(double axisHeight MEMBER m_axis_height NOTIFY appearanceChanged)
    Q_PROPERTY(QColor colorA MEMBER m_color_a NOTIFY appearanceChanged)
    Q_PROPERTY(QColor colorB MEMBER m_color_b NOTIFY appearanceChanged)
    Q_PROPERTY(QColor gridColor MEMBER m_grid_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor textColor MEMBER m_text_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor secondaryTextColor MEMBER m_secondary_text_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor cursorColor MEMBER m_cursor_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor raisedColor MEMBER m_raised_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor backgroundColor MEMBER m_background_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor dividerColor MEMBER m_divider_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor focusDimColor MEMBER m_focus_dim_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor gainColor MEMBER m_gain_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor lossColor MEMBER m_loss_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor warningColor MEMBER m_warning_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor warningFillColor MEMBER m_warning_fill_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor warningOutlineColor MEMBER m_warning_outline_color NOTIFY appearanceChanged)
    Q_PROPERTY(double traceFillAlpha MEMBER m_trace_fill_alpha NOTIFY appearanceChanged)
    Q_PROPERTY(double brakeBarAlpha MEMBER m_brake_bar_alpha NOTIFY appearanceChanged)

  public:
    enum class Kind
    {
        Speed,    // linear, auto range, filled
        Throttle, // linear, 0-100 %
        Brake,    // one lane per driver, a bar where the brake is on
    };
    Q_ENUM(Kind)

    explicit TraceChart(QQuickItem* parent = nullptr);

    auto series() const -> QVariant;
    void setSeries(const QVariant& series);
    auto kind() const -> Kind;
    void setKind(Kind kind);
    auto lapDistance() const -> QVariant;
    void setLapDistance(const QVariant& distance);
    auto sectorBar() const -> QVariant;
    void setSectorBar(const QVariant& bar);
    auto gapSpans() const -> QVariant;
    void setGapSpans(const QVariant& spans);

    /// Lap distance in metres under item x, or -1 outside the plot area or without a known lap distance.
    Q_INVOKABLE double distanceAt(double x) const;
    /// The sector bar segment (0-2) at item (x, y), or -1.
    Q_INVOKABLE int sectorAt(double x, double y) const;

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

    struct Sector
    {
        QString label;
        QString text; // empty when missing
        int sign{0};
    };

    auto plotRect() const -> QRectF;
    auto xOf(const QRectF& plot, double metres) const -> double;
    auto valueRange() const -> Range;
    auto readout(const std::optional<double>& value) const -> QString;
    /// [start, end] in metres of sector `index` (0-2), when the boundaries and the lap distance are known.
    auto sectorSpan(int index) const -> std::optional<Interval>;
    auto laneRect(const QRectF& plot, int index) const -> QRectF;
    auto laneCount() const -> int;
    void paintGrid(QPainter* painter, const QRectF& plot, const Range& range) const;
    void paintBoundaries(QPainter* painter, const QRectF& plot) const;
    void paintGapBands(QPainter* painter, const QRectF& plot) const;
    void paintSeries(QPainter* painter, const QRectF& plot, const Range& range, const telemetry::DistanceSeries& series,
                     const std::vector<Interval>& gaps, const QColor& color) const;
    void paintBrakeLanes(QPainter* painter, const QRectF& plot) const;
    void paintFocus(QPainter* painter, const QRectF& plot) const;
    void paintCursor(QPainter* painter, const QRectF& plot, const Range& range) const;
    void paintReadout(QPainter* painter, const QRectF& plot) const;
    void paintAxis(QPainter* painter, const QRectF& plot) const;
    void paintSectorBar(QPainter* painter, const QRectF& plot) const;

    ChartSeries m_series;
    Kind m_kind{Kind::Speed};
    QString m_title;
    QString m_hint;
    QString m_driver_a;
    QString m_driver_b;
    QVariant m_lap_distance;
    double m_distance_max{0.0}; // 0 while the lap distance is unknown
    double m_cursor_distance{-1.0};
    QVariant m_sector_bar;
    std::optional<std::array<double, 2>> m_boundaries;
    std::vector<Sector> m_sectors;
    int m_focused_sector{-1};
    double m_sector_bar_height{0.0};
    QVariant m_gap_spans;
    std::vector<Interval> m_gaps_a;
    std::vector<Interval> m_gaps_b;
    bool m_show_gap_labels{false};
    double m_gap_hover_distance{-1.0};
    bool m_show_axis{false};
    double m_axis_height{22.0};
    QColor m_color_a;
    QColor m_color_b;
    QColor m_grid_color;
    QColor m_text_color;
    QColor m_secondary_text_color;
    QColor m_cursor_color;
    QColor m_raised_color;
    QColor m_background_color;
    QColor m_divider_color;
    QColor m_focus_dim_color;
    QColor m_gain_color;
    QColor m_loss_color;
    QColor m_warning_color;
    QColor m_warning_fill_color;
    QColor m_warning_outline_color;
    double m_trace_fill_alpha{0.12};
    double m_brake_bar_alpha{0.85};
};
} // namespace f1_pulse::gui
