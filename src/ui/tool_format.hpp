/// @file tool_format.hpp
/// @brief Human-readable formatting for decoded world-tool calls.
#pragma once

#include "core/events.hpp"

#include <string>

namespace pigpen::ui {

/// @brief Structured summary of one decoded tool call for compact UI display.
struct ToolCallSummary {
  /// Short verb + direction, e.g. "look north", "move east", "eat".
  std::string action{};
  /// Human-readable outcome, e.g. "berry (5,7)", "(6,5) on apple", "berry
  /// (+1)".
  std::string detail{};
  /// False when the call failed (blocked by wall, nothing to eat).
  bool ok{true};
};

/// @brief Formats one decoded tool activity into a concise, human-friendly
/// action and outcome pair without parsing raw JSON.
[[nodiscard]] ToolCallSummary
summarize_tool_activity(const core::ToolActivity &activity);

/// @brief Formats one decoded tool activity as a single line
/// ("<action> -> <detail>").
[[nodiscard]] std::string
format_tool_summary_line(const core::ToolActivity &activity);

} // namespace pigpen::ui
