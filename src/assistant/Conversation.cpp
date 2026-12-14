#include "assistant/Conversation.hpp"

#include "assistant/PromptFormat.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace f1_pulse::assistant
{
auto estimate_tokens(std::size_t bytes) -> std::size_t
{
    // bytes / 2.5 * 1.1 = bytes * 11 / 25, rounded up; split to avoid overflowing the product.
    const auto whole = bytes / 25;
    const auto rest = bytes % 25;
    return whole * 11 + (rest * 11 + 24) / 25;
}

void Conversation::set_system(std::string system)
{
    m_system = std::move(system);
}

void Conversation::set_context(std::string context)
{
    m_context = std::move(context);
}

void Conversation::add_turn(std::string question, std::string answer)
{
    m_turns.push_back({std::move(question), std::move(answer)});
}

auto Conversation::format(std::string_view question, std::size_t history) const -> std::string
{
    std::vector<Message> messages;
    messages.reserve(2 * history + 2);
    messages.push_back({Role::System, m_system + "\n\nCONTEXT\n" + m_context});
    for (auto turn = m_turns.end() - static_cast<std::ptrdiff_t>(history); turn != m_turns.end(); ++turn)
    {
        messages.push_back({Role::User, turn->question});
        messages.push_back({Role::Assistant, turn->answer});
    }
    messages.push_back({Role::User, std::string(question)});
    return format_llama3(messages);
}

auto Conversation::build_prompt(std::string_view question, std::size_t n_ctx, std::size_t answer_budget,
                                std::size_t max_history) const -> std::expected<BuiltPrompt, PromptError>
{
    if (answer_budget >= n_ctx)
    {
        return std::unexpected(PromptError::ContextOverflow);
    }
    const auto room = n_ctx - answer_budget;
    for (auto history = std::min(max_history, m_turns.size());; --history)
    {
        auto prompt = format(question, history);
        const auto tokens = estimate_tokens(prompt.size());
        if (tokens <= room)
        {
            return BuiltPrompt{std::move(prompt), history, tokens};
        }
        if (history == 0)
        {
            return std::unexpected(PromptError::ContextOverflow);
        }
    }
}

auto Conversation::retry_without_older(std::string_view question, std::size_t n_ctx, std::size_t answer_budget)
    -> std::expected<BuiltPrompt, PromptError>
{
    auto built = build_prompt(question, n_ctx, answer_budget, 0);
    if (built)
    {
        clear(); // only once the retry can go ahead: a failed retry keeps the chat's history
    }
    return built;
}

void Conversation::clear()
{
    m_turns.clear();
}

auto Conversation::turns() const -> std::span<const Turn>
{
    return m_turns;
}
} // namespace f1_pulse::assistant
