/// @file tool_format.cpp
/// @brief Implementation of human-readable world-tool call formatting.
#include "ui/tool_format.hpp"

#include "world/world.hpp"

#include <cstddef>
#include <string>

namespace pigpen::ui {
namespace {

constexpr std::size_t max_inline_looked_items = 3U;

[[nodiscard]] std::string format_position(const world::Position position) {
  return "(" + std::to_string(position.x) + "," + std::to_string(position.y) +
         ")";
}

[[nodiscard]] std::string format_signed_reward(const int reward) {
  return (reward >= 0 ? "+" : "") + std::to_string(reward);
}

[[nodiscard]] std::string
format_looked_items(const std::vector<core::LookToolItem> &items) {
  if (items.empty()) {
    return "clear";
  }
  std::string result;
  const auto shown = std::min(items.size(), max_inline_looked_items);
  for (std::size_t index = 0; index < shown; ++index) {
    if (index > 0U) {
      result += ", ";
    }
    result += items[index].item + " " + format_position(items[index].position);
  }
  if (items.size() > shown) {
    result += ", +" + std::to_string(items.size() - shown) + " more";
  }
  return result;
}

} // namespace

ToolCallSummary summarize_tool_activity(const core::ToolActivity &activity) {
  ToolCallSummary summary{
      .action = std::string{core::tool_kind_name(activity.kind)},
      .ok = activity.succeeded(),
  };
  if (activity.direction) {
    summary.action += " ";
    summary.action += world::direction_name(*activity.direction);
  }

  switch (activity.kind) {
  case core::ToolKind::look:
    summary.detail = format_looked_items(activity.looked_items);
    break;
  case core::ToolKind::move:
    if (!activity.succeeded()) {
      summary.detail = "blocked at " + format_position(activity.before);
    } else {
      summary.detail = format_position(activity.after);
      if (activity.landed_item) {
        summary.detail += " on ";
        summary.detail += world::item_name(*activity.landed_item);
      }
    }
    break;
  case core::ToolKind::eat:
    if (!activity.succeeded()) {
      summary.detail = "nothing here";
    } else if (activity.eaten) {
      summary.detail =
          std::string{world::item_name(*activity.eaten)} + " (" +
          format_signed_reward(world::item_reward(*activity.eaten)) + ")";
    } else {
      summary.detail = "ok";
    }
    break;
  }
  return summary;
}

std::string format_tool_summary_line(const core::ToolActivity &activity) {
  const auto summary = summarize_tool_activity(activity);
  return summary.action + " -> " + summary.detail;
}

} // namespace pigpen::ui
