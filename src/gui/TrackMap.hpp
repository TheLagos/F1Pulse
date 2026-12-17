#pragma once

#include <QColor>
#include <QFont>
#include <QPointF>
#include <QQuickPaintedItem>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include "gui/ChartGeometry.hpp"

#include <array>
#include <optional>
#include <vector>

class QPainter;

namespace f1_pulse::gui
{
/// The circuit drawn from driver A's positions (STATES S07, S07B within D4): the outline in the controller's unit
/// frame (y already points down), a tick at each sector boundary, S1-S3 chips placed clear of the track, a
/// start/finish mark, the focused sector highlighted, and each driver's dot where that car was at the chart cursor
/// (one split dot when the cars are within 8 px).
/// Passive: it takes no input. Every coordinate is fitted to the item here; QML passes the controller's values.
class TrackMap : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    /// TelemetryController.trackOutline: [{x, y}].
    Q_PROPERTY(QVariantList outline READ outline WRITE setOutline NOTIFY outlineChanged)
    /// TelemetryController.sectorTicks: [{x, y, angle}].
    Q_PROPERTY(QVariantList ticks READ ticks WRITE setTicks NOTIFY outlineChanged)
    Q_PROPERTY(int focusedSector MEMBER m_focused_sector NOTIFY appearanceChanged)
    /// TelemetryController.positionAt() results at the chart cursor: {x, y} or null.
    Q_PROPERTY(QVariant dotA READ dotA WRITE setDotA NOTIFY appearanceChanged)
    Q_PROPERTY(QVariant dotB READ dotB WRITE setDotB NOTIFY appearanceChanged)
    Q_PROPERTY(QColor lineColor MEMBER m_line_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor dimColor MEMBER m_dim_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor focusColor MEMBER m_focus_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor chipColor MEMBER m_chip_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor chipTextColor MEMBER m_chip_text_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor backgroundColor MEMBER m_background_color NOTIFY appearanceChanged)
    Q_PROPERTY(QColor colorA MEMBER m_color_a NOTIFY appearanceChanged)
    Q_PROPERTY(QColor colorB MEMBER m_color_b NOTIFY appearanceChanged)

  public:
    explicit TrackMap(QQuickItem* parent = nullptr);

    auto outline() const -> QVariantList;
    void setOutline(const QVariantList& outline);
    auto ticks() const -> QVariantList;
    void setTicks(const QVariantList& ticks);
    auto dotA() const -> QVariant;
    void setDotA(const QVariant& dot);
    auto dotB() const -> QVariant;
    void setDotB(const QVariant& dot);
    /// How many times the S1-S3 chips have been placed. Read-only diagnostics for tests.
    auto labelPlacements() const noexcept -> std::size_t;

    void paint(QPainter* painter) override;

  protected:
    void geometryChange(const QRectF& new_geometry, const QRectF& old_geometry) override;
    auto eventFilter(QObject* watched, QEvent* event) -> bool override;

  signals:
    void outlineChanged();
    void appearanceChanged();

  private:
    struct Tick
    {
        QPointF at;
        double angle{};
    };

    /// Outline indices where sectors 2 and 3 begin: the outline points nearest the two ticks, in order.
    void splitSectors();
    /// The unit square fitted into the item, leaving room for the chips.
    auto toItem(QPointF unit) const -> QPointF;
    auto sectorPoints(int sector) const -> std::vector<QPointF>;
    /// The S1-S3 chip font: the application font at the chip size.
    static auto chipFont() -> QFont;
    /// Places the S1-S3 chips (place_sector_labels) unless the cached places are still valid. They depend only on
    /// the outline, the ticks, the item size and the font, so a cursor move or a colour change reuses them.
    void placeLabels();

    QVariantList m_outline_list;
    QVariantList m_tick_list;
    std::vector<QPointF> m_outline;
    std::vector<Tick> m_ticks;
    std::vector<std::size_t> m_splits; // empty, or two ascending outline indices
    int m_focused_sector{-1};
    QVariant m_dot_a_value;
    QVariant m_dot_b_value;
    std::optional<QPointF> m_dot_a;
    std::optional<QPointF> m_dot_b;
    QColor m_line_color;
    QColor m_dim_color;
    QColor m_focus_color;
    QColor m_chip_color;
    QColor m_chip_text_color;
    QColor m_background_color;
    QColor m_color_a;
    QColor m_color_b;
    bool m_labels_valid{false};
    std::array<Size, 3> m_label_sizes{};
    std::vector<Point> m_label_centres;
    std::size_t m_label_placements{0};
};
} // namespace f1_pulse::gui
