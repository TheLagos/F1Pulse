#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace f1_pulse::assistant
{
enum class Role
{
    System,
    User,
    Assistant,
};

struct Message
{
    Role role;
    std::string text;
};

/// Replaces every "<|" with "< |" in one pass, so no text can form a Llama 3 special-token marker.
/// Touches ASCII bytes only, so it is UTF-8-safe; idempotent, and the result never contains "<|".
auto neutralize_control_markers(std::string_view text) -> std::string;

/// Renders messages in the Llama 3.x Instruct template and opens the assistant turn.
/// Every message text is neutralized. No <|begin_of_text|>: the engine adds BOS during tokenization.
auto format_llama3(std::span<const Message> messages) -> std::string;

/// Stop sequences that end a Llama 3.x assistant turn.
auto llama3_stop_sequences() -> std::vector<std::string>;
} // namespace f1_pulse::assistant
