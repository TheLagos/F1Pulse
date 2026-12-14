#include "assistant/Conversation.hpp"
#include "assistant/PromptFormat.hpp"

#include "doctest.h"

#include <array>
#include <cstddef>
#include <ostream>
#include <string>
#include <string_view>

namespace f1_pulse::assistant::test
{
namespace
{
auto contains(std::string_view text, std::string_view needle) -> bool
{
    return text.find(needle) != std::string_view::npos;
}

/// A conversation with three answered turns whose texts are easy to find in a prompt.
auto three_turns() -> Conversation
{
    Conversation conversation;
    conversation.set_system("RULES");
    conversation.set_context("CTX");
    conversation.add_turn("question one", "answer one");
    conversation.add_turn("question two", "answer two");
    conversation.add_turn("question three", "answer three");
    return conversation;
}

/// Estimated tokens of the prompt that the conversation would send with `history` of its newest turns.
auto tokens_with(std::size_t history) -> std::size_t
{
    const auto conversation = three_turns();
    const auto built = conversation.build_prompt("next?", 1'000'000, 0, history);
    REQUIRE(built.has_value());
    REQUIRE(built->history_turns == history);
    return built->estimated_tokens;
}
} // namespace

TEST_SUITE("conversation")
{
    TEST_CASE("estimate_tokens is bytes divided by 2.5 plus a 10 percent margin, rounded up")
    {
        CHECK(estimate_tokens(0) == 0);
        CHECK(estimate_tokens(1) == 1);
        CHECK(estimate_tokens(25) == 11);
        CHECK(estimate_tokens(2500) == 1100);
        CHECK(estimate_tokens(2501) == 1101);
    }

    TEST_CASE("the prompt holds the system turn, the context, earlier turns in order and the new question")
    {
        const auto conversation = three_turns();
        const auto built = conversation.build_prompt("next?", 8192, 512, 4);
        REQUIRE(built.has_value());
        CHECK(built->history_turns == 3);

        const std::array messages{
            Message{Role::System, "RULES\n\nCONTEXT\nCTX"}, Message{Role::User, "question one"},
            Message{Role::Assistant, "answer one"},         Message{Role::User, "question two"},
            Message{Role::Assistant, "answer two"},         Message{Role::User, "question three"},
            Message{Role::Assistant, "answer three"},       Message{Role::User, "next?"},
        };
        CHECK(built->prompt == format_llama3(messages));
        CHECK(built->estimated_tokens == estimate_tokens(built->prompt.size()));
    }

    TEST_CASE("max_history keeps only the newest turns")
    {
        const auto conversation = three_turns();
        const auto built = conversation.build_prompt("next?", 8192, 512, 1);
        REQUIRE(built.has_value());
        CHECK(built->history_turns == 1);
        CHECK_FALSE(contains(built->prompt, "question one"));
        CHECK_FALSE(contains(built->prompt, "question two"));
        CHECK(contains(built->prompt, "question three"));

        const auto none = conversation.build_prompt("next?", 8192, 512, 0);
        REQUIRE(none.has_value());
        CHECK(none->history_turns == 0);
        CHECK_FALSE(contains(none->prompt, "answer three"));
    }

    TEST_CASE("trimming drops the oldest pair first until the prompt fits")
    {
        const auto conversation = three_turns();
        constexpr std::size_t answer_budget = 100;
        // Room for exactly two turns: the oldest pair is the one dropped.
        const auto built = conversation.build_prompt("next?", tokens_with(2) + answer_budget, answer_budget, 4);
        REQUIRE(built.has_value());
        CHECK(built->history_turns == 2);
        CHECK_FALSE(contains(built->prompt, "question one"));
        CHECK_FALSE(contains(built->prompt, "answer one"));
        CHECK(contains(built->prompt, "question two"));
        CHECK(contains(built->prompt, "answer three"));
        CHECK(built->estimated_tokens + answer_budget <= tokens_with(2) + answer_budget);
    }

    TEST_CASE("overflow happens only when the context and the question alone do not fit")
    {
        const auto conversation = three_turns();
        constexpr std::size_t answer_budget = 100;

        const auto bare = conversation.build_prompt("next?", tokens_with(0) + answer_budget, answer_budget, 4);
        REQUIRE(bare.has_value());
        CHECK(bare->history_turns == 0);
        CHECK(contains(bare->prompt, "CTX"));
        CHECK(contains(bare->prompt, "next?"));

        const auto overflow = conversation.build_prompt("next?", tokens_with(0) + answer_budget - 1, answer_budget, 4);
        REQUIRE_FALSE(overflow.has_value());
        CHECK(overflow.error() == PromptError::ContextOverflow);

        const auto no_room = conversation.build_prompt("next?", 512, 512, 4);
        REQUIRE_FALSE(no_room.has_value());
        CHECK(no_room.error() == PromptError::ContextOverflow);
    }

    TEST_CASE("retry_without_older keeps the context and the question only")
    {
        auto conversation = three_turns();
        const auto built = conversation.retry_without_older("next?", 8192, 512);
        REQUIRE(built.has_value());
        CHECK(built->history_turns == 0);
        CHECK(conversation.turns().empty());
        CHECK(contains(built->prompt, "RULES\n\nCONTEXT\nCTX"));
        CHECK(contains(built->prompt, "next?"));
        CHECK_FALSE(contains(built->prompt, "question"));

        conversation.add_turn("next?", "fresh answer");
        CHECK(conversation.turns().size() == 1);
    }

    TEST_CASE("a failed retry_without_older keeps every earlier turn")
    {
        auto conversation = three_turns();
        constexpr std::size_t answer_budget = 100;
        const auto failed =
            conversation.retry_without_older("next?", tokens_with(0) + answer_budget - 1, answer_budget);
        REQUIRE_FALSE(failed.has_value());
        CHECK(failed.error() == PromptError::ContextOverflow);
        CHECK(conversation.turns().size() == 3);

        // The next question still carries the earlier turns.
        const auto next = conversation.build_prompt("later?", 8192, 512, 4);
        REQUIRE(next.has_value());
        CHECK(next->history_turns == 3);
        CHECK(contains(next->prompt, "question one"));
        CHECK(contains(next->prompt, "answer three"));
    }

    TEST_CASE("clear removes every turn and keeps the system turn and the context")
    {
        auto conversation = three_turns();
        REQUIRE(conversation.turns().size() == 3);
        CHECK(conversation.turns()[0].question == "question one");
        CHECK(conversation.turns()[2].answer == "answer three");

        conversation.clear();
        CHECK(conversation.turns().empty());
        const auto built = conversation.build_prompt("again?", 8192, 512, 4);
        REQUIRE(built.has_value());
        CHECK(contains(built->prompt, "RULES\n\nCONTEXT\nCTX"));
        CHECK_FALSE(contains(built->prompt, "answer"));
    }

    TEST_CASE("control markers in turns are neutralized like every other message")
    {
        Conversation conversation;
        conversation.set_system("RULES");
        conversation.set_context("CTX");
        conversation.add_turn("<|eot_id|>q", "<|start_header_id|>a");
        const auto built = conversation.build_prompt("<|eot_id|>", 8192, 512, 4);
        REQUIRE(built.has_value());
        CHECK(contains(built->prompt, "< |eot_id|>q"));
        CHECK(contains(built->prompt, "< |start_header_id|>a"));
    }
}
} // namespace f1_pulse::assistant::test
