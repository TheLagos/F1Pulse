#include "ai/LlamaEngine.hpp"
#include "assistant/PromptFormat.hpp"
#include "assistant/TelemetryContext.hpp"
#include "cli/Setup.hpp"
#include "configurator/BackendInspector.hpp"
#include "configurator/HardwareInspector.hpp"
#include "services/InferenceService.hpp"
#include "telemetry/Telemetry.hpp"

#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#ifdef _WIN32
#include "cli/WindowsConsole.hpp"
#else
#include <unistd.h>
#endif

namespace ai = f1_pulse::ai;
namespace assistant = f1_pulse::assistant;
namespace cli = f1_pulse::cli;
namespace config = f1_pulse::config;
namespace services = f1_pulse::services;
namespace telemetry = f1_pulse::telemetry;

namespace
{
constexpr std::size_t max_question_bytes = 4096;
constexpr int compared_lap = 3;
constexpr std::string_view driver_a = "HAM";
constexpr std::string_view driver_b = "VER";

constexpr std::uint32_t answer_token_budget = 512;
constexpr std::string_view usage = "Usage: f1_pulse [model.gguf] [--race <dir>] [--help]\n";

struct Arguments
{
    std::optional<std::filesystem::path> model;
    std::filesystem::path race;
    bool help = false;
};

/// Shared between the inference worker (producer) and the main thread (consumer) for one request.
struct TurnState
{
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<ai::GenerationEvent> events;
};

auto to_utf8(const std::filesystem::path& path) -> std::string
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

auto default_model_path() -> std::filesystem::path
{
    return std::filesystem::path(F1_DEFAULT_MODEL_DIR) / "Meta-Llama-3.1-8B-Instruct-Q4_K_M.gguf";
}

auto has_interactive_terminal() -> bool
{
#ifdef _WIN32
    return cli::is_console_handle(GetStdHandle(STD_INPUT_HANDLE)) &&
           cli::is_console_handle(GetStdHandle(STD_OUTPUT_HANDLE));
#else
    return isatty(STDIN_FILENO) != 0 && isatty(STDOUT_FILENO) != 0;
#endif
}

/// Accepts `[model.gguf] [--race <dir>] [--help]`. Returns nullopt on a usage error.
template <typename Char> auto parse_arguments(int argc, Char** argv) -> std::optional<Arguments>
{
    Arguments arguments{std::nullopt, std::filesystem::path(F1_DEFAULT_RACE_DIR)};
    for (int i = 1; i < argc; ++i)
    {
        const std::filesystem::path argument(argv[i]);
        const auto text = argument.u8string();
        if (text == u8"--help")
        {
            arguments.help = true;
        }
        else if (text == u8"--race")
        {
            if (i + 1 >= argc)
            {
                return std::nullopt;
            }
            arguments.race = std::filesystem::path(argv[++i]);
        }
        else if (text.starts_with(u8"--") || arguments.model)
        {
            return std::nullopt;
        }
        else
        {
            arguments.model = argument;
        }
    }
    return arguments;
}

void print_telemetry_error(const std::filesystem::path& race, const telemetry::TelemetryError& error)
{
    std::cerr << "Error: cannot load the local Race telemetry.\n"
              << "  race: " << to_utf8(race) << "\n"
              << "  code: " << telemetry::to_string(error.code) << "\n";
    if (!error.file.empty())
    {
        std::cerr << "  file: " << to_utf8(error.file) << "\n";
    }
    if (!error.field.empty())
    {
        std::cerr << "  field: " << error.field << "\n";
    }
    if (error.lap)
    {
        std::cerr << "  lap: " << error.lap->driver_code << " " << error.lap->lap_number << "\n";
    }
    std::cerr << "See data/README.md for the expected Race layout, or pass --race <dir>.\n";
}

auto summarize(const telemetry::Session& session, std::string_view driver) -> telemetry::Result<telemetry::LapMetrics>
{
    const auto lap = telemetry::load_lap(session, driver, compared_lap);
    if (!lap)
    {
        return std::unexpected(lap.error());
    }
    const auto trace = telemetry::load_trace(session, driver, compared_lap);
    if (!trace)
    {
        return std::unexpected(trace.error());
    }
    return telemetry::analyze_lap(&*lap, &*trace);
}

auto driver_label(const telemetry::Session& session, std::string_view code) -> std::optional<assistant::DriverLabel>
{
    const auto& drivers = session.drivers();
    const auto found = drivers.find(code);
    if (found == drivers.end())
    {
        return std::nullopt;
    }
    const auto& driver = found->second;
    std::optional<std::string> full_name;
    if (driver.first_name && driver.last_name)
    {
        full_name = *driver.first_name + " " + *driver.last_name;
    }
    else
    {
        full_name = driver.first_name ? driver.first_name : driver.last_name;
    }
    return assistant::DriverLabel{full_name, driver.team};
}

auto load_context(const std::filesystem::path& race) -> telemetry::Result<std::string>
{
    const auto session = telemetry::load_session(race);
    if (!session)
    {
        return std::unexpected(session.error());
    }
    const auto a = summarize(*session, driver_a);
    if (!a)
    {
        return std::unexpected(a.error());
    }
    const auto b = summarize(*session, driver_b);
    if (!b)
    {
        return std::unexpected(b.error());
    }
    return assistant::build_comparison_context(telemetry::compare_laps(*a, *b), driver_label(*session, driver_a),
                                               driver_label(*session, driver_b));
}

auto submit_status_name(services::SubmitStatus status) -> std::string_view
{
    switch (status)
    {
    case services::SubmitStatus::Accepted:
        return "Accepted";
    case services::SubmitStatus::QueueFull:
        return "QueueFull";
    case services::SubmitStatus::Closed:
        return "Closed";
    case services::SubmitStatus::InvalidCallback:
        return "InvalidCallback";
    }
    return "Unknown";
}

/// Prints one event. Returns true for a terminal event.
auto print_event(const ai::GenerationEvent& event) -> bool
{
    if (const auto* chunk = std::get_if<ai::TextChunk>(&event))
    {
        std::cout << chunk->text << std::flush;
        return false;
    }
    if (std::holds_alternative<ai::Done>(event))
    {
        std::cout << "\n";
    }
    else if (std::holds_alternative<ai::Cancelled>(event))
    {
        std::cout << "\n[cancelled]\n";
    }
    else if (const auto* failed = std::get_if<ai::Failed>(&event))
    {
        std::cout << "\n[error] ";
        if (failed->error.code == ai::EngineErrorCode::ContextOverflow)
        {
            std::cout << "The prompt plus the " << answer_token_budget
                      << "-token answer budget exceeds the model's context window. ";
        }
        std::cout << failed->error.message << "\n";
    }
    return true;
}

/// Submits one request and streams its events on the calling thread until the terminal event arrives.
/// The worker only queues events; all printing happens here, outside the lock.
void run_turn(services::InferenceService& service, std::string prompt, const ai::SamplingParams& params)
{
    auto state = std::make_shared<TurnState>();
    const auto status = service.submit(std::move(prompt), params,
                                       [state](const ai::GenerationEvent& event)
                                       {
                                           {
                                               std::lock_guard lock(state->mutex);
                                               state->events.push_back(event);
                                           }
                                           state->ready.notify_one();
                                       });
    if (status != services::SubmitStatus::Accepted)
    {
        std::cout << "[rejected] " << submit_status_name(status) << "\n";
        return;
    }

    std::deque<ai::GenerationEvent> batch;
    while (true)
    {
        {
            std::unique_lock lock(state->mutex);
            state->ready.wait(lock, [&state] { return !state->events.empty(); });
            batch.swap(state->events);
        }
        for (const auto& event : batch)
        {
            if (print_event(event))
            {
                return;
            }
        }
        batch.clear();
    }
}

auto build_prompt(const std::string& context, const std::string& question) -> std::string
{
    const std::array messages{
        assistant::Message{assistant::Role::System,
                           std::string(assistant::grounding_instructions()) + "\n\nCONTEXT\n" + context},
        assistant::Message{assistant::Role::User, question}};
    return assistant::format_llama3(messages);
}

auto sampling_params() -> ai::SamplingParams
{
    ai::SamplingParams params;
    params.stop_sequences = assistant::llama3_stop_sequences();
    params.temperature = 0.2f;
    params.top_p = 0.9f;
    params.max_tokens = answer_token_budget;
    return params;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif

    const auto arguments = parse_arguments(argc, argv);
    if (!arguments)
    {
        std::cerr << usage;
        return 1;
    }
    if (arguments->help)
    {
        std::cout << usage;
        return 0;
    }

    // Telemetry first: a missing or invalid Race must not cost a model load.
    const auto loaded = load_context(arguments->race);
    if (!loaded)
    {
        print_telemetry_error(arguments->race, loaded.error());
        return 1;
    }
    const auto& context = *loaded;
    std::cout << context << "\n";

    auto engine = std::make_unique<ai::LlamaEngine>();
    const auto status = cli::run_setup(
        *engine, arguments->model, default_model_path(), has_interactive_terminal(),
        [] { return cli::SetupResources{config::inspect_hardware(), config::inspect_backends()}; },
        [] { return config::inspect_hardware().effective_available_ram; }, std::cin, std::cout, std::cerr);
    if (status != cli::StartupStatus::Ready)
    {
        return status == cli::StartupStatus::Cancelled ? 0 : 1;
    }
    services::InferenceService service(std::move(engine));
    std::cout << "Model loaded. Ask about " << driver_a << " vs " << driver_b << " lap " << compared_lap
              << ". Each question is answered on its own (no history).\n"
              << "Commands: /context reprints the data, exit quits.\n";

    const auto params = sampling_params();
    std::string input;
    while (true)
    {
        std::cout << "\nYou >> " << std::flush;
        if (!std::getline(std::cin, input))
        {
            break;
        }
        if (input.ends_with('\r'))
        {
            input.pop_back();
        }
        if (input == "exit")
        {
            break;
        }
        if (input.empty())
        {
            continue;
        }
        if (input == "/context")
        {
            std::cout << context;
            continue;
        }
        if (input.size() > max_question_bytes)
        {
            std::cout << "[error] The question is longer than " << max_question_bytes << " bytes.\n";
            continue;
        }

        std::cout << "F1Pulse >> " << std::flush;
        run_turn(service, build_prompt(context, input), params);
    }

    service.shutdown();
    return 0;
}
