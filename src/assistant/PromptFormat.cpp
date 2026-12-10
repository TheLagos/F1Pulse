#include "assistant/PromptFormat.hpp"

#include <utility>

namespace f1_pulse::assistant
{
namespace
{
auto role_name(Role role) -> std::string_view
{
    switch (role)
    {
    case Role::System:
        return "system";
    case Role::User:
        return "user";
    case Role::Assistant:
        return "assistant";
    }
    std::unreachable();
}

void append_header(std::string& out, Role role)
{
    out += "<|start_header_id|>";
    out += role_name(role);
    out += "<|end_header_id|>\n\n";
}
} // namespace

auto neutralize_control_markers(std::string_view text) -> std::string
{
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        out += text[i];
        if (text[i] == '<' && i + 1 < text.size() && text[i + 1] == '|')
        {
            out += ' ';
        }
    }
    return out;
}

auto format_llama3(std::span<const Message> messages) -> std::string
{
    std::string out;
    for (const auto& message : messages)
    {
        append_header(out, message.role);
        out += neutralize_control_markers(message.text);
        out += "<|eot_id|>";
    }
    append_header(out, Role::Assistant);
    return out;
}

auto llama3_stop_sequences() -> std::vector<std::string>
{
    return {"<|eot_id|>", "<|start_header_id|>"};
}
} // namespace f1_pulse::assistant
