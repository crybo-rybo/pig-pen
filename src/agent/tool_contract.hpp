/// @file tool_contract.hpp
/// @brief The reflected model-facing contract: annotated tool arguments, and
/// the checks that every argument and response type is one Scrydantic can
/// reflect.
///
/// Scry's codec, Scrydantic, derives closed JSON Schemas from these
/// declarations at compile time (P2996/P3394), strictly decodes incoming
/// arguments, and encodes the typed responses declared in tool_responses.hpp.
/// Adding or renaming a member or enumerator changes schema, decode, and encode
/// from its one declaration. Requires C++26 reflection: include it only from
/// pigpen_agent.
#pragma once

#include "core/tool_responses.hpp"
#include "world/world.hpp"

#include <cstdint>
#include <optional>
#include <scrydantic/scrydantic.hpp>
#include <utility>
#include <vector>

namespace pigpen::agent {

/// @brief Shared reflected input for tools that act along a cardinal
/// direction.
struct DirectionArguments {
  // clang-format off: keep the P3394 annotation visually separate from its type.
  [[=scrydantic::description{
      "Cardinal direction: north, south, east, or west"}]]
  world::Direction direction;
  // clang-format on
};

// clang-format off: clang-format would glue the class annotation to `struct`.
/// @brief Model-facing wire envelope for `move`: omits disengaged optionals
/// and carries the remaining per-turn tool call budget.
struct [[= scrydantic::skip_null]] MoveToolWireResponse {
  bool ok{};
  std::optional<world::ItemType> item_here{};
  world::Position position{};
  std::optional<world::MoveFailure> reason{};
  std::uint32_t calls_remaining_this_turn{};
};

/// @brief Model-facing wire envelope for `look`: sparse occupied items with
/// exact coordinates plus the remaining per-turn tool call budget.
struct [[= scrydantic::skip_null]] LookToolWireResponse {
  bool ok{};
  world::Direction direction{};
  std::vector<core::LookToolItem> items{};
  int wall_at_distance{};
  std::uint32_t calls_remaining_this_turn{};
};

/// @brief Model-facing wire envelope for `eat`: omits disengaged optionals
/// and carries the remaining per-turn tool call budget.
struct [[= scrydantic::skip_null]] EatToolWireResponse {
  bool ok{};
  std::optional<world::ItemType> ate{};
  std::optional<world::EatFailure> reason{};
  std::optional<int> reward{};
  std::optional<int> score{};
  std::uint32_t calls_remaining_this_turn{};
};
// clang-format on

[[nodiscard]] inline MoveToolWireResponse
to_wire(core::MoveToolResponse response,
        const std::uint32_t calls_remaining_this_turn) {
  return {
      .ok = response.ok,
      .item_here = response.item_here,
      .position = response.position,
      .reason = response.reason,
      .calls_remaining_this_turn = calls_remaining_this_turn,
  };
}

[[nodiscard]] inline LookToolWireResponse
to_wire(core::LookToolResponse response,
        const std::uint32_t calls_remaining_this_turn) {
  return {
      .ok = response.ok,
      .direction = response.direction,
      .items = std::move(response.items),
      .wall_at_distance = response.wall_at_distance,
      .calls_remaining_this_turn = calls_remaining_this_turn,
  };
}

[[nodiscard]] inline EatToolWireResponse
to_wire(core::EatToolResponse response,
        const std::uint32_t calls_remaining_this_turn) {
  return {
      .ok = response.ok,
      .ate = response.ate,
      .reason = response.reason,
      .reward = response.reward,
      .score = response.score,
      .calls_remaining_this_turn = calls_remaining_this_turn,
  };
}

static_assert(scrydantic::ToolArguments<DirectionArguments>);
static_assert(scrydantic::SupportedValue<core::MoveToolResponse>);
static_assert(scrydantic::SupportedValue<core::LookToolResponse>);
static_assert(scrydantic::SupportedValue<core::EatToolResponse>);
static_assert(scrydantic::SupportedValue<MoveToolWireResponse>);
static_assert(scrydantic::SupportedValue<LookToolWireResponse>);
static_assert(scrydantic::SupportedValue<EatToolWireResponse>);

} // namespace pigpen::agent
