#include "gui/TrackMap.hpp"

#include "gui/ChartGeometry.hpp"

#include <QEvent>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPainter>
#include <QPolygonF>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace f1_pulse::gui
{
namespace
{
constexpr double margin = 30.0;      // room for the chips around the fitted track
constexpr double chip_clearance = 4.0; // a chip keeps this far from every part of the track and other chips
constexpr double merge_within = 8.0;   // A and B dots this close draw as one dot split in half
constexpr double line_width = 3.0;
constexpr double focus_width = 4.0;
constexpr double tick_half = 6.0;
constexpr double dot_radius = 4.5;
constexpr int chip_pixels = 11;

auto to_point(const QVariant& value) -> std::optional<QPointF>
{
    if (!value.isValid() || value.isNull())
    {
        return std::nullopt;
    }
    const auto map = value.toMap();
    bool x_ok = false;
    bool y_ok = false;
    const double x = map.value(QStringLiteral("x")).toDouble(&x_ok);
    const double y = map.value(QStringLiteral("y")).toDouble(&y_ok);
    if (!x_ok || !y_ok || !std::isfinite(x) || !std::isfinite(y))
    {
        return std::nullopt;
    }
    return QPointF(x, y);
}

auto distance_squared(QPointF a, QPointF b) -> double
{
    const auto d = a - b;
    return QPointF::dotProduct(d, d);
}
} // namespace

TrackMap::TrackMap(QQuickItem* parent) : QQuickPaintedItem(parent)
{
    setAntialiasing(true);
    connect(this, &TrackMap::outlineChanged, this,
            [this]
            {
                m_labels_valid = false;
                update();
            });
    // The chips are measured in the application font, so a new font places them again (eventFilter).
    if (qGuiApp)
    {
        qGuiApp->installEventFilter(this);
    }
    connect(this, &TrackMap::appearanceChanged, this, [this] { update(); });
}

auto TrackMap::outline() const -> QVariantList
{
    return m_outline_list;
}

void TrackMap::setOutline(const QVariantList& outline)
{
    m_outline_list = outline;
    m_outline.clear();
    for (const auto& entry : outline)
    {
        if (const auto point = to_point(entry))
        {
            m_outline.push_back(*point);
        }
    }
    splitSectors();
    emit outlineChanged();
}

auto TrackMap::ticks() const -> QVariantList
{
    return m_tick_list;
}

void TrackMap::setTicks(const QVariantList& ticks)
{
    m_tick_list = ticks;
    m_ticks.clear();
    for (const auto& entry : ticks)
    {
        const auto point = to_point(entry);
        const double angle = entry.toMap().value(QStringLiteral("angle")).toDouble();
        if (point && std::isfinite(angle))
        {
            m_ticks.push_back({*point, angle});
        }
    }
    splitSectors();
    emit outlineChanged();
}

auto TrackMap::dotA() const -> QVariant
{
    return m_dot_a_value;
}

void TrackMap::setDotA(const QVariant& dot)
{
    m_dot_a_value = dot;
    m_dot_a = to_point(dot);
    emit appearanceChanged();
}

auto TrackMap::dotB() const -> QVariant
{
    return m_dot_b_value;
}

void TrackMap::setDotB(const QVariant& dot)
{
    m_dot_b_value = dot;
    m_dot_b = to_point(dot);
    emit appearanceChanged();
}

auto TrackMap::labelPlacements() const noexcept -> std::size_t
{
    return m_label_placements;
}

void TrackMap::geometryChange(const QRectF& new_geometry, const QRectF& old_geometry)
{
    if (new_geometry.size() != old_geometry.size())
    {
        m_labels_valid = false;
    }
    QQuickPaintedItem::geometryChange(new_geometry, old_geometry);
}

auto TrackMap::eventFilter(QObject* watched, QEvent* event) -> bool
{
    if (watched == qGuiApp && event->type() == QEvent::ApplicationFontChange)
    {
        m_labels_valid = false;
        update();
    }
    return QQuickPaintedItem::eventFilter(watched, event);
}

auto TrackMap::chipFont() -> QFont
{
    QFont font = QGuiApplication::font();
    font.setPixelSize(chip_pixels);
    font.setWeight(QFont::DemiBold);
    return font;
}

void TrackMap::placeLabels()
{
    if (m_labels_valid)
    {
        return;
    }
    m_labels_valid = true;
    m_label_centres.clear();
    if (m_splits.size() != 2 || m_outline.size() < 2)
    {
        return;
    }
    ++m_label_placements;
    const QFontMetricsF metrics(chipFont());
    std::vector<Point> track;
    track.reserve(m_outline.size());
    for (const auto& point : m_outline)
    {
        const auto at = toItem(point);
        track.push_back({at.x(), at.y()});
    }
    const std::array<std::size_t, 3> begins{0, m_splits[0], m_splits[1]};
    for (int sector = 0; sector < 3; ++sector)
    {
        const QString label = QStringLiteral("S%1").arg(sector + 1);
        m_label_sizes[static_cast<std::size_t>(sector)] = {metrics.horizontalAdvance(label) + 10.0,
                                                           metrics.height() + 2.0};
    }
    m_label_centres = place_sector_labels(track, begins, m_label_sizes, {width(), height()}, chip_clearance);
}

void TrackMap::splitSectors()
{
    m_splits.clear();
    if (m_ticks.size() != 2 || m_outline.size() < 3)
    {
        return;
    }
    for (const auto& tick : m_ticks)
    {
        std::size_t nearest = 0;
        double best = std::numeric_limits<double>::max();
        for (std::size_t i = 0; i < m_outline.size(); ++i)
        {
            const double gap = distance_squared(m_outline[i], tick.at);
            if (gap < best)
            {
                best = gap;
                nearest = i;
            }
        }
        m_splits.push_back(nearest);
    }
    if (m_splits[0] >= m_splits[1])
    {
        m_splits.clear(); // the ticks do not follow the lap order: draw no sectors rather than wrong ones
    }
}

auto TrackMap::toItem(QPointF unit) const -> QPointF
{
    const double side = std::max(0.0, std::min(width(), height()) - 2.0 * margin);
    const double left = (width() - side) / 2.0;
    const double top = (height() - side) / 2.0;
    return {left + unit.x() * side, top + unit.y() * side};
}

auto TrackMap::sectorPoints(int sector) const -> std::vector<QPointF>
{
    const std::size_t begin = sector == 0 ? 0 : m_splits[static_cast<std::size_t>(sector - 1)];
    const std::size_t end = sector == 2 ? m_outline.size() - 1 : m_splits[static_cast<std::size_t>(sector)];
    std::vector<QPointF> points;
    for (std::size_t i = begin; i <= end && i < m_outline.size(); ++i)
    {
        points.push_back(toItem(m_outline[i]));
    }
    return points;
}

void TrackMap::paint(QPainter* painter)
{
    if (m_outline.size() < 2)
    {
        return;
    }
    painter->setRenderHint(QPainter::Antialiasing);
    const bool sectors = m_splits.size() == 2;
    const bool focused = sectors && m_focused_sector >= 0 && m_focused_sector <= 2;

    const auto stroke = [&](const std::vector<QPointF>& points, const QColor& color, double width)
    {
        QPen pen(color);
        pen.setWidthF(width);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        painter->setPen(pen);
        painter->drawPolyline(QPolygonF(QList<QPointF>(points.begin(), points.end())));
    };

    // The outline: 3 px; with a focused sector the others are dimmed and the focused one is 4 px textPrimary.
    if (focused)
    {
        for (int sector = 0; sector < 3; ++sector)
        {
            if (sector != m_focused_sector)
            {
                stroke(sectorPoints(sector), m_dim_color, line_width);
            }
        }
        stroke(sectorPoints(m_focused_sector), m_focus_color, focus_width);
    }
    else
    {
        std::vector<QPointF> all;
        for (const auto& point : m_outline)
        {
            all.push_back(toItem(point));
        }
        stroke(all, m_line_color, line_width);
    }

    // A short perpendicular tick at each sector boundary, and the start/finish mark at the first point.
    const auto perpendicular = [&](QPointF at, double angle, const QColor& color, double width)
    {
        const QPointF normal(-std::sin(angle) * tick_half, std::cos(angle) * tick_half);
        QPen pen(color);
        pen.setWidthF(width);
        painter->setPen(pen);
        painter->drawLine(at - normal, at + normal);
    };
    for (const auto& tick : m_ticks)
    {
        perpendicular(toItem(tick.at), tick.angle, m_focus_color, 2.0);
    }
    const auto first = toItem(m_outline.front());
    const auto second = toItem(m_outline[1]);
    perpendicular(first, std::atan2(second.y() - first.y(), second.x() - first.x()), m_focus_color, 3.0);

    // S1-S3 chips off the middle of each sector by length, on the outward side, clear of the whole track and of
    // each other (place_sector_labels); nothing here is tuned per circuit.
    if (sectors)
    {
        painter->setFont(chipFont());
        placeLabels();
        const auto& sizes = m_label_sizes;
        const auto& centres = m_label_centres;
        for (int sector = 0; sector < 3 && static_cast<std::size_t>(sector) < centres.size(); ++sector)
        {
            const QString label = QStringLiteral("S%1").arg(sector + 1);
            const auto& size = sizes[static_cast<std::size_t>(sector)];
            const auto& at = centres[static_cast<std::size_t>(sector)];
            const QRectF chip(at.x - size.width / 2.0, at.y - size.height / 2.0, size.width, size.height);
            const bool inverted = focused && sector == m_focused_sector;
            painter->setPen(Qt::NoPen);
            painter->setBrush(inverted ? m_focus_color : m_chip_color);
            painter->drawRoundedRect(chip, chip.height() / 2.0, chip.height() / 2.0);
            painter->setPen(inverted ? m_background_color : m_chip_text_color);
            painter->drawText(chip, Qt::AlignCenter, label);
        }
        painter->setBrush(Qt::NoBrush);
    }

    // Where each car was at the chart cursor: B first, so A stays on top. Two cars within 8 px share one dot at
    // their midpoint, A's colour on the left half and B's on the right.
    QPen ring(m_background_color);
    ring.setWidthF(1.5);
    if (m_dot_a && m_dot_b)
    {
        const auto a = toItem(*m_dot_a);
        const auto b = toItem(*m_dot_b);
        if (dots_merge({a.x(), a.y()}, {b.x(), b.y()}, merge_within))
        {
            const QPointF middle = (a + b) / 2.0;
            const QRectF box(middle.x() - dot_radius, middle.y() - dot_radius, 2.0 * dot_radius, 2.0 * dot_radius);
            painter->setPen(Qt::NoPen);
            painter->setBrush(m_color_a);
            painter->drawPie(box, 90 * 16, 180 * 16); // left half
            painter->setBrush(m_color_b);
            painter->drawPie(box, -90 * 16, 180 * 16); // right half
            painter->setPen(ring);
            painter->setBrush(Qt::NoBrush);
            painter->drawEllipse(box);
            return;
        }
    }
    for (const auto& [dot, color] : {std::pair{m_dot_b, m_color_b}, std::pair{m_dot_a, m_color_a}})
    {
        if (dot)
        {
            painter->setPen(ring);
            painter->setBrush(color);
            painter->drawEllipse(toItem(*dot), dot_radius, dot_radius);
        }
    }
    painter->setBrush(Qt::NoBrush);
}
} // namespace f1_pulse::gui
