/// @file tool_format_tests.cpp
/// @brief Covers human-friendly formatting of decoded world-tool calls.

#include "ui/tool_format.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE(
    "look summaries format clear, sparse, truncated, and opaque results") {
  pigpen::core::ToolActivity clear{
      .kind = pigpen::core::ToolKind::look,
      .outcome = pigpen::core::ToolOutcome::succeeded,
      .direction = pigpen::world::Direction::north,
  };
  const auto clear_summary = pigpen::ui::summarize_tool_activity(clear);
  CHECK(clear_summary.action == "look north");
  CHECK(clear_summary.detail == "clear");
  CHECK(clear_summary.ok);
  CHECK(pigpen::ui::format_tool_summary_line(clear) == "look north -> clear");

  pigpen::core::ToolActivity spotted{
      .kind = pigpen::core::ToolKind::look,
      .outcome = pigpen::core::ToolOutcome::succeeded,
      .direction = pigpen::world::Direction::west,
      .looked_items =
          {
              {.distance = 2, .position = {.x = 4, .y = 9}, .item = "truffle"},
              {.distance = 5,
               .position = {.x = 1, .y = 9},
               .item = "something"},
          },
  };
  CHECK(pigpen::ui::format_tool_summary_line(spotted) ==
        "look west -> truffle (4,9), something (1,9)");

  pigpen::core::ToolActivity crowded{
      .kind = pigpen::core::ToolKind::look,
      .outcome = pigpen::core::ToolOutcome::succeeded,
      .direction = pigpen::world::Direction::east,
      .looked_items =
          {
              {.distance = 1, .position = {.x = 1, .y = 5}, .item = "berry"},
              {.distance = 2, .position = {.x = 2, .y = 5}, .item = "apple"},
              {.distance = 3, .position = {.x = 3, .y = 5}, .item = "truffle"},
              {.distance = 4,
               .position = {.x = 4, .y = 5},
               .item = "toadstool"},
          },
  };
  CHECK(pigpen::ui::format_tool_summary_line(crowded) ==
        "look east -> berry (1,5), apple (2,5), truffle (3,5), +1 more");
}

TEST_CASE("move summaries report destination, landed items, and wall blocks") {
  pigpen::core::ToolActivity empty_step{
      .kind = pigpen::core::ToolKind::move,
      .outcome = pigpen::core::ToolOutcome::succeeded,
      .before = {.x = 5, .y = 5},
      .after = {.x = 6, .y = 5},
      .direction = pigpen::world::Direction::east,
  };
  CHECK(pigpen::ui::format_tool_summary_line(empty_step) ==
        "move east -> (6,5)");

  pigpen::core::ToolActivity onto_item{
      .kind = pigpen::core::ToolKind::move,
      .outcome = pigpen::core::ToolOutcome::succeeded,
      .before = {.x = 6, .y = 8},
      .after = {.x = 6, .y = 9},
      .direction = pigpen::world::Direction::north,
      .landed_item = pigpen::world::ItemType::berry,
  };
  CHECK(pigpen::ui::format_tool_summary_line(onto_item) ==
        "move north -> (6,9) on berry");

  pigpen::core::ToolActivity blocked{
      .kind = pigpen::core::ToolKind::move,
      .outcome = pigpen::core::ToolOutcome::blocked_by_wall,
      .before = {.x = 9, .y = 5},
      .after = {.x = 9, .y = 5},
      .direction = pigpen::world::Direction::east,
  };
  const auto blocked_summary = pigpen::ui::summarize_tool_activity(blocked);
  CHECK_FALSE(blocked_summary.ok);
  CHECK(blocked_summary.action == "move east");
  CHECK(blocked_summary.detail == "blocked at (9,5)");
}

TEST_CASE("eat summaries report signed rewards and empty failures") {
  pigpen::core::ToolActivity ate_truffle{
      .kind = pigpen::core::ToolKind::eat,
      .outcome = pigpen::core::ToolOutcome::succeeded,
      .eaten = pigpen::world::ItemType::truffle,
  };
  CHECK(pigpen::ui::format_tool_summary_line(ate_truffle) ==
        "eat -> truffle (+10)");

  pigpen::core::ToolActivity ate_toadstool{
      .kind = pigpen::core::ToolKind::eat,
      .outcome = pigpen::core::ToolOutcome::succeeded,
      .eaten = pigpen::world::ItemType::toadstool,
  };
  CHECK(pigpen::ui::format_tool_summary_line(ate_toadstool) ==
        "eat -> toadstool (-5)");

  pigpen::core::ToolActivity missed{
      .kind = pigpen::core::ToolKind::eat,
      .outcome = pigpen::core::ToolOutcome::nothing_to_eat,
  };
  const auto missed_summary = pigpen::ui::summarize_tool_activity(missed);
  CHECK_FALSE(missed_summary.ok);
  CHECK(missed_summary.action == "eat");
  CHECK(missed_summary.detail == "nothing here");
}
