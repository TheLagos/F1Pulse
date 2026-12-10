#include "ai/LlamaEngine.hpp"
#include "cli/Setup.hpp"
#include "configurator/BackendInspector.hpp"
#include "configurator/HardwareInspector.hpp"
#include "gui/ChatBridge.hpp"
#include "gui/TelemetryController.hpp"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QStringList>
#include <QVariant>

#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>

namespace ai = f1_pulse::ai;
namespace cli = f1_pulse::cli;
namespace config = f1_pulse::config;
namespace gui = f1_pulse::gui;

namespace
{
constexpr auto usage = "Usage: f1_pulse_gui [model.gguf] [--race <dir>]";

struct Arguments
{
    std::optional<std::filesystem::path> model;
    std::filesystem::path race;
};

auto to_path(const QString& text) -> std::filesystem::path
{
#ifdef _WIN32
    return {text.toStdWString()};
#else
    return {text.toStdString()};
#endif
}

/// The GUI's own default (TASK-007 D7); the CLI keeps its 8B default.
auto default_model_path() -> std::filesystem::path
{
    return std::filesystem::path(F1_DEFAULT_MODEL_DIR) / "Llama-3.2-3B-Instruct-Q4_K_M.gguf";
}

/// Accepts `[model.gguf] [--race <dir>]`. Returns nullopt on a usage error.
auto parse_arguments(const QStringList& arguments) -> std::optional<Arguments>
{
    Arguments parsed{std::nullopt, std::filesystem::path(F1_DEFAULT_RACE_DIR)};
    for (qsizetype i = 1; i < arguments.size(); ++i)
    {
        const auto& argument = arguments.at(i);
        if (argument == QStringLiteral("--race"))
        {
            if (i + 1 >= arguments.size())
            {
                return std::nullopt;
            }
            parsed.race = to_path(arguments.at(++i));
        }
        else if (argument.startsWith(QStringLiteral("--")) || parsed.model)
        {
            return std::nullopt;
        }
        else
        {
            parsed.model = to_path(argument);
        }
    }
    return parsed;
}

/// Runs the CLI setup pipeline without prompts (D8). Called on the bridge's loader thread.
auto make_engine_loader(std::optional<std::filesystem::path> model) -> gui::EngineLoader
{
    return [model = std::move(model)]() -> gui::LoadResult
    {
        auto engine = std::make_unique<ai::LlamaEngine>();
        std::istringstream input;
        std::ostringstream output;
        std::ostringstream errors;
        const auto status = cli::run_setup(
            *engine, model, default_model_path(), false,
            [] { return cli::SetupResources{config::inspect_hardware(), config::inspect_backends()}; },
            [] { return config::inspect_hardware().effective_available_ram; }, input, output, errors);
        if (status != cli::StartupStatus::Ready)
        {
            auto text = errors.str();
            if (text.empty())
            {
                text = "Model setup did not finish.";
            }
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
            {
                text.pop_back();
            }
            return std::unexpected(std::move(text));
        }
        return gui::LoadedEngine{std::move(engine), output.str()};
    };
}

auto model_display_name(const std::optional<std::filesystem::path>& model) -> QString
{
    const auto stem = model.value_or(default_model_path()).stem().u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(stem.data()), static_cast<qsizetype>(stem.size()));
}
} // namespace

int main(int argc, char* argv[])
{
    // T5: application, then controllers, then the QML engine; destruction runs in reverse.
    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("F1Pulse"));
    QQuickStyle::setStyle(QStringLiteral("Material"));

    const auto arguments = parse_arguments(QCoreApplication::arguments());
    if (!arguments)
    {
        qCritical("%s", usage);
        return 1;
    }

    gui::ChatBridge chat(make_engine_loader(arguments->model), model_display_name(arguments->model));
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &chat, [&chat] { chat.shutdown(); });

    gui::TelemetryController telemetry(arguments->race);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &telemetry, [&telemetry] { telemetry.shutdown(); });
    QObject::connect(&telemetry, &gui::TelemetryController::comparisonChanged, &chat, &gui::ChatBridge::setContext);

    QQmlApplicationEngine engine;
    engine.setInitialProperties({{QStringLiteral("chat"), QVariant::fromValue(&chat)},
                                 {QStringLiteral("telemetry"), QVariant::fromValue(&telemetry)}});
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); },
        Qt::QueuedConnection);
    engine.loadFromModule("F1Pulse", "Main");

    return QGuiApplication::exec();
}
