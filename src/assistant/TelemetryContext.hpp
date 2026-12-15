#pragma once

#include "telemetry/Telemetry.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace f1_pulse::assistant
{
struct DriverLabel
{
    std::optional<std::string> full_name;
    std::optional<std::string> team;
};

struct ContextLimits
{
    std::size_t max_diagnostics_per_lap = 8;
    std::size_t max_field_bytes = 64; // names, teams, diagnostic fields, relative file names
    std::size_t max_bytes = 4096;     // invariant checked by tests, never enforced by truncating the result
};

/// One block of a context. `lines` are the exact text lines of the block, its upper-case header included, without
/// line terminators; `title` is a short display name for the UI.
struct ContextSection
{
    std::string title;
    std::vector<std::string> lines;
};

/// A context split into sections. `text` is every section's lines, each ended by '\n', with one blank line between
/// sections; it is what the model receives.
struct ContextDoc
{
    std::vector<ContextSection> sections;
    std::string text;
};

/// Rules for the CLI's system message: answer only from CONTEXT and never invent data.
auto grounding_instructions() -> std::string_view;

enum class ContextMode
{
    Comparison, // lap A and lap B, deltas A minus B
    Solo,       // lap A only
};

enum class AnswerLanguage
{
    Auto, // the language of the question
    Ukrainian,
    English,
};

enum class Detail
{
    Brief,
    Balanced,
    Detailed,
};

struct AnswerStyle
{
    AnswerLanguage language = AnswerLanguage::Auto;
    Detail detail = Detail::Balanced;
};

/// Rules for the GUI's system message: the grounding rules for `mode`, the wet-track rule, then one language line
/// and one detail line. The context data lines never depend on the style.
auto system_instructions(ContextMode mode, AnswerStyle style) -> std::string;

/// Neutralizes control markers in `text`, then, if it is longer than `max_bytes`, cuts it at a UTF-8 code-point
/// boundary no later than `max_bytes` and appends "...". Applied to every string field rendered into a context.
auto bounded_field(std::string_view text, std::size_t max_bytes) -> std::string;

/// Renders a plain-text, bounded summary of `comparison` (A minus B) for the model, as sections.
/// Contains no samples, no JSON and no absolute paths. Missing values render as "unavailable".
/// Adds a Conditions section after Source from the laps' recorded rainfall: wet when either lap reports rainfall,
/// dry when every known value is dry, omitted when neither is known.
auto build_context_doc(const telemetry::LapComparison& comparison, const std::optional<DriverLabel>& a,
                       const std::optional<DriverLabel>& b, const ContextLimits& limits = {}) -> ContextDoc;

/// Single-driver context: the same sections for lap A alone, with no lap B and no Deltas.
auto build_context_doc(const telemetry::LapMetrics& lap, const std::optional<DriverLabel>& label,
                       const ContextLimits& limits = {}) -> ContextDoc;

/// The CLI's context: the comparison sections without Conditions, kept byte-identical (see the golden test).
auto build_comparison_context(const telemetry::LapComparison& comparison, const std::optional<DriverLabel>& a,
                              const std::optional<DriverLabel>& b, const ContextLimits& limits = {}) -> std::string;
} // namespace f1_pulse::assistant
