#include "ai/LlamaEngine.hpp"
#include "cli/Setup.hpp"
#include "configurator/BackendInspector.hpp"
#include "configurator/HardwareInspector.hpp"

#include <condition_variable>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <thread>
#include <variant>

#ifdef _WIN32
#include "cli/WindowsConsole.hpp"
#else
#include <unistd.h>
#endif

namespace ai = f1_pulse::ai;
namespace cli = f1_pulse::cli;
namespace config = f1_pulse::config;

namespace
{
/// Thread-safe queue: the generation thread pushes events, the main thread pops them.
class EventQueue
{
  public:
    void push(ai::GenerationEvent event)
    {
        {
            std::lock_guard lock(m_mutex);
            m_events.push(std::move(event));
        }
        m_cv.notify_one();
    }

    auto pop() -> ai::GenerationEvent
    {
        std::unique_lock lock(m_mutex);
        m_cv.wait(lock, [this] { return !m_events.empty(); });
        auto event = std::move(m_events.front());
        m_events.pop();
        return event;
    }

  private:
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::queue<ai::GenerationEvent> m_events;
};

/// Llama 3.x chat template. BOS is NOT written here: tokenize(add_special = true) adds it.
auto build_llama3_prompt(const std::string& user_message) -> std::string
{
    return "<|start_header_id|>system<|end_header_id|>\n\n"
           "You are Rookie, a concise and helpful assistant.<|eot_id|>"
           "<|start_header_id|>user<|end_header_id|>\n\n" +
           user_message +
           "<|eot_id|>"
           "<|start_header_id|>assistant<|end_header_id|>\n\n";
}

/// Prints events until a terminal one (Done / Cancelled / Failed) arrives.
auto print_events(EventQueue& queue) -> void
{
    while (true)
    {
        const auto event = queue.pop();

        if (const auto* chunk = std::get_if<ai::TextChunk>(&event))
        {
            std::cout << chunk->text << std::flush;
        }
        else if (std::holds_alternative<ai::Done>(event))
        {
            std::cout << "\n";
            return;
        }
        else if (std::holds_alternative<ai::Cancelled>(event))
        {
            std::cout << "\n[cancelled]\n";
            return;
        }
        else if (const auto* failed = std::get_if<ai::Failed>(&event))
        {
            std::cout << "\n[error] " << failed->error.message << "\n";
            return;
        }
    }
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

    const auto model = argc > 1 ? std::optional{std::filesystem::path(argv[1])} : std::nullopt;

    ai::LlamaEngine engine;
    const auto status = cli::run_setup(
        engine, model, default_model_path(), has_interactive_terminal(),
        [] { return cli::SetupResources{config::inspect_hardware(), config::inspect_backends()}; },
        [] { return config::inspect_hardware().effective_available_ram; }, std::cin, std::cout, std::cerr);
    if (status != cli::StartupStatus::Ready)
    {
        return status == cli::StartupStatus::Cancelled ? 0 : 1;
    }
    std::cout << "Model loaded. Type 'exit' to quit.\n";

    const ai::SamplingParams params;
    std::string input;

    while (true)
    {
        std::cout << "\nYou >> ";

        if (!std::getline(std::cin, input) || input == "exit")
        {
            break;
        }

        if (input.empty())
        {
            continue;
        }

        EventQueue queue;
        const std::string prompt = build_llama3_prompt(input);

        // Declared last: destroyed first, so the thread is joined before queue/prompt die.
        std::jthread worker(
            [&](std::stop_token stoken)
            {
                engine.infer(prompt, [&queue](const ai::GenerationEvent& event) { queue.push(event); }, stoken, params);
            });

        std::cout << "Rookie >> ";
        print_events(queue);
    }

    return 0;
}
