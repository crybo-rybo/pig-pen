/// @file tool_responses.hpp
/// @brief The typed results of the world tools, as the model receives them.
///
/// These are plain C++23 aggregates: no annotation is needed to describe them,
/// so they live outside the reflection layer. harnesscpp's codec reflects over
/// them in tool_contract.hpp, and their member and enumerator names are the
/// JSON the model sees; renaming one changes the model-facing contract.
#pragma once

#include "world/world.hpp"

#include <optional>
#include <string>
#include <vector>

namespace pigpen::core {

/// @brief World result for an admitted `move` call.
struct MoveToolResponse {
  bool ok{};
  std::optional<world::ItemType> item_here{};
  world::Position position{};
  std::optional<world::MoveFailure> reason{};
};

/// @brief One occupied cell revealed by a look ray, with its distance from the
/// blob and exact grid coordinate; `item` reads "something" in opaque-look
/// episodes.
struct LookToolItem {
  int distance{};
  world::Position position{};
  std::string item{};
};

/// @brief Response envelope for `look`; empty cells are omitted because
/// `wall_at_distance` already bounds the scanned ray.
struct LookToolResponse {
  bool ok{};
  world::Direction direction{};
  std::vector<LookToolItem> items{};
  int wall_at_distance{};
};

/// @brief Response envelope for `eat`; `reward` and `score` are withheld in
/// no-reward-feedback episodes.
struct EatToolResponse {
  bool ok{};
  std::optional<world::ItemType> ate{};
  std::optional<world::EatFailure> reason{};
  std::optional<int> reward{};
  std::optional<int> score{};
};

} // namespace pigpen::core
