#include "gui/TrackMap.hpp"

#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPainter>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <limits>

namespace f1_pulse::gui
{
namespace
{
constexpr double margin = 30.0;      // room for the chips around the fitted track
constexpr double chip_offset = 22.0; // chips sit this far from the track, away from its centre (S07)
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
    connect(this, &TrackMap::outlineChanged, this, [this] { update(); });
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

    // S1-S3 chips at the middle of each sector, pushed outward from the track's centre so they never sit on it.
    if (sectors)
    {
        QFont font = QGuiApplication::font();
        font.setPixelSize(chip_pixels);
        font.setWeight(QFont::DemiBold);
        painter->setFont(font);
        const QFontMetricsF metrics(font);
        const QPointF centre = toItem(QPointF(0.5, 0.5));
        for (int sector = 0; sector < 3; ++sector)
        {
            const auto points = sectorPoints(sector);
            if (points.empty())
            {
                continue;
            }
            const QPointF middle = points[points.size() / 2];
            QPointF away = middle - centre;
            const double length = std::hypot(away.x(), away.y());
            away = length > 0.0 ? away / length : QPointF(0.0, -1.0);
            const QString label = QStringLiteral("S%1").arg(sector + 1);
            const QSizeF size(metrics.horizontalAdvance(label) + 10.0, metrics.height() + 2.0);
            QPointF at = middle + away * chip_offset;
            at.setX(std::clamp(at.x(), size.width() / 2.0, width() - size.width() / 2.0));
            at.setY(std::clamp(at.y(), size.height() / 2.0, height() - size.height() / 2.0));
            const QRectF chip(at - QPointF(size.width() / 2.0, size.height() / 2.0), size);
            const bool inverted = focused && sector == m_focused_sector;
            painter->setPen(Qt::NoPen);
            painter->setBrush(inverted ? m_focus_color : m_chip_color);
            painter->drawRoundedRect(chip, chip.height() / 2.0, chip.height() / 2.0);
            painter->setPen(inverted ? m_background_color : m_chip_text_color);
            painter->drawText(chip, Qt::AlignCenter, label);
        }
        painter->setBrush(Qt::NoBrush);
    }

    // Where each car was at the chart cursor: B first, so A stays on top.
    for (const auto& [dot, color] : {std::pair{m_dot_b, m_color_b}, std::pair{m_dot_a, m_color_a}})
    {
        if (dot)
        {
            QPen pen(m_background_color);
            pen.setWidthF(1.5);
            painter->setPen(pen);
            painter->setBrush(color);
            painter->drawEllipse(toItem(*dot), dot_radius, dot_radius);
        }
    }
    painter->setBrush(Qt::NoBrush);
}
} // namespace f1_pulse::gui
