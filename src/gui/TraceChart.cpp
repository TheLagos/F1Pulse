#include "gui/TraceChart.hpp"

#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace f1_pulse::gui
{
namespace
{
// Identical horizontal margins in every chart keep the shared cursor aligned.
constexpr double margin_left = 44.0;
constexpr double margin_right = 12.0;
constexpr double margin_top = 22.0;
constexpr double margin_bottom = 4.0;
constexpr double line_width = 1.5;
constexpr double fill_alpha = 0.12;
constexpr int font_pixels = 11;

auto chart_font() -> QFont
{
    QFont font = QGuiApplication::font();
    font.setPixelSize(font_pixels);
    font.setFeature(QFont::Tag("tnum"), 1); // tabular figures
    return font;
}

auto with_alpha(QColor color, double alpha) -> QColor
{
    color.setAlphaF(static_cast<float>(alpha));
    return color;
}

auto lookup_for(TraceChart::Kind kind) -> telemetry::Lookup
{
    return kind == TraceChart::Kind::Brake ? telemetry::Lookup::Step : telemetry::Lookup::Linear;
}
} // namespace

TraceChart::TraceChart(QQuickItem* parent) : QQuickPaintedItem(parent)
{
    setAntialiasing(true);
    connect(this, &TraceChart::appearanceChanged, this, [this] { update(); });
    connect(this, &TraceChart::seriesChanged, this, [this] { update(); });
}

auto TraceChart::series() const -> QVariant
{
    return QVariant::fromValue(m_series);
}

void TraceChart::setSeries(const QVariant& series)
{
    m_series = series.canConvert<ChartSeries>() ? series.value<ChartSeries>() : ChartSeries{};
    emit seriesChanged();
}

auto TraceChart::kind() const -> Kind
{
    return m_kind;
}

void TraceChart::setKind(Kind kind)
{
    if (m_kind != kind)
    {
        m_kind = kind;
        emit appearanceChanged();
    }
}

double TraceChart::distanceAt(double x) const
{
    const auto plot = plotRect();
    if (m_distance_max <= 0.0 || plot.width() <= 0.0 || x < plot.left() || x > plot.right())
    {
        return -1.0;
    }
    return (x - plot.left()) / plot.width() * m_distance_max;
}

auto TraceChart::plotRect() const -> QRectF
{
    const double bottom = m_show_axis ? m_axis_height : margin_bottom;
    return QRectF(margin_left, margin_top, std::max(0.0, width() - margin_left - margin_right),
                  std::max(0.0, height() - margin_top - bottom));
}

auto TraceChart::valueRange() const -> Range
{
    switch (m_kind)
    {
    case Kind::Throttle:
        return {0.0, 100.0};
    case Kind::Brake:
        return {-0.1, 1.1}; // keeps the OFF and ON lines off the plot border
    case Kind::Speed:
        break;
    }
    double low = 0.0;
    double high = 0.0;
    bool any = false;
    for (const auto& series : {m_series.a, m_series.b})
    {
        if (series && !series->value.empty())
        {
            const auto [min, max] = std::ranges::minmax(series->value);
            low = any ? std::min(low, min) : min;
            high = any ? std::max(high, max) : max;
            any = true;
        }
    }
    if (!any)
    {
        return {0.0, 350.0};
    }
    low = std::max(0.0, std::floor(low / 50.0) * 50.0);
    high = std::max(low + 50.0, std::ceil(high / 50.0) * 50.0);
    return {low, high};
}

auto TraceChart::readout(const std::optional<double>& value) const -> QString
{
    if (!value)
    {
        return QStringLiteral("—");
    }
    switch (m_kind)
    {
    case Kind::Speed:
        return QStringLiteral("%1 km/h").arg(std::lround(*value));
    case Kind::Throttle:
        return QStringLiteral("%1%").arg(std::lround(*value));
    case Kind::Brake:
        return *value >= 0.5 ? QStringLiteral("ON") : QStringLiteral("OFF");
    }
    return {};
}

void TraceChart::paint(QPainter* painter)
{
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setFont(chart_font());

    const auto plot = plotRect();
    const auto range = valueRange();
    paintGrid(painter, plot, range);

    painter->setPen(m_secondary_text_color);
    painter->drawText(QRectF(margin_left, 0.0, plot.width(), margin_top), Qt::AlignLeft | Qt::AlignVCenter, m_title);

    if (m_distance_max > 0.0)
    {
        painter->save();
        painter->setClipRect(plot.adjusted(0.0, -line_width, 0.0, line_width));
        if (m_series.b)
        {
            paintSeries(painter, plot, range, *m_series.b, m_color_b);
        }
        if (m_series.a)
        {
            paintSeries(painter, plot, range, *m_series.a, m_color_a);
        }
        painter->restore();
    }
    if (m_show_axis)
    {
        paintAxis(painter, plot);
    }
    paintCursor(painter, plot);
}

void TraceChart::paintGrid(QPainter* painter, const QRectF& plot, const Range& range) const
{
    QPen pen(m_grid_color);
    pen.setWidthF(1.0);
    painter->setPen(pen);

    // Vertical grid every kilometre.
    if (m_distance_max > 0.0)
    {
        for (double km = 1.0; km * 1000.0 < m_distance_max; km += 1.0)
        {
            const double x = plot.left() + km * 1000.0 / m_distance_max * plot.width();
            painter->drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        }
    }

    const auto y_of = [&](double value)
    { return plot.bottom() - (value - range.low) / (range.high - range.low) * plot.height(); };
    std::vector<std::pair<double, QString>> ticks;
    switch (m_kind)
    {
    case Kind::Speed:
    {
        const double step = range.high - range.low > 200.0 ? 100.0 : 50.0;
        for (double value = std::ceil(range.low / step) * step; value <= range.high; value += step)
        {
            ticks.emplace_back(value, QString::number(static_cast<int>(value)));
        }
        break;
    }
    case Kind::Throttle:
        ticks = {{0.0, QStringLiteral("0")}, {50.0, QStringLiteral("50")}, {100.0, QStringLiteral("100")}};
        break;
    case Kind::Brake:
        ticks = {{0.0, QStringLiteral("OFF")}, {1.0, QStringLiteral("ON")}};
        break;
    }
    for (const auto& [value, label] : ticks)
    {
        const double y = y_of(value);
        painter->setPen(pen);
        painter->drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        painter->setPen(m_secondary_text_color);
        painter->drawText(QRectF(0.0, y - 8.0, margin_left - 6.0, 16.0), Qt::AlignRight | Qt::AlignVCenter, label);
    }
}

void TraceChart::paintSeries(QPainter* painter, const QRectF& plot, const Range& range,
                             const telemetry::DistanceSeries& series, const QColor& color) const
{
    const auto& distance = series.distance_m;
    const auto& value = series.value;
    if (distance.empty() || distance.size() != value.size())
    {
        return;
    }
    const auto x_of = [&](double metres) { return plot.left() + metres / m_distance_max * plot.width(); };
    const auto y_of = [&](double v)
    { return plot.bottom() - (v - range.low) / (range.high - range.low) * plot.height(); };

    QPolygonF line;
    line.reserve(static_cast<qsizetype>(distance.size() * 2));
    for (std::size_t i = 0; i < distance.size(); ++i)
    {
        const QPointF point(x_of(distance[i]), y_of(value[i]));
        if (m_kind == Kind::Brake && i > 0)
        {
            line << QPointF(point.x(), line.back().y()); // hold the previous state until this sample
        }
        line << point;
    }

    if (m_kind != Kind::Throttle)
    {
        QPolygonF area = line;
        const double baseline = m_kind == Kind::Brake ? y_of(0.0) : plot.bottom();
        area << QPointF(line.back().x(), baseline) << QPointF(line.front().x(), baseline);
        painter->setPen(Qt::NoPen);
        painter->setBrush(with_alpha(color, fill_alpha));
        painter->drawPolygon(area);
    }

    QPen pen(color);
    pen.setWidthF(line_width);
    pen.setJoinStyle(Qt::RoundJoin);
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);
    painter->drawPolyline(line);
}

void TraceChart::paintCursor(QPainter* painter, const QRectF& plot) const
{
    if (m_distance_max <= 0.0 || m_cursor_distance < 0.0 || m_cursor_distance > m_distance_max)
    {
        return;
    }
    const double x = plot.left() + m_cursor_distance / m_distance_max * plot.width();
    QPen pen(m_cursor_color);
    pen.setWidthF(1.0);
    painter->setPen(pen);
    // Full item height, so the lines of stacked charts join into one cursor.
    painter->drawLine(QPointF(x, 0.0), QPointF(x, m_show_axis ? plot.bottom() : height()));

    // Per-chart readout in the top-right corner: A value, separator, B value, each in its own colour.
    const auto lookup = lookup_for(m_kind);
    const auto value_of = [&](const std::shared_ptr<const telemetry::DistanceSeries>& series)
    { return series ? telemetry::value_at(*series, m_cursor_distance, lookup) : std::nullopt; };
    QString text_a = readout(value_of(m_series.a));
    QString text_b = readout(value_of(m_series.b));
    if (m_kind == Kind::Speed)
    {
        text_a = m_driver_a + QLatin1Char(' ') + text_a;
        text_b = m_driver_b + QLatin1Char(' ') + text_b;
    }
    const QString separator = QStringLiteral(" · ");
    const QFontMetricsF metrics(painter->font());
    const double total =
        metrics.horizontalAdvance(text_a) + metrics.horizontalAdvance(separator) + metrics.horizontalAdvance(text_b);
    double left = plot.right() - total;
    const auto draw = [&](const QString& text, const QColor& color)
    {
        painter->setPen(color);
        painter->drawText(QRectF(left, 0.0, metrics.horizontalAdvance(text) + 1.0, margin_top),
                          Qt::AlignLeft | Qt::AlignVCenter, text);
        left += metrics.horizontalAdvance(text);
    };
    draw(text_a, m_color_a);
    draw(separator, m_secondary_text_color);
    draw(text_b, m_color_b);

    if (m_show_axis)
    {
        const QString badge = QStringLiteral("%1 km").arg(m_cursor_distance / 1000.0, 0, 'f', 2);
        const double badge_width = metrics.horizontalAdvance(badge) + 12.0;
        const double badge_height = metrics.height() + 4.0;
        const double badge_left = std::clamp(x - badge_width / 2.0, 0.0, std::max(0.0, width() - badge_width));
        const QRectF rect(badge_left, plot.bottom() + 3.0, badge_width, badge_height);
        painter->setPen(Qt::NoPen);
        painter->setBrush(m_badge_color);
        painter->drawRoundedRect(rect, 3.0, 3.0);
        painter->setPen(m_text_color);
        painter->drawText(rect, Qt::AlignCenter, badge);
    }
}

void TraceChart::paintAxis(QPainter* painter, const QRectF& plot) const
{
    if (m_distance_max <= 0.0)
    {
        return;
    }
    painter->setPen(m_secondary_text_color);
    const QRectF band(0.0, plot.bottom() + 3.0, width(), m_axis_height - 3.0);
    for (double km = 0.0; km * 1000.0 <= m_distance_max; km += 1.0)
    {
        const double x = plot.left() + km * 1000.0 / m_distance_max * plot.width();
        painter->drawText(QRectF(x - 20.0, band.top(), 40.0, 16.0), Qt::AlignHCenter | Qt::AlignTop,
                          QString::number(static_cast<int>(km)));
    }
    painter->drawText(QRectF(plot.left(), band.top(), plot.width() + margin_right, 16.0), Qt::AlignRight | Qt::AlignTop,
                      QStringLiteral("km"));
}
} // namespace f1_pulse::gui
