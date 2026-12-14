#pragma once

#include "assistant/TelemetryContext.hpp"

#include <QMetaType>
#include <QString>

#include <memory>

namespace f1_pulse::gui
{
/// What the chat is about: the selected comparison's context document, shared read-only between the telemetry
/// controller and the chat bridge. `key` names the selection {driver A, driver B, lap}; a different key starts a
/// new chat. `doc` is null while the selection has no usable context (its lap is loading or failed).
struct ComparisonContext
{
    std::shared_ptr<const assistant::ContextDoc> doc;
    QString key;
    QString label; // e.g. "HAM vs VER · Lap 3"
    assistant::ContextMode mode{assistant::ContextMode::Comparison};
};
} // namespace f1_pulse::gui

Q_DECLARE_METATYPE(f1_pulse::gui::ComparisonContext)
