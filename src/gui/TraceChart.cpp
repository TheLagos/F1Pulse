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

namespace f1_pulse::gui
{
namespace
{
// UI-SPEC §6: identical horizontal margins in every chart keep the shared cursor aligned. The chart column's own
// padding (QML) supplies the space to the right.
constexpr double margin_left = 40.0;
constexpr double margin_top = 20.0;    // title and readout above the plot
constexpr double sector_bar_gap = 8.0; // between the sector bar and the title row
constexpr double line_width = 1.5;
constexpr double bridge_width = 2.0;
constexpr double dot_radius = 3.5;
constexpr double lane_gap_fraction = 0.12;
constexpr double segment_gap = 4.0;
constexpr double unfocused_opacity = 0.45;
constexpr int small_pixels = 11;
constexpr int readout_pixels = 12;

auto chart_font(int pixels, int weight = QFont::Normal) -> QFont
{
    QFont font = QGuiApplication::font();
    font.setPixelSize(pixels);
    font.setWeight(static_cast<QFont::Weight>(weight));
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

auto to_intervals(const QVariant& list) -> std::vector<Interval>
{
    std::vector<Interval> intervals;
    for (const auto& entry : list.toList())
    {
        const auto map = entry.toMap();
        bool start_ok = false;
        bool end_ok = false;
        const double start = map.value(QStringLiteral("start")).toDouble(&start_ok);
        const double end = map.value(QStringLiteral("end")).toDouble(&end_ok);
        if (start_ok && end_ok && std::isfinite(start) && std::isfinite(end) && end > start)
        {
            intervals.push_back({start, end});
        }
    }
    return intervals;
}

/// "1.21–1.30 km" for a gap label.
auto km_range(const Interval& span) -> QString
{
    return QStringLiteral("%1–%2 km").arg(span.start_m / 1000.0, 0, 'f', 2).arg(span.end_m / 1000.0, 0, 'f', 2);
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

auto TraceChart::lapDistance() const -> QVariant
{
    return m_lap_distance;
}

void TraceChart::setLapDistance(const QVariant& distance)
{
    m_lap_distance = distance;
    bool ok = false;
    const double metres = distance.isValid() && !distance.isNull() ? distance.toDouble(&ok) : 0.0;
    m_distance_max = ok && std::isfinite(metres) && metres > 0.0 ? metres : 0.0;
    emit appearanceChanged();
}

auto TraceChart::sectorBar() const -> QVariant
{
    return m_sector_bar;
}

void TraceChart::setSectorBar(const QVariant& bar)
{
    m_sector_bar = bar;
    m_boundaries.reset();
    m_sectors.clear();
    const auto map = bar.toMap();
    const auto boundaries = map.value(QStringLiteral("boundaries")).toList();
    if (boundaries.size() == 2)
    {
        m_boundaries = std::array{boundaries[0].toDouble(), boundaries[1].toDouble()};
    }
    for (const auto& entry : map.value(QStringLiteral("sectors")).toList())
    {
        const auto sector = entry.toMap();
        const auto text = sector.value(QStringLiteral("text"));
        m_sectors.push_back({sector.value(QStringLiteral("label")).toString(),
                             text.isNull() ? QString() : text.toString(),
                             sector.value(QStringLiteral("sign")).toInt()});
    }
    emit appearanceChanged();
}

auto TraceChart::gapSpans() const -> QVariant
{
    return m_gap_spans;
}

void TraceChart::setGapSpans(const QVariant& spans)
{
    m_gap_spans = spans;
    const auto map = spans.toMap();
    m_gaps_a = to_intervals(map.value(QStringLiteral("a")));
    m_gaps_b = to_intervals(map.value(QStringLiteral("b")));
    emit appearanceChanged();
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

int TraceChart::sectorAt(double x, double y) const
{
    if (m_sector_bar_height <= 0.0 || y < 0.0 || y > m_sector_bar_height - sector_bar_gap)
    {
        return -1;
    }
    const auto plot = plotRect();
    for (int i = 0; i < 3; ++i)
    {
        const auto span = sectorSpan(i);
        if (span && x >= xOf(plot, span->start_m) && x <= xOf(plot, span->end_m))
        {
            return i;
        }
    }
    return -1;
}

auto TraceChart::plotRect() const -> QRectF
{
    const double top = m_sector_bar_height + margin_top;
    const double bottom = m_show_axis ? m_axis_height : 0.0;
    return QRectF(margin_left, top, std::max(0.0, width() - margin_left), std::max(0.0, height() - top - bottom));
}

auto TraceChart::xOf(const QRectF& plot, double metres) const -> double
{
    return plot.left() + metres / m_distance_max * plot.width();
}

auto TraceChart::sectorSpan(int index) const -> std::optional<Interval>
{
    if (!m_boundaries || m_distance_max <= 0.0 || index < 0 || index > 2)
    {
        return std::nullopt;
    }
    const std::array edges{0.0, (*m_boundaries)[0], (*m_boundaries)[1], m_distance_max};
    const auto start = std::clamp(edges[static_cast<std::size_t>(index)], 0.0, m_distance_max);
    const auto end = std::clamp(edges[static_cast<std::size_t>(index) + 1], 0.0, m_distance_max);
    return end > start ? std::optional<Interval>({start, end}) : std::nullopt;
}

auto TraceChart::laneCount() const -> int
{
    return m_series.b ? 2 : 1;
}

auto TraceChart::laneRect(const QRectF& plot, int index) const -> QRectF
{
    const int count = laneCount();
    const double gap = count > 1 ? plot.height() * lane_gap_fraction : 0.0;
    const double lane = (plot.height() - gap * (count - 1)) / count;
    return QRectF(plot.left(), plot.top() + index * (lane + gap), plot.width(), lane);
}

auto TraceChart::valueRange() const -> Range
{
    if (m_kind == Kind::Throttle)
    {
        return {0.0, 100.0};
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
    const auto plot = plotRect();
    const auto range = valueRange();

    painter->setFont(chart_font(small_pixels));
    paintGrid(painter, plot, range);
    painter->setFont(chart_font(readout_pixels, QFont::DemiBold));
    painter->setPen(m_secondary_text_color);
    painter->drawText(QRectF(margin_left, m_sector_bar_height, plot.width(), margin_top),
                      Qt::AlignLeft | Qt::AlignVCenter, m_title);

    if (m_distance_max > 0.0)
    {
        paintBoundaries(painter, plot);
        paintGapBands(painter, plot);
        painter->save();
        painter->setClipRect(plot.adjusted(0.0, -line_width, 0.0, line_width));
        if (m_kind == Kind::Brake)
        {
            paintBrakeLanes(painter, plot);
        }
        else
        {
            if (m_series.b)
            {
                paintSeries(painter, plot, range, *m_series.b, m_gaps_b, m_color_b);
            }
            if (m_series.a)
            {
                paintSeries(painter, plot, range, *m_series.a, m_gaps_a, m_color_a);
            }
        }
        painter->restore();
        paintFocus(painter, plot);
        if (m_show_axis)
        {
            paintAxis(painter, plot);
        }
        paintCursor(painter, plot, range);
        if (m_sector_bar_height > 0.0)
        {
            paintSectorBar(painter, plot);
        }
    }
    paintReadout(painter, plot);
}

void TraceChart::paintGrid(QPainter* painter, const QRectF& plot, const Range& range) const
{
    QPen pen(m_grid_color);
    pen.setWidthF(1.0);
    painter->setPen(pen);

    // Vertical grid every kilometre, on every chart.
    if (m_distance_max > 0.0)
    {
        for (double km = 1.0; km * 1000.0 < m_distance_max; km += 1.0)
        {
            const double x = xOf(plot, km * 1000.0);
            painter->drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        }
    }

    if (m_kind == Kind::Brake)
    {
        // Lane labels instead of value ticks: the driver codes, centred on their lanes.
        painter->setFont(chart_font(small_pixels, QFont::Bold));
        const std::array<std::pair<QString, QColor>, 2> lanes{{{m_driver_a, m_color_a}, {m_driver_b, m_color_b}}};
        for (int i = 0; i < laneCount(); ++i)
        {
            const auto lane = laneRect(plot, i);
            painter->setPen(lanes[static_cast<std::size_t>(i)].second);
            painter->drawText(QRectF(0.0, lane.top(), margin_left - 6.0, lane.height()),
                              Qt::AlignRight | Qt::AlignVCenter, lanes[static_cast<std::size_t>(i)].first);
        }
        return;
    }

    const auto y_of = [&](double value)
    { return plot.bottom() - (value - range.low) / (range.high - range.low) * plot.height(); };
    std::vector<std::pair<double, QString>> ticks;
    if (m_kind == Kind::Speed)
    {
        // Three lines: the bottom, the middle and the top of the range.
        const double middle = range.low + (range.high - range.low) / 2.0;
        for (const double value : {range.low, middle, range.high})
        {
            ticks.emplace_back(value, QString::number(std::lround(value)));
        }
    }
    else
    {
        ticks = {{0.0, QStringLiteral("0")}, {50.0, QStringLiteral("50")}, {100.0, QStringLiteral("100")}};
    }
    for (const auto& [value, label] : ticks)
    {
        const double y = y_of(value);
        painter->setPen(pen);
        painter->drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        painter->setPen(m_secondary_text_color);
        // Kept inside the item, so the bottom label is not covered by the chart below.
        const double label_top =
            std::clamp(y - 8.0, m_sector_bar_height, std::max(m_sector_bar_height, height() - 16.0));
        painter->drawText(QRectF(0.0, label_top, margin_left - 6.0, 16.0), Qt::AlignRight | Qt::AlignVCenter, label);
    }
}

void TraceChart::paintBoundaries(QPainter* painter, const QRectF& plot) const
{
    if (!m_boundaries)
    {
        return;
    }
    QPen pen(m_divider_color);
    pen.setWidthF(1.0);
    painter->setPen(pen);
    for (const double metres : *m_boundaries)
    {
        if (metres > 0.0 && metres < m_distance_max)
        {
            const double x = xOf(plot, metres);
            painter->drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        }
    }
}

void TraceChart::paintGapBands(QPainter* painter, const QRectF& plot) const
{
    // S05: a faint warning band where samples are at least 50 m apart, outlined like the warnings badge. Its label
    // shows only while the pointer is over the band.
    painter->setFont(chart_font(small_pixels));
    const QFontMetricsF metrics(painter->font());
    const auto paint_spans = [&](const std::vector<Interval>& spans, const QString& driver, bool shown)
    {
        if (!shown)
        {
            return;
        }
        const auto hovered = interval_at(spans, m_gap_hover_distance);
        for (std::size_t index = 0; index < spans.size(); ++index)
        {
            const auto& span = spans[index];
            const QRectF band(QPointF(xOf(plot, span.start_m), plot.top()),
                              QPointF(xOf(plot, span.end_m), plot.bottom()));
            painter->setPen(QPen(m_warning_outline_color, 1.0));
            painter->setBrush(m_warning_fill_color);
            painter->drawRect(band);
            if (m_show_gap_labels && hovered == index)
            {
                const QString label = QStringLiteral("%1 %2 · line bridged").arg(driver, km_range(span));
                const double label_width = metrics.horizontalAdvance(label) + 8.0;
                const double left = std::min(band.right() + 4.0, plot.right() - label_width);
                const QRectF rect(left, plot.top() + 4.0, label_width, metrics.height() + 4.0);
                painter->setPen(QPen(m_warning_outline_color, 1.0));
                painter->setBrush(m_warning_fill_color);
                painter->drawRoundedRect(rect, 3.0, 3.0);
                painter->setPen(m_warning_color);
                painter->drawText(rect, Qt::AlignCenter, label);
            }
        }
    };
    paint_spans(m_gaps_a, m_driver_a, static_cast<bool>(m_series.a));
    paint_spans(m_gaps_b, m_driver_b, static_cast<bool>(m_series.b));
    painter->setBrush(Qt::NoBrush);
}

void TraceChart::paintSeries(QPainter* painter, const QRectF& plot, const Range& range,
                             const telemetry::DistanceSeries& series, const std::vector<Interval>& gaps,
                             const QColor& color) const
{
    const auto& distance = series.distance_m;
    const auto& value = series.value;
    if (distance.empty() || distance.size() != value.size())
    {
        return;
    }
    const auto y_of = [&](double v)
    { return plot.bottom() - (v - range.low) / (range.high - range.low) * plot.height(); };
    // A step from sample i to i+1 that spans a gap is drawn as a dashed bridge, with no fill under it (S05).
    const auto bridged = [&](std::size_t i)
    {
        return std::ranges::any_of(gaps, [&](const Interval& gap)
                                   { return distance[i] <= gap.start_m && distance[i + 1] >= gap.end_m; });
    };

    QPen solid(color);
    solid.setWidthF(line_width);
    solid.setJoinStyle(Qt::RoundJoin);
    QPen dashed(color);
    dashed.setWidthF(bridge_width);
    dashed.setDashPattern({5.0 / bridge_width, 4.0 / bridge_width});

    QPolygonF run;
    const auto flush = [&]
    {
        if (run.isEmpty())
        {
            return;
        }
        if (m_kind == Kind::Speed && run.size() > 1)
        {
            QPolygonF area = run;
            area << QPointF(run.back().x(), plot.bottom()) << QPointF(run.front().x(), plot.bottom());
            painter->setPen(Qt::NoPen);
            painter->setBrush(with_alpha(color, m_trace_fill_alpha));
            painter->drawPolygon(area);
        }
        painter->setPen(solid);
        painter->setBrush(Qt::NoBrush);
        painter->drawPolyline(run);
        run.clear();
    };
    for (std::size_t i = 0; i < distance.size(); ++i)
    {
        run << QPointF(xOf(plot, distance[i]), y_of(value[i]));
        if (i + 1 < distance.size() && bridged(i))
        {
            const QPointF from = run.back();
            flush();
            painter->setPen(dashed);
            painter->drawLine(from, QPointF(xOf(plot, distance[i + 1]), y_of(value[i + 1])));
        }
    }
    flush();
}

void TraceChart::paintBrakeLanes(QPainter* painter, const QRectF& plot) const
{
    // UI-SPEC §6.1: driver A's lane on top, B's below; a full-width track and one bar per brake-on interval.
    const std::array<std::pair<const telemetry::DistanceSeries*, QColor>, 2> lanes{
        {{m_series.a.get(), m_color_a}, {m_series.b.get(), m_color_b}}};
    painter->setPen(Qt::NoPen);
    for (int i = 0; i < laneCount(); ++i)
    {
        const auto lane = laneRect(plot, i);
        painter->setBrush(m_raised_color);
        painter->drawRect(lane);
        const auto& [series, color] = lanes[static_cast<std::size_t>(i)];
        if (!series)
        {
            continue;
        }
        painter->setBrush(with_alpha(color, m_brake_bar_alpha));
        for (const auto& on : brake_intervals(series->distance_m, series->value))
        {
            const double left = xOf(plot, on.start_m);
            const double right = std::max(xOf(plot, on.end_m), left + 1.0); // a blip stays a visible sliver
            painter->drawRect(QRectF(QPointF(left, lane.top()), QPointF(right, lane.bottom())));
        }
    }
    painter->setBrush(Qt::NoBrush);
}

void TraceChart::paintFocus(QPainter* painter, const QRectF& plot) const
{
    const auto span = sectorSpan(m_focused_sector);
    if (!span)
    {
        return;
    }
    painter->setPen(Qt::NoPen);
    painter->setBrush(m_focus_dim_color);
    const double left = xOf(plot, span->start_m);
    const double right = xOf(plot, span->end_m);
    painter->drawRect(QRectF(QPointF(plot.left(), plot.top()), QPointF(left, plot.bottom())));
    painter->drawRect(QRectF(QPointF(right, plot.top()), QPointF(plot.right(), plot.bottom())));
    painter->setBrush(Qt::NoBrush);
}

void TraceChart::paintCursor(QPainter* painter, const QRectF& plot, const Range& range) const
{
    if (m_cursor_distance < 0.0 || m_cursor_distance > m_distance_max)
    {
        return;
    }
    const double x = xOf(plot, m_cursor_distance);
    QPen pen(m_cursor_color);
    pen.setWidthF(1.0);
    painter->setPen(pen);
    // From the title row to the bottom of the item, so the lines of stacked charts join into one cursor.
    painter->drawLine(QPointF(x, m_sector_bar_height), QPointF(x, m_show_axis ? plot.bottom() : height()));

    // Hollow dots where the traces cross the cursor (S06).
    if (m_kind != Kind::Brake)
    {
        const auto lookup = lookup_for(m_kind);
        for (const auto& [series, color] : {std::pair{m_series.b, m_color_b}, std::pair{m_series.a, m_color_a}})
        {
            const auto value = series ? telemetry::value_at(*series, m_cursor_distance, lookup) : std::nullopt;
            if (value)
            {
                const double y = plot.bottom() - (*value - range.low) / (range.high - range.low) * plot.height();
                QPen dot(color);
                dot.setWidthF(line_width);
                painter->setPen(dot);
                painter->setBrush(m_background_color);
                painter->drawEllipse(QPointF(x, y), dot_radius, dot_radius);
            }
        }
        painter->setBrush(Qt::NoBrush);
    }

    if (m_show_axis)
    {
        painter->setFont(chart_font(small_pixels));
        const QFontMetricsF metrics(painter->font());
        const QString badge = QStringLiteral("%1 km").arg(m_cursor_distance / 1000.0, 0, 'f', 2);
        const double badge_width = metrics.horizontalAdvance(badge) + 12.0;
        const double badge_height = metrics.height() + 4.0;
        const double badge_left = std::clamp(x - badge_width / 2.0, 0.0, std::max(0.0, width() - badge_width));
        const QRectF rect(badge_left, plot.bottom() + 3.0, badge_width, badge_height);
        painter->setPen(Qt::NoPen);
        painter->setBrush(m_raised_color);
        painter->drawRoundedRect(rect, 4.0, 4.0);
        painter->setPen(m_text_color);
        painter->drawText(rect, Qt::AlignCenter, badge);
        painter->setBrush(Qt::NoBrush);
    }
}

void TraceChart::paintReadout(QPainter* painter, const QRectF& plot) const
{
    painter->setFont(chart_font(readout_pixels));
    const QFontMetricsF metrics(painter->font());
    const QRectF row(plot.left(), m_sector_bar_height, plot.width(), margin_top);
    const bool has_cursor = m_distance_max > 0.0 && m_cursor_distance >= 0.0 && m_cursor_distance <= m_distance_max;
    if (!has_cursor)
    {
        // S02: no cursor before the first hover; the speed chart says how to get one.
        painter->setPen(m_secondary_text_color);
        painter->drawText(row, Qt::AlignRight | Qt::AlignVCenter, m_hint);
        return;
    }

    // "A value · B value", each in its driver's colour; A only without driver B.
    const auto lookup = lookup_for(m_kind);
    const auto value_of = [&](const std::shared_ptr<const telemetry::DistanceSeries>& series)
    { return series ? telemetry::value_at(*series, m_cursor_distance, lookup) : std::nullopt; };
    QString text_a = readout(value_of(m_series.a));
    QString text_b = m_series.b ? readout(value_of(m_series.b)) : QString();
    if (m_kind == Kind::Speed)
    {
        text_a = m_driver_a + QLatin1Char(' ') + text_a;
        if (m_series.b)
        {
            text_b = m_driver_b + QLatin1Char(' ') + text_b;
        }
    }
    const QString separator = m_series.b ? QStringLiteral(" · ") : QString();
    const double total =
        metrics.horizontalAdvance(text_a) + metrics.horizontalAdvance(separator) + metrics.horizontalAdvance(text_b);
    double left = plot.right() - total;
    const auto draw = [&](const QString& text, const QColor& color)
    {
        painter->setPen(color);
        painter->drawText(QRectF(left, row.top(), metrics.horizontalAdvance(text) + 1.0, row.height()),
                          Qt::AlignLeft | Qt::AlignVCenter, text);
        left += metrics.horizontalAdvance(text);
    };
    draw(text_a, m_color_a);
    draw(separator, m_secondary_text_color);
    draw(text_b, m_color_b);
}

void TraceChart::paintAxis(QPainter* painter, const QRectF& plot) const
{
    painter->setFont(chart_font(small_pixels));
    painter->setPen(m_secondary_text_color);
    const double top = plot.bottom() + 4.0;
    for (double km = 0.0; km * 1000.0 <= m_distance_max; km += 1.0)
    {
        const double x = xOf(plot, km * 1000.0);
        painter->drawText(QRectF(x - 20.0, top, 40.0, 16.0), Qt::AlignHCenter | Qt::AlignTop,
                          QString::number(static_cast<int>(km)));
    }
    painter->drawText(QRectF(plot.left(), top, plot.width(), 16.0), Qt::AlignRight | Qt::AlignTop,
                      QStringLiteral("km"));
}

void TraceChart::paintSectorBar(QPainter* painter, const QRectF& plot) const
{
    // STATES "Sectors": one segment per sector, width proportional to its length, "S2 · HAM +0.087" in the gain and
    // loss colours, or A's sector time without driver B. A focused segment is raised and outlined; the others fade.
    painter->setFont(chart_font(readout_pixels, QFont::Medium));
    const QFontMetricsF metrics(painter->font());
    const double bar_height = m_sector_bar_height - sector_bar_gap;
    for (int i = 0; i < 3 && i < static_cast<int>(m_sectors.size()); ++i)
    {
        const auto span = sectorSpan(i);
        if (!span)
        {
            continue;
        }
        const double left = xOf(plot, span->start_m) + (i > 0 ? segment_gap / 2.0 : 0.0);
        const double right = xOf(plot, span->end_m) - (i < 2 ? segment_gap / 2.0 : 0.0);
        const QRectF rect(QPointF(left, 0.0), QPointF(right, bar_height));
        const bool focused = i == m_focused_sector;
        painter->setOpacity(m_focused_sector >= 0 && !focused ? unfocused_opacity : 1.0);
        painter->setPen(QPen(focused ? m_secondary_text_color : m_divider_color, 1.0));
        painter->setBrush(focused ? m_raised_color : QColor(Qt::transparent));
        painter->drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);

        const auto& sector = m_sectors[static_cast<std::size_t>(i)];
        const QString head = sector.label + QStringLiteral(" · ");
        const bool has_b = static_cast<bool>(m_series.b);
        const QString value = sector.text.isEmpty() ? QStringLiteral("—")
                                                    : (has_b ? m_driver_a + QLatin1Char(' ') : QString()) + sector.text;
        const QColor value_color = sector.text.isEmpty() ? m_secondary_text_color
                                   : sector.sign < 0     ? m_gain_color
                                   : sector.sign > 0     ? m_loss_color
                                                         : m_text_color;
        const double total = metrics.horizontalAdvance(head) + metrics.horizontalAdvance(value);
        double x = rect.center().x() - total / 2.0;
        painter->setPen(m_secondary_text_color);
        painter->drawText(QRectF(x, rect.top(), metrics.horizontalAdvance(head) + 1.0, rect.height()),
                          Qt::AlignLeft | Qt::AlignVCenter, head);
        x += metrics.horizontalAdvance(head);
        painter->setPen(value_color);
        painter->drawText(QRectF(x, rect.top(), metrics.horizontalAdvance(value) + 1.0, rect.height()),
                          Qt::AlignLeft | Qt::AlignVCenter, value);
    }
    painter->setOpacity(1.0);
    painter->setBrush(Qt::NoBrush);
}
} // namespace f1_pulse::gui
