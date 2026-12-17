#pragma once

#include "gui/AppSettings.hpp"
#include "gui/ChatBridge.hpp"
#include "gui/ChatMessageModel.hpp"
#include "gui/TelemetryController.hpp"

#include <QObject>
#include <QtQml/qqmlregistration.h>

// Exposes the f1_gui_core controllers (built outside this QML module) to QML as uncreatable types, so QML can
// type its properties and use their enums. main.cpp creates the only instances.
namespace f1_pulse::gui
{
struct AppSettingsForeign
{
    Q_GADGET
    QML_FOREIGN(f1_pulse::gui::AppSettings)
    QML_NAMED_ELEMENT(AppSettings)
    QML_UNCREATABLE("Created by main.cpp")
};

struct ChatBridgeForeign
{
    Q_GADGET
    QML_FOREIGN(f1_pulse::gui::ChatBridge)
    QML_NAMED_ELEMENT(ChatBridge)
    QML_UNCREATABLE("Created by main.cpp")
};

struct ChatMessageModelForeign
{
    Q_GADGET
    QML_FOREIGN(f1_pulse::gui::ChatMessageModel)
    QML_NAMED_ELEMENT(ChatMessageModel)
    QML_UNCREATABLE("Owned by ChatBridge")
};

struct TelemetryControllerForeign
{
    Q_GADGET
    QML_FOREIGN(f1_pulse::gui::TelemetryController)
    QML_NAMED_ELEMENT(TelemetryController)
    QML_UNCREATABLE("Created by main.cpp")
};
} // namespace f1_pulse::gui
