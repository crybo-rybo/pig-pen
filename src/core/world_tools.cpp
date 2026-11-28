/// @file world_tools.cpp
/// @brief WorldTools implementation; the contract is in the header.
#include "core/world_tools.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pigpen::core {
namespace {

[[nodiscard]] world::Position offset_position(const world::Position origin,
                                              const world::Direction direction,
                                              const int distance) noexcept {
  switch (direction) {
  case world::Direction::north:
    return {.x = origin.x, .y = origin.y + distance};
  case world::Direction::south:
    return {.x = origin.x, .y = origin.y - distance};
  case world::Direction::east:
    return {.x = origin.x + distance, .y = origin.y};
  case world::Direction::west:
    return {.x = origin.x - distance, .y = origin.y};
  }
  return origin;
}

} // namespace

WorldTools::WorldTools(world::World &world, const Config &config)
    : world_(world), opaque_look_(config.opaque_look),
      reward_feedback_(config.reward_feedback) {}

MoveToolResponse WorldTools::move(const world::Direction direction) {
  const auto moved = world_.move(direction);
  return {
      .ok = moved.ok,
      .item_here = moved.item_here,
      .position = moved.position,
      .reason = moved.failure,
  };
}

LookToolResponse WorldTools::look(const world::Direction direction) {
  const auto origin = world_.position();
  const auto looked = world_.look(direction);
  std::vector<LookToolItem> items;
  for (const auto &cell : looked.cells) {
    if (!cell.item) {
      continue;
    }
    items.push_back({
        .distance = cell.distance,
        .position = offset_position(origin, direction, cell.distance),
        .item = opaque_look_ ? std::string{"something"}
                             : std::string{world::item_name(*cell.item)},
    });
  }
  return {
      .ok = true,
      .direction = direction,
      .items = std::move(items),
      .wall_at_distance = looked.wall_at_distance,
  };
}

EatToolResponse WorldTools::eat() {
  const auto eaten = world_.eat();
  EatToolResponse response{
      .ok = eaten.ok,
      .ate = eaten.ate,
      .reason = eaten.failure,
  };
  if (eaten.ok && reward_feedback_) {
    response.reward = eaten.reward;
    response.score = eaten.score;
  }
  return response;
}

} // namespace pigpen::core
