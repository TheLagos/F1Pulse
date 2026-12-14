#pragma once

#include <cstddef>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace f1_pulse::assistant
{
/// Estimated token count of `bytes` bytes of prompt text: bytes / 2.5 plus a 10 % margin, rounded up.
/// A heuristic for budgeting only; the engine still reports a real context overflow.
auto estimate_tokens(std::size_t bytes) -> std::size_t;

/// One answered exchange.
struct Turn
{
    std::string question;
    std::string answer;
};

enum class PromptError
{
    ContextOverflow, // the system turn, the context and the question alone do not fit
};

struct BuiltPrompt
{
    std::string prompt;             // Llama 3 formatted, ending with an open assistant turn
    std::size_t history_turns{};    // how many of the newest turns it includes
    std::size_t estimated_tokens{}; // estimate_tokens(prompt.size())
};

/// One multi-turn chat about a single context. Holds the system text, the context and the answered turns;
/// a question is added with add_turn() only once it has a usable answer. Not thread-safe.
class Conversation
{
  public:
    void set_system(std::string system);
    void set_context(std::string context);
    void add_turn(std::string question, std::string answer);

    /// Builds the prompt for `question` with at most `max_history` of the newest turns, dropping the oldest pairs
    /// until the estimate plus `answer_budget` fits in `n_ctx` tokens. ContextOverflow only when it does not fit
    /// without any history.
    auto build_prompt(std::string_view question, std::size_t n_ctx, std::size_t answer_budget,
                      std::size_t max_history) const -> std::expected<BuiltPrompt, PromptError>;

    /// Builds the prompt for `question` from the context alone and, if it fits, forgets every earlier turn.
    /// On ContextOverflow the turns are kept.
    auto retry_without_older(std::string_view question, std::size_t n_ctx, std::size_t answer_budget)
        -> std::expected<BuiltPrompt, PromptError>;

    /// Forgets every turn; the system text and the context stay.
    void clear();

    auto turns() const -> std::span<const Turn>;

  private:
    auto format(std::string_view question, std::size_t history) const -> std::string;

    std::string m_system;
    std::string m_context;
    std::vector<Turn> m_turns;
};
} // namespace f1_pulse::assistant
