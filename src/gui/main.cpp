#include "ai/LlamaEngine.hpp"
#include "cli/Setup.hpp"
#include "configurator/BackendInspector.hpp"
#include "configurator/HardwareInspector.hpp"
#include "gui/ChatBridge.hpp"
#include "gui/TelemetryController.hpp"

#include <QCoreApplication>
#include <QDebug>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QStringList>
#include <QVariant>

#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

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

/// The GUI's own default model (TASK-007 D7); the CLI keeps its 8B default.
constexpr auto default_model_name = "Llama-3.2-3B-Instruct-Q4_K_M.gguf";
constexpr auto default_race_relative = u8"data/raw/tracinginsights/2024/British Grand Prix/Race";

struct Defaults
{
    std::filesystem::path model;
    std::filesystem::path race;
};

/// `relative` under the nearest ancestor of `start` (itself included) where it exists.
auto find_upward(std::filesystem::path start, const std::filesystem::path& relative)
    -> std::optional<std::filesystem::path>
{
    for (auto dir = std::move(start); !dir.empty(); dir = dir.parent_path())
    {
        std::error_code error;
        if (const auto candidate = dir / relative; std::filesystem::exists(candidate, error))
        {
            return candidate;
        }
        if (dir == dir.parent_path())
        {
            break;
        }
    }
    return std::nullopt;
}

/// Defaults never depend on the working directory: search upward from the executable (build tree or a copied
/// folder inside the repository), then fall back to the source tree this binary was built from.
auto resolve_defaults() -> Defaults
{
    const auto exe_dir = to_path(QCoreApplication::applicationDirPath()).make_preferred();
    const auto model_relative = std::filesystem::path("model") / default_model_name;
    const auto race_relative = std::filesystem::path(default_race_relative).make_preferred();
    return {
        find_upward(exe_dir, model_relative).value_or(std::filesystem::path(F1_DEFAULT_MODEL_DIR) / default_model_name),
        find_upward(exe_dir, race_relative).value_or(std::filesystem::path(F1_DEFAULT_RACE_DIR))};
}

/// Accepts `[model.gguf] [--race <dir>]`; explicit relative paths are relative to the working directory, as for
/// any command. Returns nullopt on a usage error.
auto parse_arguments(const QStringList& arguments, const Defaults& defaults) -> std::optional<Arguments>
{
    Arguments parsed{std::nullopt, defaults.race};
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
auto make_engine_loader(std::optional<std::filesystem::path> model, std::filesystem::path default_model)
    -> gui::EngineLoader
{
    return [model = std::move(model), default_model = std::move(default_model)]() -> gui::LoadResult
    {
        auto engine = std::make_unique<ai::LlamaEngine>();
        std::istringstream input;
        std::ostringstream output;
        std::ostringstream errors;
        const auto status = cli::run_setup(
            *engine, model, default_model, false,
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

auto to_qstring(const std::filesystem::path& path) -> QString
{
    const auto text = path.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<qsizetype>(text.size()));
}

/// A Windows GUI process has no console: errors before the window exists go to a message box.
void show_startup_error(const QString& text)
{
    qCritical().noquote() << text;
#ifdef _WIN32
    const auto wide = text.toStdWString();
    MessageBoxW(nullptr, wide.c_str(), L"F1Pulse", MB_OK | MB_ICONERROR);
#endif
}

auto model_display_name(const std::filesystem::path& model) -> QString
{
    const auto stem = model.stem().u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(stem.data()), static_cast<qsizetype>(stem.size()));
}
} // namespace

int main(int argc, char* argv[])
{
    // T5: application, then controllers, then the QML engine; destruction runs in reverse.
    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("F1Pulse"));
    QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/assets/app_icon_1024.png")));
    QQuickStyle::setStyle(QStringLiteral("Material"));

    const auto defaults = resolve_defaults();
    const auto arguments = parse_arguments(QCoreApplication::arguments(), defaults);
    if (!arguments)
    {
        show_startup_error(QString::fromLatin1(usage));
        return 1;
    }
    const auto model = arguments->model.value_or(defaults.model);
    qInfo().noquote() << "model:" << to_qstring(model);
    qInfo().noquote() << "race:" << to_qstring(arguments->race);

    gui::ChatBridge chat(make_engine_loader(arguments->model, defaults.model), model_display_name(model));
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &chat, [&chat] { chat.shutdown(); });

    gui::TelemetryController telemetry(arguments->race);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &telemetry, [&telemetry] { telemetry.shutdown(); });
    QObject::connect(&telemetry, &gui::TelemetryController::comparisonChanged, &chat, &gui::ChatBridge::setContext);

    // Startup diagnostics (stderr with QT_FORCE_STDERR_LOGGING=1, otherwise the debugger output).
    QObject::connect(&telemetry, &gui::TelemetryController::stateChanged, &telemetry,
                     [&telemetry]
                     {
                         qInfo().noquote()
                             << "telemetry:" << QVariant::fromValue(telemetry.state()).toString() << telemetry.driverA()
                             << telemetry.driverB() << telemetry.lap() << telemetry.errorText();
                     });
    QObject::connect(
        &chat, &gui::ChatBridge::stateChanged, &chat, [&chat]
        { qInfo().noquote() << "model:" << QVariant::fromValue(chat.state()).toString() << chat.statusText(); });

    QQmlApplicationEngine engine;
    engine.setInitialProperties({{QStringLiteral("chat"), QVariant::fromValue(&chat)},
                                 {QStringLiteral("telemetry"), QVariant::fromValue(&telemetry)}});
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
        []
        {
            show_startup_error(QStringLiteral("The user interface could not be loaded."));
            QCoreApplication::exit(1);
        },
        Qt::QueuedConnection);
    engine.loadFromModule("F1Pulse", "Main");

    return QGuiApplication::exec();
}
