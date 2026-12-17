#include "ai/LlamaEngine.hpp"
#include "configurator/HardwareInspector.hpp"
#include "gui/AppSettings.hpp"
#include "gui/ChatBridge.hpp"
#include "gui/ModelPreflight.hpp"
#include "gui/TelemetryController.hpp"

#include <QCoreApplication>
#include <QDebug>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QSettings>
#include <QStringList>
#include <QVariant>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace ai = f1_pulse::ai;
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

auto to_qstring(const std::filesystem::path& path) -> QString
{
    const auto text = path.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<qsizetype>(text.size()));
}

/// The GUI's own default model (TASK-007 D7); the CLI keeps its 8B default.
constexpr auto default_model_name = "Llama-3.2-3B-Instruct-Q4_K_M.gguf";
constexpr auto default_race_relative = u8"data/raw/tracinginsights/2024/British Grand Prix/Race";

struct Defaults
{
    std::filesystem::path model;
    std::filesystem::path race;
    QStringList model_search_dirs; // a stored relative model path resolves here, never in the working directory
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
    // The executable's folder, then the repository this binary was built from (development builds).
    const auto repo_root = std::filesystem::path(F1_DEFAULT_MODEL_DIR).parent_path().make_preferred();
    return {
        find_upward(exe_dir, model_relative).value_or(std::filesystem::path(F1_DEFAULT_MODEL_DIR) / default_model_name),
        find_upward(exe_dir, race_relative).value_or(std::filesystem::path(F1_DEFAULT_RACE_DIR)),
        {to_qstring(exe_dir), to_qstring(repo_root)}};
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

/// The GUI's own model setup (TASK-008 deviation 4), with the user's context and threads. Called on the bridge's
/// loader thread.
auto make_engine_loader() -> gui::EngineLoader
{
    return [](const gui::ModelRequest& request) -> gui::LoadResult
    {
        auto engine = std::make_unique<ai::LlamaEngine>();
        const auto loaded = gui::load_model(*engine, request, gui::system_host_probe());
        if (!loaded)
        {
            return std::unexpected(loaded.error());
        }
        return gui::LoadedEngine{std::move(engine), gui::describe_configuration(*loaded), loaded->config.context_size};
    };
}

/// Makes the bundled Inter the application font. If it cannot be loaded, Qt keeps the system font and the reason is
/// only logged (E18).
void use_bundled_font()
{
    const int id = QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/InterVariable.ttf"));
    const auto families = id < 0 ? QStringList{} : QFontDatabase::applicationFontFamilies(id);
    if (families.isEmpty())
    {
        qWarning().noquote() << "font: the bundled Inter could not be loaded; using the system font";
        return;
    }
    constexpr int body_pixels = 13; // Theme.fontBody
    QFont font(families.first());
    font.setPixelSize(body_pixels);
    QGuiApplication::setFont(font);
    qInfo().noquote() << "font:" << families.first();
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

} // namespace

int main(int argc, char* argv[])
{
    // T5: application, then controllers, then the QML engine; destruction runs in reverse.
    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("F1Pulse"));
    QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/assets/app_icon_1024.png")));
    // Basic: every control is styled from Theme.qml; Material's own accent and ripple would fight the tokens.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    use_bundled_font();

    const auto defaults = resolve_defaults();
    const auto arguments = parse_arguments(QCoreApplication::arguments(), defaults);
    if (!arguments)
    {
        show_startup_error(QString::fromLatin1(usage));
        return 1;
    }
    // Settings outlive the bridge that reads them. INI in the user's configuration folder on every platform.
    QSettings store(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("F1Pulse"), QStringLiteral("F1Pulse"));
    const auto cores = config::inspect_hardware().effective_logical_cores.value_or(0);
    gui::AppSettings settings(store, {static_cast<int>(cores), to_qstring(defaults.model), defaults.model_search_dirs,
                                      QStringLiteral(F1_APP_VERSION), QStringLiteral(F1_GPU_BACKEND_NAME)});
    if (arguments->model)
    {
        // A model named on the command line becomes the stored choice, absolute so a later start finds it.
        std::error_code ignored;
        const auto absolute = std::filesystem::absolute(*arguments->model, ignored);
        settings.setModelPath(to_qstring(absolute.empty() ? *arguments->model : absolute));
    }
    qInfo().noquote() << "settings:" << store.fileName();
    qInfo().noquote() << "model:" << settings.modelSettings().path;
    qInfo().noquote() << "race:" << to_qstring(arguments->race);

    gui::ChatBridge chat(make_engine_loader(), settings);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &chat, [&chat] { chat.shutdown(); });

    gui::TelemetryController telemetry(arguments->race);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &telemetry, [&telemetry] { telemetry.shutdown(); });
    QObject::connect(&telemetry, &gui::TelemetryController::comparisonChanged, &chat, &gui::ChatBridge::setComparison);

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
                                 {QStringLiteral("telemetry"), QVariant::fromValue(&telemetry)},
                                 {QStringLiteral("settings"), QVariant::fromValue(&settings)}});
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
