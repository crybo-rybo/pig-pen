/// @file prompt.hpp
/// @brief Builders for the system prompt and the per-turn automatic nudge.
///
/// Both render the templates in PromptTemplates. The system prompt derives
/// from Config; per-turn nudges also use recorded turn feedback and
/// separately labelled human guidance.
#pragma once

#include "core/config.hpp"
#include "core/prompt_templates.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace pigpen::core {

/// @brief Checks every template against the placeholders it may use.
/// @return An error that names the field, such as
/// `prompts.limits: unmatched '{' at offset 41`.
/// @note After validation succeeds, rendering cannot fail.
[[nodiscard]] std::expected<void, std::string>
validate_prompts(const PromptTemplates &prompts);

/// @brief Builds the stable embodiment and experiment instructions for one
/// episode from `config.prompts`.
/// @note The Config visibility flags select which sections appear; with
/// `known_item_values` off the default text never shows the reward table.
[[nodiscard]] std::string build_system_prompt(const Config &config);

/// @brief The facts that one turn prompt reports.
struct TurnPromptInput {
  std::uint32_t turn{};
  std::uint32_t turn_budget{};
  std::uint32_t max_tool_rounds{};
  /// Appended exactly as written; never expanded as a template.
  std::string_view human_input{};
  /// Appends a correction requiring a decoded world-tool invocation after a
  /// turn that produced none.
  bool recover_zero_tool_turn{false};
  /// Calls dropped at the previous round cap.
  std::size_t unexecuted_tool_calls{};
};

/// @brief Builds the bounded automatic nudge for an episode turn.
///
/// The order is fixed: turn instructions, the zero-tool correction, the
/// round-limit notice, then the guidance header and the human guidance.
[[nodiscard]] std::string build_turn_prompt(const PromptTemplates &prompts,
                                            const TurnPromptInput &input);

} // namespace pigpen::core
