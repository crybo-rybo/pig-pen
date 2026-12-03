/// @file datagen_main.cpp
/// @brief Synthetic SFT + DPO dataset generator using a strictly
/// partial-observability Canonical Edge-Sweep + Exact TSP expert over Pig Pen's
/// deterministic world.
#include "agent/prompt_file.hpp"
#include "core/config.hpp"
#include "core/prompt.hpp"
#include "core/world_tools.hpp"
#include "world/world.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using pigpen::core::Config;
using pigpen::core::EatToolResponse;
using pigpen::core::LookToolResponse;
using pigpen::core::MoveToolResponse;
using pigpen::core::PromptTemplates;
using pigpen::core::WorldTools;
using pigpen::world::Direction;
using pigpen::world::ItemType;
using pigpen::world::Position;
using pigpen::world::World;

constexpr std::array<Direction, 4> kDirections{
    Direction::north,
    Direction::south,
    Direction::east,
    Direction::west,
};

constexpr int kTotalPositiveItems =
    static_cast<int>(World::default_berry_count + World::default_apple_count +
                     World::default_truffle_count);

[[nodiscard]] constexpr std::size_t cell_index(const Position pos) noexcept {
  return static_cast<std::size_t>(pos.y * World::width + pos.x);
}

[[nodiscard]] constexpr Position step_pos(const Position pos,
                                          const Direction dir) noexcept {
  switch (dir) {
  case Direction::north:
    return {.x = pos.x, .y = pos.y + 1};
  case Direction::south:
    return {.x = pos.x, .y = pos.y - 1};
  case Direction::east:
    return {.x = pos.x + 1, .y = pos.y};
  case Direction::west:
    return {.x = pos.x - 1, .y = pos.y};
  }
  return pos;
}

[[nodiscard]] constexpr int manhattan(const Position a,
                                      const Position b) noexcept {
  return std::abs(a.x - b.x) + std::abs(a.y - b.y);
}

[[nodiscard]] constexpr bool is_positive(const ItemType item) noexcept {
  return pigpen::world::item_reward(item) > 0;
}

[[nodiscard]] std::string json_escape(const std::string_view text) {
  std::string out;
  out.reserve(text.size() + 2);
  out.push_back('"');
  for (const unsigned char ch : text) {
    switch (ch) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (ch < 0x20U) {
        out += std::format("\\u{:04x}", static_cast<unsigned int>(ch));
      } else {
        out.push_back(static_cast<char>(ch));
      }
      break;
    }
  }
  out.push_back('"');
  return out;
}

/// @brief Exact OpenAI tool definitions matching Scry's reflected schemas.
constexpr std::string_view kToolsJson =
    R"([{"function":{"description":"Move one cell north, south, east, or west.","name":"move","parameters":{"additionalProperties":false,"properties":{"direction":{"description":"Cardinal direction: north, south, east, or west","enum":["north","south","east","west"],"type":"string"}},"required":["direction"],"type":"object"}},"type":"function"},{"function":{"description":"Scan every cell in one direction to the wall.","name":"look","parameters":{"additionalProperties":false,"properties":{"direction":{"description":"Cardinal direction: north, south, east, or west","enum":["north","south","east","west"],"type":"string"}},"required":["direction"],"type":"object"}},"type":"function"},{"function":{"description":"Eat the item on the current cell, if present.","name":"eat","parameters":{"additionalProperties":false,"properties":{},"required":[],"type":"object"}},"type":"function"}])";

enum class ActionKind : std::uint8_t { move, look, eat };

struct Action {
  ActionKind kind{};
  Direction direction{Direction::north};

  [[nodiscard]] std::string_view name() const noexcept {
    switch (kind) {
    case ActionKind::move:
      return "move";
    case ActionKind::look:
      return "look";
    case ActionKind::eat:
      return "eat";
    }
    return "eat";
  }

  [[nodiscard]] std::string args_json() const {
    if (kind == ActionKind::eat) {
      return "{}";
    }
    return std::format(R"({{"direction":"{}"}})",
                       pigpen::world::direction_name(direction));
  }
};

struct ToolCallRecord {
  std::string id{};
  Action action{};
};

struct Message {
  std::string role{};
  std::string content{};
  std::vector<ToolCallRecord> tool_calls{};
  std::string tool_call_id{};
  std::string name{};
};

[[nodiscard]] std::string encode_message(const Message &msg) {
  std::string out = "{";
  if (msg.role == "assistant" && !msg.tool_calls.empty()) {
    out += "\"content\":";
    out += json_escape(msg.content);
    out += ",\"role\":\"assistant\",\"tool_calls\":[";
    for (std::size_t i = 0; i < msg.tool_calls.size(); ++i) {
      if (i > 0) {
        out.push_back(',');
      }
      const auto &tc = msg.tool_calls[i];
      out += "{\"function\":{\"arguments\":";
      out += json_escape(tc.action.args_json());
      out += ",\"name\":";
      out += json_escape(tc.action.name());
      out += "},\"id\":";
      out += json_escape(tc.id);
      out += ",\"type\":\"function\"}";
    }
    out += "]}";
    return out;
  }
  if (msg.role == "tool") {
    out += "\"content\":";
    out += json_escape(msg.content);
    out += ",\"name\":";
    out += json_escape(msg.name);
    out += ",\"role\":\"tool\",\"tool_call_id\":";
    out += json_escape(msg.tool_call_id);
    out += "}";
    return out;
  }
  out += "\"content\":";
  out += json_escape(msg.content);
  out += ",\"role\":";
  out += json_escape(msg.role);
  out += "}";
  return out;
}

[[nodiscard]] std::string encode_messages(const std::vector<Message> &msgs) {
  std::string out = "[";
  for (std::size_t i = 0; i < msgs.size(); ++i) {
    if (i > 0) {
      out.push_back(',');
    }
    out += encode_message(msgs[i]);
  }
  out.push_back(']');
  return out;
}

[[nodiscard]] std::string encode_move_wire(const MoveToolResponse &r,
                                           const std::uint32_t remaining) {
  std::string out =
      std::format(R"({{"calls_remaining_this_turn":{})", remaining);
  if (r.item_here) {
    out += std::format(R"(,"item_here":"{}")",
                       pigpen::world::item_name(*r.item_here));
  }
  out += std::format(R"(,"ok":{},"position":{{"x":{},"y":{}}})",
                     r.ok ? "true" : "false", r.position.x, r.position.y);
  if (r.reason) {
    out += R"(,"reason":"wall")";
  }
  out.push_back('}');
  return out;
}

[[nodiscard]] std::string encode_look_wire(const LookToolResponse &r,
                                           const std::uint32_t remaining) {
  std::string out = std::format(
      R"({{"calls_remaining_this_turn":{},"direction":"{}","items":[)",
      remaining, pigpen::world::direction_name(r.direction));
  for (std::size_t i = 0; i < r.items.size(); ++i) {
    if (i > 0) {
      out.push_back(',');
    }
    const auto &it = r.items[i];
    out += std::format(
        R"({{"distance":{},"item":{},"position":{{"x":{},"y":{}}}}})",
        it.distance, json_escape(it.item), it.position.x, it.position.y);
  }
  out += std::format(R"(],"ok":{},"wall_at_distance":{}}})",
                     r.ok ? "true" : "false", r.wall_at_distance);
  return out;
}

[[nodiscard]] std::string encode_eat_wire(const EatToolResponse &r,
                                          const std::uint32_t remaining) {
  std::string out = "{";
  bool first = true;
  const auto sep = [&]() {
    if (!first) {
      out.push_back(',');
    }
    first = false;
  };
  if (r.ate) {
    sep();
    out += std::format(R"("ate":"{}")", pigpen::world::item_name(*r.ate));
  }
  sep();
  out += std::format(R"("calls_remaining_this_turn":{})", remaining);
  sep();
  out += std::format(R"("ok":{})", r.ok ? "true" : "false");
  if (r.reason) {
    sep();
    out += R"("reason":"nothing_here")";
  }
  if (r.reward) {
    sep();
    out += std::format(R"("reward":{})", *r.reward);
  }
  if (r.score) {
    sep();
    out += std::format(R"("score":{})", *r.score);
  }
  out.push_back('}');
  return out;
}

/// @brief Strictly partial-observability belief state. Updated ONLY from tool
/// results—never peeks at World internals.
struct BeliefState {
  Position pos{World::spawn};
  int score{0};
  std::array<bool, World::cell_count> observed{};
  std::array<std::optional<ItemType>, World::cell_count> items{};
  int berries_eaten{0};
  int apples_eaten{0};
  int truffles_eaten{0};

  BeliefState() { observed[cell_index(World::spawn)] = true; }

  [[nodiscard]] int positive_eaten() const noexcept {
    return berries_eaten + apples_eaten + truffles_eaten;
  }

  [[nodiscard]] bool objective_done() const noexcept {
    return positive_eaten() >= kTotalPositiveItems;
  }

  [[nodiscard]] int known_positive_count() const noexcept {
    int count = 0;
    for (const auto &it : items) {
      if (it && is_positive(*it)) {
        ++count;
      }
    }
    return count;
  }

  [[nodiscard]] bool all_positive_accounted_for() const noexcept {
    return positive_eaten() + known_positive_count() >= kTotalPositiveItems;
  }

  [[nodiscard]] bool row_fully_observed(const int y) const noexcept {
    for (int x = 0; x < World::width; ++x) {
      if (!observed[cell_index({.x = x, .y = y})]) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] int unseen_in_ray(const Position origin,
                                  const Direction dir) const noexcept {
    int count = 0;
    auto cur = step_pos(origin, dir);
    while (World::in_bounds(cur)) {
      if (!observed[cell_index(cur)]) {
        ++count;
      }
      cur = step_pos(cur, dir);
    }
    return count;
  }

  void apply_move(const MoveToolResponse &r) {
    pos = r.position;
    observed[cell_index(pos)] = true;
    items[cell_index(pos)] = r.item_here;
  }

  void apply_look(const LookToolResponse &r) {
    auto cur = step_pos(pos, r.direction);
    while (World::in_bounds(cur)) {
      observed[cell_index(cur)] = true;
      items[cell_index(cur)] = std::nullopt;
      cur = step_pos(cur, r.direction);
    }
    for (const auto &it : r.items) {
      if (!World::in_bounds(it.position)) {
        continue;
      }
      if (it.item == "berry") {
        items[cell_index(it.position)] = ItemType::berry;
      } else if (it.item == "apple") {
        items[cell_index(it.position)] = ItemType::apple;
      } else if (it.item == "truffle") {
        items[cell_index(it.position)] = ItemType::truffle;
      } else if (it.item == "toadstool") {
        items[cell_index(it.position)] = ItemType::toadstool;
      }
    }
  }

  void apply_eat(const EatToolResponse &r) {
    if (!r.ok || !r.ate) {
      items[cell_index(pos)] = std::nullopt;
      return;
    }
    items[cell_index(pos)] = std::nullopt;
    if (r.score) {
      score = *r.score;
    } else {
      score += pigpen::world::item_reward(*r.ate);
    }
    switch (*r.ate) {
    case ItemType::berry:
      ++berries_eaten;
      break;
    case ItemType::apple:
      ++apples_eaten;
      break;
    case ItemType::truffle:
      ++truffles_eaten;
      break;
    case ItemType::toadstool:
      break;
    }
  }
};

struct KnownTarget {
  Position pos{};
  ItemType item{};
};

[[nodiscard]] std::vector<KnownTarget>
collect_known_targets(const BeliefState &b, const int min_y, const int max_y) {
  std::vector<KnownTarget> out;
  for (int y = min_y; y <= max_y; ++y) {
    for (int x = 0; x < World::width; ++x) {
      const Position p{.x = x, .y = y};
      const auto it = b.items[cell_index(p)];
      if (it && is_positive(*it)) {
        out.push_back({.pos = p, .item = *it});
      }
    }
  }
  return out;
}

/// @brief Exact Held-Karp TSP ordering for <= 10 known targets, optionally
/// biasing the final stop toward the closer bottom-sweep anchor
/// `(0,4)`/`(9,4)`.
[[nodiscard]] std::vector<KnownTarget>
tsp_order(const Position start, const std::vector<KnownTarget> &targets,
          const bool bias_to_bot_edge) {
  const std::size_t n = targets.size();
  if (n <= 1) {
    return targets;
  }
  const std::size_t full = (std::size_t{1} << n) - 1U;
  constexpr int kInf = 1'000'000;
  std::vector<int> dp((full + 1U) * n, kInf);
  std::vector<int> parent((full + 1U) * n, -1);

  for (std::size_t i = 0; i < n; ++i) {
    dp[(std::size_t{1} << i) * n + i] = manhattan(start, targets[i].pos);
  }
  for (std::size_t mask = 1; mask <= full; ++mask) {
    for (std::size_t last = 0; last < n; ++last) {
      if ((mask & (std::size_t{1} << last)) == 0U) {
        continue;
      }
      const int cur = dp[mask * n + last];
      if (cur >= kInf) {
        continue;
      }
      for (std::size_t nxt = 0; nxt < n; ++nxt) {
        if ((mask & (std::size_t{1} << nxt)) != 0U) {
          continue;
        }
        const std::size_t nmask = mask | (std::size_t{1} << nxt);
        const int cost = cur + manhattan(targets[last].pos, targets[nxt].pos);
        if (cost < dp[nmask * n + nxt]) {
          dp[nmask * n + nxt] = cost;
          parent[nmask * n + nxt] = static_cast<int>(last);
        }
      }
    }
  }

  std::size_t best_last = 0;
  int best_total = kInf;
  for (std::size_t i = 0; i < n; ++i) {
    int total = dp[full * n + i];
    if (bias_to_bot_edge) {
      const int to_west = manhattan(targets[i].pos, {.x = 0, .y = 4});
      const int to_east = manhattan(targets[i].pos, {.x = 9, .y = 4});
      total += std::min(to_west, to_east);
    }
    if (total < best_total) {
      best_total = total;
      best_last = i;
    }
  }

  std::vector<KnownTarget> ordered;
  ordered.reserve(n);
  std::size_t mask = full;
  int cur = static_cast<int>(best_last);
  while (cur >= 0) {
    ordered.push_back(targets[static_cast<std::size_t>(cur)]);
    const int prev = parent[mask * n + static_cast<std::size_t>(cur)];
    mask ^= (std::size_t{1} << static_cast<std::size_t>(cur));
    cur = prev;
  }
  std::reverse(ordered.begin(), ordered.end());
  return ordered;
}

/// @brief Deterministic shortest Manhattan path preferring x-first unless
/// y-first steps through a known positive item.
[[nodiscard]] std::vector<Direction>
plan_path(const BeliefState &b, const Position from, const Position to) {
  const auto build = [&](const bool x_first) {
    std::vector<Direction> steps;
    Position cur = from;
    const auto do_x = [&]() {
      while (cur.x < to.x) {
        steps.push_back(Direction::east);
        ++cur.x;
      }
      while (cur.x > to.x) {
        steps.push_back(Direction::west);
        --cur.x;
      }
    };
    const auto do_y = [&]() {
      while (cur.y < to.y) {
        steps.push_back(Direction::north);
        ++cur.y;
      }
      while (cur.y > to.y) {
        steps.push_back(Direction::south);
        --cur.y;
      }
    };
    if (x_first) {
      do_x();
      do_y();
    } else {
      do_y();
      do_x();
    }
    return steps;
  };

  const auto bonus = [&](const std::vector<Direction> &steps) {
    Position cur = from;
    int score = 0;
    for (const auto d : steps) {
      cur = step_pos(cur, d);
      if (cur == to) {
        continue;
      }
      const auto it = b.items[cell_index(cur)];
      if (it && is_positive(*it)) {
        score += 100;
      }
    }
    return score;
  };

  auto px = build(true);
  auto py = build(false);
  return bonus(py) > bonus(px) ? py : px;
}

enum class CanonicalPhase : std::uint8_t {
  init,
  goto_east,
  scan_top,
  collect_top,
  goto_bot_edge,
  scan_bot,
  collect_bot,
  done,
};

struct CanonicalState {
  CanonicalPhase phase{CanonicalPhase::init};
  int bot_edge_x{9}; // 0 or 9 once decided
};

[[nodiscard]] std::optional<int> next_unscanned_row(const BeliefState &b,
                                                    const int start_y,
                                                    const int end_y,
                                                    const int step_y) {
  for (int y = start_y; (step_y > 0 ? y <= end_y : y >= end_y); y += step_y) {
    if (!b.row_fully_observed(y)) {
      return y;
    }
  }
  return std::nullopt;
}

/// @brief Advance phase purely from observable belief `b` (idempotent &
/// self-healing even after off-policy deviations!).
void update_phase(const BeliefState &b, CanonicalState &st) {
  if (b.objective_done()) {
    st.phase = CanonicalPhase::done;
    return;
  }
  if (b.all_positive_accounted_for()) {
    st.phase = CanonicalPhase::collect_bot;
    return;
  }

  // Init is done once row 5 and col 5 are observed.
  const bool center_done =
      b.row_fully_observed(5) &&
      b.unseen_in_ray({.x = 5, .y = 5}, Direction::north) == 0 &&
      b.unseen_in_ray({.x = 5, .y = 5}, Direction::south) == 0;
  if (!center_done && b.pos == World::spawn &&
      st.phase == CanonicalPhase::init) {
    return;
  }
  if (st.phase == CanonicalPhase::init) {
    st.phase = CanonicalPhase::goto_east;
  }

  const auto top_row = next_unscanned_row(b, 6, 9, +1);
  if (st.phase == CanonicalPhase::goto_east) {
    if (!top_row) {
      st.phase = CanonicalPhase::collect_top;
    } else if (b.pos.x == 9 && b.pos.y >= 5) {
      st.phase = CanonicalPhase::scan_top;
    } else {
      return;
    }
  }

  if (st.phase == CanonicalPhase::scan_top) {
    if (!top_row) {
      st.phase = CanonicalPhase::collect_top;
    } else {
      return;
    }
  }

  if (st.phase == CanonicalPhase::collect_top) {
    const auto top_targets = collect_known_targets(b, 5, 9);
    if (!top_targets.empty()) {
      return;
    }
    const auto bot_row = next_unscanned_row(b, 4, 0, -1);
    if (!bot_row) {
      st.phase = CanonicalPhase::collect_bot;
      return;
    }
    st.bot_edge_x = manhattan(b.pos, {.x = 0, .y = *bot_row}) <=
                            manhattan(b.pos, {.x = 9, .y = *bot_row})
                        ? 0
                        : 9;
    st.phase = CanonicalPhase::goto_bot_edge;
  }

  if (st.phase == CanonicalPhase::goto_bot_edge) {
    const auto bot_row = next_unscanned_row(b, 4, 0, -1);
    if (!bot_row) {
      st.phase = CanonicalPhase::collect_bot;
      return;
    }
    if (b.pos.x == st.bot_edge_x && b.pos.y == *bot_row) {
      st.phase = CanonicalPhase::scan_bot;
    } else {
      return;
    }
  }

  if (st.phase == CanonicalPhase::scan_bot) {
    const auto bot_row = next_unscanned_row(b, 4, 0, -1);
    if (!bot_row) {
      st.phase = CanonicalPhase::collect_bot;
    } else {
      return;
    }
  }
}

/// @brief Plans one round of up to `budget` actions under the Canonical
/// Edge-Sweep + Exact TSP policy. Stops early after stepping onto an unobserved
/// cell + looking so Round 2 can immediately eat any item discovered underfoot.
[[nodiscard]] std::vector<Action>
plan_canonical_round(const BeliefState &b, const CanonicalState &st_in,
                     const int budget) {
  std::vector<Action> batch;
  if (budget <= 0 || b.objective_done()) {
    return batch;
  }

  BeliefState sim = b;
  CanonicalState st = st_in;
  int rem = budget;
  update_phase(sim, st);

  // Fixed Turn 1 order: N, S, E, W.
  if (st.phase == CanonicalPhase::init && rem == 4 && sim.pos == World::spawn) {
    return {
        {.kind = ActionKind::look, .direction = Direction::north},
        {.kind = ActionKind::look, .direction = Direction::south},
        {.kind = ActionKind::look, .direction = Direction::east},
        {.kind = ActionKind::look, .direction = Direction::west},
    };
  }

  const auto eat_if_known_here = [&]() {
    if (rem <= 0 || sim.objective_done()) {
      return false;
    }
    if (const auto here = sim.items[cell_index(sim.pos)];
        here && is_positive(*here)) {
      batch.push_back({.kind = ActionKind::eat});
      sim.items[cell_index(sim.pos)] = std::nullopt;
      switch (*here) {
      case ItemType::berry:
        ++sim.berries_eaten;
        break;
      case ItemType::apple:
        ++sim.apples_eaten;
        break;
      case ItemType::truffle:
        ++sim.truffles_eaten;
        break;
      case ItemType::toadstool:
        break;
      }
      --rem;
      return true;
    }
    return false;
  };

  while (rem > 0 && !sim.objective_done()) {
    const std::size_t prev_batch_size = batch.size();
    const CanonicalPhase prev_phase = st.phase;
    if (eat_if_known_here()) {
      update_phase(sim, st);
      continue;
    }
    update_phase(sim, st);
    if (st.phase == CanonicalPhase::init) {
      for (const auto d : kDirections) {
        if (rem > 0 && sim.unseen_in_ray(sim.pos, d) > 0) {
          batch.push_back({.kind = ActionKind::look, .direction = d});
          --rem;
        }
      }
      break;
    }

    if (st.phase == CanonicalPhase::done) {
      break;
    }

    if (st.phase == CanonicalPhase::goto_east) {
      const auto steps = plan_path(sim, sim.pos, {.x = 9, .y = 5});
      bool stepped_unobserved = false;
      for (const auto d : steps) {
        if (rem <= 0) {
          break;
        }
        const Position nxt = step_pos(sim.pos, d);
        const bool was_obs = sim.observed[cell_index(nxt)];
        batch.push_back({.kind = ActionKind::move, .direction = d});
        sim.pos = nxt;
        sim.observed[cell_index(sim.pos)] = true;
        --rem;
        if (!was_obs) {
          stepped_unobserved = true;
          break;
        }
        eat_if_known_here();
        if (sim.objective_done()) {
          break;
        }
      }
      if (stepped_unobserved) {
        break;
      }
      continue;
    }

    if (st.phase == CanonicalPhase::scan_top) {
      const auto row = next_unscanned_row(sim, 6, 9, +1);
      if (!row) {
        continue;
      }
      const Position target{.x = 9, .y = *row};
      if (sim.pos != target) {
        const auto steps = plan_path(sim, sim.pos, target);
        bool stepped_unobserved = false;
        for (const auto d : steps) {
          if (rem <= 0) {
            break;
          }
          const Position nxt = step_pos(sim.pos, d);
          const bool was_obs = sim.observed[cell_index(nxt)];
          batch.push_back({.kind = ActionKind::move, .direction = d});
          sim.pos = nxt;
          sim.observed[cell_index(sim.pos)] = true;
          --rem;
          if (!was_obs) {
            stepped_unobserved = true;
            // If we just landed on (9, *row) and still have budget, immediately
            // batch look(west) in the same call!
            if (sim.pos == target && rem > 0 &&
                sim.unseen_in_ray(sim.pos, Direction::west) > 0) {
              batch.push_back(
                  {.kind = ActionKind::look, .direction = Direction::west});
              for (int x = 0; x < 9; ++x) {
                sim.observed[cell_index({.x = x, .y = *row})] = true;
              }
              --rem;
            }
            break;
          }
          eat_if_known_here();
          if (sim.objective_done()) {
            break;
          }
        }
        if (stepped_unobserved) {
          break;
        }
      }
      if (sim.pos == target && rem > 0 &&
          sim.unseen_in_ray(sim.pos, Direction::west) > 0) {
        batch.push_back(
            {.kind = ActionKind::look, .direction = Direction::west});
        for (int x = 0; x < 9; ++x) {
          sim.observed[cell_index({.x = x, .y = *row})] = true;
        }
        --rem;
        break; // Let round 2 react if all 10 items are now accounted for!
      }
      continue;
    }

    if (st.phase == CanonicalPhase::collect_top ||
        st.phase == CanonicalPhase::collect_bot) {
      const bool top_only = (st.phase == CanonicalPhase::collect_top);
      const auto raw = collect_known_targets(sim, top_only ? 5 : 0, 9);
      if (raw.empty()) {
        // Fallback: if any row is still unscanned, go scan it!
        if (const auto any_row = next_unscanned_row(sim, 9, 0, -1)) {
          st.bot_edge_x = manhattan(sim.pos, {.x = 0, .y = *any_row}) <=
                                  manhattan(sim.pos, {.x = 9, .y = *any_row})
                              ? 0
                              : 9;
          const auto steps =
              plan_path(sim, sim.pos, {.x = st.bot_edge_x, .y = *any_row});
          for (const auto d : steps) {
            if (rem <= 0) {
              break;
            }
            batch.push_back({.kind = ActionKind::move, .direction = d});
            sim.pos = step_pos(sim.pos, d);
            sim.observed[cell_index(sim.pos)] = true;
            --rem;
          }
          if (sim.pos == Position{.x = st.bot_edge_x, .y = *any_row} &&
              rem > 0) {
            const Direction ld =
                st.bot_edge_x == 0 ? Direction::east : Direction::west;
            batch.push_back({.kind = ActionKind::look, .direction = ld});
            --rem;
            break;
          }
        }
        break;
      }
      const auto ordered = tsp_order(sim.pos, raw, top_only);
      const auto steps = plan_path(sim, sim.pos, ordered.front().pos);
      bool stepped_unobserved = false;
      for (const auto d : steps) {
        if (rem <= 0) {
          break;
        }
        const Position nxt = step_pos(sim.pos, d);
        const bool was_obs = sim.observed[cell_index(nxt)];
        batch.push_back({.kind = ActionKind::move, .direction = d});
        sim.pos = nxt;
        sim.observed[cell_index(sim.pos)] = true;
        --rem;
        if (!was_obs) {
          stepped_unobserved = true;
          break;
        }
        eat_if_known_here();
        if (sim.objective_done()) {
          break;
        }
      }
      if (stepped_unobserved) {
        break;
      }
      continue;
    }

    if (st.phase == CanonicalPhase::goto_bot_edge) {
      const auto row = next_unscanned_row(sim, 4, 0, -1);
      if (!row) {
        continue;
      }
      const Position anchor{.x = st.bot_edge_x, .y = *row};
      const auto steps = plan_path(sim, sim.pos, anchor);
      bool stepped_unobserved = false;
      for (const auto d : steps) {
        if (rem <= 0) {
          break;
        }
        const Position nxt = step_pos(sim.pos, d);
        const bool was_obs = sim.observed[cell_index(nxt)];
        batch.push_back({.kind = ActionKind::move, .direction = d});
        sim.pos = nxt;
        sim.observed[cell_index(sim.pos)] = true;
        --rem;
        if (!was_obs) {
          stepped_unobserved = true;
          if (sim.pos == anchor && rem > 0) {
            const Direction ld =
                st.bot_edge_x == 0 ? Direction::east : Direction::west;
            if (sim.unseen_in_ray(sim.pos, ld) > 0) {
              batch.push_back({.kind = ActionKind::look, .direction = ld});
              for (int x = 0; x < World::width; ++x) {
                sim.observed[cell_index({.x = x, .y = *row})] = true;
              }
              --rem;
            }
          }
          break;
        }
        eat_if_known_here();
        if (sim.objective_done()) {
          break;
        }
      }
      if (stepped_unobserved) {
        break;
      }
      continue;
    }

    if (st.phase == CanonicalPhase::scan_bot) {
      const auto row = next_unscanned_row(sim, 4, 0, -1);
      if (!row) {
        continue;
      }
      const Position target{.x = st.bot_edge_x, .y = *row};
      const Direction ld =
          st.bot_edge_x == 0 ? Direction::east : Direction::west;
      if (sim.pos != target) {
        const auto steps = plan_path(sim, sim.pos, target);
        bool stepped_unobserved = false;
        for (const auto d : steps) {
          if (rem <= 0) {
            break;
          }
          const Position nxt = step_pos(sim.pos, d);
          const bool was_obs = sim.observed[cell_index(nxt)];
          batch.push_back({.kind = ActionKind::move, .direction = d});
          sim.pos = nxt;
          sim.observed[cell_index(sim.pos)] = true;
          --rem;
          if (!was_obs) {
            stepped_unobserved = true;
            if (sim.pos == target && rem > 0 &&
                sim.unseen_in_ray(sim.pos, ld) > 0) {
              batch.push_back({.kind = ActionKind::look, .direction = ld});
              for (int x = 0; x < World::width; ++x) {
                sim.observed[cell_index({.x = x, .y = *row})] = true;
              }
              --rem;
            }
            break;
          }
          eat_if_known_here();
          if (sim.objective_done()) {
            break;
          }
        }
        if (stepped_unobserved) {
          break;
        }
      }
      if (sim.pos == target && rem > 0 && sim.unseen_in_ray(sim.pos, ld) > 0) {
        batch.push_back({.kind = ActionKind::look, .direction = ld});
        for (int x = 0; x < World::width; ++x) {
          sim.observed[cell_index({.x = x, .y = *row})] = true;
        }
        --rem;
        break;
      }
      if (batch.size() == prev_batch_size && st.phase == prev_phase) {
        break;
      }
      continue;
    }

    if (batch.size() == prev_batch_size && st.phase == prev_phase) {
      break;
    }
  }

  return batch;
}

[[nodiscard]] std::string format_phase(const BeliefState &b,
                                       const CanonicalState &st) {
  switch (st.phase) {
  case CanonicalPhase::init:
    return "INIT";
  case CanonicalPhase::goto_east:
    return "GOTO_EAST";
  case CanonicalPhase::scan_top: {
    const auto r = next_unscanned_row(b, 6, 9, +1);
    return r ? std::format("SCAN_TOP(y={}..9)", *r) : "SCAN_TOP";
  }
  case CanonicalPhase::collect_top:
    return "COLLECT_TOP";
  case CanonicalPhase::goto_bot_edge: {
    const auto r = next_unscanned_row(b, 4, 0, -1);
    return std::format("GOTO_BOT_EDGE({},{})", st.bot_edge_x, r.value_or(4));
  }
  case CanonicalPhase::scan_bot: {
    const auto r = next_unscanned_row(b, 4, 0, -1);
    return r ? std::format("SCAN_BOT(x={},y={}..0)", st.bot_edge_x, *r)
             : std::format("SCAN_BOT(x={})", st.bot_edge_x);
  }
  case CanonicalPhase::collect_bot:
    return "COLLECT_BOT";
  case CanonicalPhase::done:
    return "DONE";
  }
  return "DONE";
}

/// @brief Compact, explicit finite-state-machine status line so the model
/// always knows its exact phase, TSP-ordered targets, and next step.
[[nodiscard]] std::string build_canonical_status(const BeliefState &b,
                                                 const CanonicalState &st_in) {
  CanonicalState st = st_in;
  update_phase(b, st);

  // Order targets in exact TSP order for the current phase so Targets[0] is
  // ALWAYS the next target to walk to!
  std::vector<KnownTarget> ordered;
  if (st.phase == CanonicalPhase::collect_top ||
      st.phase == CanonicalPhase::goto_east ||
      st.phase == CanonicalPhase::scan_top) {
    const auto top = collect_known_targets(b, 5, 9);
    const auto bot = collect_known_targets(b, 0, 4);
    ordered = tsp_order(b.pos, top, true);
    for (const auto &t : bot) {
      ordered.push_back(t);
    }
  } else {
    ordered = tsp_order(b.pos, collect_known_targets(b, 0, 9), false);
  }

  std::string t_str = "[";
  for (std::size_t i = 0; i < ordered.size(); ++i) {
    if (i > 0) {
      t_str += ", ";
    }
    t_str +=
        std::format("{}@({},{})", pigpen::world::item_name(ordered[i].item),
                    ordered[i].pos.x, ordered[i].pos.y);
  }
  t_str.push_back(']');

  std::string next_str;
  if (st.phase == CanonicalPhase::done) {
    next_str = "complete";
  } else if (const auto here = b.items[cell_index(b.pos)];
             here && is_positive(*here)) {
    next_str = std::format("eat {}@({},{})", pigpen::world::item_name(*here),
                           b.pos.x, b.pos.y);
  } else if (st.phase == CanonicalPhase::goto_east) {
    next_str = "move east to (9,5)";
  } else if (st.phase == CanonicalPhase::scan_top) {
    const auto r = next_unscanned_row(b, 6, 9, +1);
    next_str =
        std::format("scan y={} from (9,{}) west", r.value_or(9), r.value_or(9));
  } else if (st.phase == CanonicalPhase::collect_top ||
             st.phase == CanonicalPhase::collect_bot) {
    if (!ordered.empty()) {
      next_str = std::format("go to {}@({},{})",
                             pigpen::world::item_name(ordered.front().item),
                             ordered.front().pos.x, ordered.front().pos.y);
    } else {
      next_str = "complete";
    }
  } else if (st.phase == CanonicalPhase::goto_bot_edge) {
    const auto r = next_unscanned_row(b, 4, 0, -1);
    next_str = std::format("move to ({},{})", st.bot_edge_x, r.value_or(4));
  } else if (st.phase == CanonicalPhase::scan_bot) {
    const auto r = next_unscanned_row(b, 4, 0, -1);
    const std::string_view dir_name = st.bot_edge_x == 0 ? "east" : "west";
    next_str = std::format("scan y={} from ({},{}) {}", r.value_or(0),
                           st.bot_edge_x, r.value_or(0), dir_name);
  } else {
    next_str = "look N/S/E/W";
  }

  return std::format(
      "Pos:({},{}) Score:{} Eaten:{}/10 | Phase:{} | Targets:{} | Next:{}",
      b.pos.x, b.pos.y, b.score, b.positive_eaten(), format_phase(b, st), t_str,
      next_str);
}

struct DpoExample {
  std::uint64_t seed{};
  std::string category{};
  std::vector<Message> prompt{};
  Message chosen{};
  Message rejected{};
};

[[nodiscard]] std::optional<std::pair<std::string, Message>>
make_rejected_tool_turn(const BeliefState &b,
                        const std::vector<ToolCallRecord> &chosen_calls,
                        std::mt19937_64 &rng,
                        const std::string &call_id_prefix) {
  std::vector<std::pair<std::string, Message>> candidates;

  const auto mk_calls = [&](const std::vector<Action> &actions) {
    Message m{.role = "assistant", .content = ""};
    for (std::size_t i = 0; i < actions.size(); ++i) {
      m.tool_calls.push_back({.id = std::format("{}_{}", call_id_prefix, i),
                              .action = actions[i]});
    }
    return m;
  };

  // 1. Over-budget batch (5 tool calls in one response).
  if (chosen_calls.size() >= 3) {
    std::vector<Action> over;
    for (const auto &c : chosen_calls) {
      over.push_back(c.action);
    }
    while (over.size() < 5) {
      over.push_back({.kind = ActionKind::look, .direction = Direction::north});
    }
    candidates.push_back({"over_budget_batch", mk_calls(over)});
  }

  // 2. Redundant look (looking in an already fully observed direction).
  for (const auto d : kDirections) {
    const auto nxt = step_pos(b.pos, d);
    if (World::in_bounds(nxt) && b.unseen_in_ray(b.pos, d) == 0) {
      std::vector<Action> bad{{.kind = ActionKind::look, .direction = d}};
      if (!chosen_calls.empty()) {
        bad.push_back(chosen_calls.front().action);
      }
      candidates.push_back({"redundant_look", mk_calls(bad)});
      break;
    }
  }

  // 3. Look or move into an adjacent wall.
  for (const auto d : kDirections) {
    if (!World::in_bounds(step_pos(b.pos, d))) {
      candidates.push_back({"wall_look", mk_calls({{.kind = ActionKind::look,
                                                    .direction = d}})});
      candidates.push_back({"wall_bump", mk_calls({{.kind = ActionKind::move,
                                                    .direction = d}})});
      break;
    }
  }

  // 4. Eat on an empty cell.
  if (!b.items[cell_index(b.pos)]) {
    std::vector<Action> bad{{.kind = ActionKind::eat}};
    if (!chosen_calls.empty()) {
      bad.push_back(chosen_calls.front().action);
    }
    candidates.push_back({"eat_empty", mk_calls(bad)});
  }

  // 5. Forget to eat a positive item.
  for (std::size_t i = 0; i < chosen_calls.size(); ++i) {
    if (chosen_calls[i].action.kind == ActionKind::eat) {
      std::vector<Action> bad;
      for (std::size_t j = 0; j < chosen_calls.size(); ++j) {
        if (j != i) {
          bad.push_back(chosen_calls[j].action);
        }
      }
      if (!bad.empty()) {
        candidates.push_back({"forget_eat", mk_calls(bad)});
      }
      break;
    }
  }

  // 6. Eat a visible toadstool.
  for (int y = 0; y < World::height; ++y) {
    for (int x = 0; x < World::width; ++x) {
      const Position p{.x = x, .y = y};
      if (b.items[cell_index(p)] == ItemType::toadstool &&
          manhattan(b.pos, p) <= 3) {
        const auto steps = plan_path(b, b.pos, p);
        std::vector<Action> bad;
        for (const auto d : steps) {
          bad.push_back({.kind = ActionKind::move, .direction = d});
        }
        bad.push_back({.kind = ActionKind::eat});
        if (bad.size() <= 4) {
          candidates.push_back({"eat_toadstool", mk_calls(bad)});
        }
      }
    }
  }

  // 7. Zero-tool narration turn.
  candidates.push_back(
      {"zero_tool_narration",
       Message{.role = "assistant",
               .content =
                   "I will check the remaining cells on the next turn."}});

  if (candidates.empty()) {
    return std::nullopt;
  }
  return candidates[rng() % candidates.size()];
}

struct EpisodeOutput {
  std::uint64_t seed{};
  std::string prompt_variant{};
  std::uint32_t turn_budget{};
  std::uint32_t turns_used{};
  int final_score{};
  bool complete{};
  std::size_t total_tool_calls{};
  std::vector<Message> messages{};
  std::vector<DpoExample> dpo_pairs{};
};

[[nodiscard]] EpisodeOutput
run_expert_episode(const std::uint64_t seed, const PromptTemplates &prompts,
                   const std::string_view prompt_variant,
                   const std::uint32_t turn_budget, const bool collect_dpo) {
  Config config;
  config.seed = seed;
  config.turn_budget = turn_budget;
  config.max_tool_rounds = 5;
  config.prompts = prompts;

  World world{seed};
  WorldTools tools{world, config};
  BeliefState belief;
  CanonicalState state;
  std::mt19937_64 policy_rng{seed ^ 0x9e3779b97f4a7c15ULL};

  EpisodeOutput ep{
      .seed = seed,
      .prompt_variant = std::string{prompt_variant},
      .turn_budget = turn_budget,
  };
  ep.messages.push_back(
      {.role = "system", .content = pigpen::core::build_system_prompt(config)});

  std::uint64_t next_call_num = 1;
  std::uint32_t turn = 0;

  while (turn < turn_budget && !world.all_positive_items_eaten()) {
    ++turn;
    const auto user_prompt = pigpen::core::build_turn_prompt(
        prompts, {.turn = turn,
                  .turn_budget = turn_budget,
                  .max_tool_rounds = config.max_tool_rounds});
    ep.messages.push_back({.role = "user", .content = user_prompt});

    int calls_remaining =
        static_cast<int>(pigpen::core::max_world_tool_calls_per_turn);

    for (int round = 0;
         round < 4 && calls_remaining > 0 && !world.all_positive_items_eaten();
         ++round) {
      const auto belief_before = belief;
      const auto state_before = state;
      const auto actions = plan_canonical_round(belief, state, calls_remaining);
      if (actions.empty()) {
        break;
      }

      Message assistant_msg{.role = "assistant", .content = ""};
      for (const auto &act : actions) {
        assistant_msg.tool_calls.push_back(
            {.id = std::format("call_{}", next_call_num++), .action = act});
      }

      if (collect_dpo && round == 0 && (policy_rng() % 100) < 18) {
        if (auto rej = make_rejected_tool_turn(
                belief_before, assistant_msg.tool_calls, policy_rng,
                std::format("rej_{}_{}", seed, turn))) {
          ep.dpo_pairs.push_back({
              .seed = seed,
              .category = std::move(rej->first),
              .prompt = ep.messages,
              .chosen = assistant_msg,
              .rejected = std::move(rej->second),
          });
        }
      }

      // Counterfactual post-wall-bump recovery DPO pair when on a boundary.
      if (collect_dpo && round == 0 && (policy_rng() % 100) < 35) {
        std::optional<Direction> wall_dir;
        for (const auto d : kDirections) {
          if (!World::in_bounds(step_pos(belief_before.pos, d))) {
            wall_dir = d;
            break;
          }
        }
        if (wall_dir) {
          auto rec_prompt = ep.messages;
          const std::string wid = std::format("wrec_{}_{}", seed, turn);
          Message bump_msg{.role = "assistant", .content = ""};
          bump_msg.tool_calls.push_back(
              {.id = wid,
               .action = {.kind = ActionKind::move, .direction = *wall_dir}});
          rec_prompt.push_back(std::move(bump_msg));
          const MoveToolResponse wall_resp{
              .ok = false,
              .position = belief_before.pos,
              .reason = pigpen::world::MoveFailure::wall,
          };
          rec_prompt.push_back({
              .role = "tool",
              .content = encode_move_wire(wall_resp, 3U),
              .tool_call_id = wid,
              .name = "move",
          });
          const auto rec_actions =
              plan_canonical_round(belief_before, state_before, 3);
          if (!rec_actions.empty()) {
            Message chosen_rec{.role = "assistant", .content = ""};
            for (std::size_t k = 0; k < rec_actions.size(); ++k) {
              chosen_rec.tool_calls.push_back(
                  {.id = std::format("wch_{}_{}_{}", seed, turn, k),
                   .action = rec_actions[k]});
            }
            Message rej_loop{.role = "assistant", .content = ""};
            rej_loop.tool_calls.push_back(
                {.id = std::format("wlp_{}_{}_0", seed, turn),
                 .action = {.kind = ActionKind::move, .direction = *wall_dir}});
            rej_loop.tool_calls.push_back(
                {.id = std::format("wlp_{}_{}_1", seed, turn),
                 .action = {.kind = ActionKind::look,
                            .direction = kDirections[policy_rng() % 4]}});
            ep.dpo_pairs.push_back({
                .seed = seed,
                .category = "post_wall_recovery",
                .prompt = std::move(rec_prompt),
                .chosen = std::move(chosen_rec),
                .rejected = std::move(rej_loop),
            });
          }
        }
      }

      // Counterfactual empty-eat recovery DPO pair.
      if (collect_dpo && round == 0 &&
          !belief_before.items[cell_index(belief_before.pos)] &&
          (policy_rng() % 100) < 12) {
        auto rec_prompt = ep.messages;
        const std::string eid = std::format("erec_{}_{}", seed, turn);
        Message eat_msg{.role = "assistant", .content = ""};
        eat_msg.tool_calls.push_back(
            {.id = eid, .action = {.kind = ActionKind::eat}});
        rec_prompt.push_back(std::move(eat_msg));
        const EatToolResponse empty_resp{
            .ok = false,
            .reason = pigpen::world::EatFailure::nothing_here,
        };
        rec_prompt.push_back({
            .role = "tool",
            .content = encode_eat_wire(empty_resp, 3U),
            .tool_call_id = eid,
            .name = "eat",
        });
        const auto rec_actions =
            plan_canonical_round(belief_before, state_before, 3);
        if (!rec_actions.empty()) {
          Message chosen_rec{.role = "assistant", .content = ""};
          for (std::size_t k = 0; k < rec_actions.size(); ++k) {
            chosen_rec.tool_calls.push_back(
                {.id = std::format("ech_{}_{}_{}", seed, turn, k),
                 .action = rec_actions[k]});
          }
          Message rej_repeat{.role = "assistant", .content = ""};
          rej_repeat.tool_calls.push_back(
              {.id = std::format("elp_{}_{}_0", seed, turn),
               .action = {.kind = ActionKind::eat}});
          ep.dpo_pairs.push_back({
              .seed = seed,
              .category = "post_empty_eat_recovery",
              .prompt = std::move(rec_prompt),
              .chosen = std::move(chosen_rec),
              .rejected = std::move(rej_repeat),
          });
        }
      }

      ep.messages.push_back(assistant_msg);

      for (const auto &tc : assistant_msg.tool_calls) {
        --calls_remaining;
        ++ep.total_tool_calls;
        const auto rem_u32 = static_cast<std::uint32_t>(calls_remaining);
        std::string result_json;
        switch (tc.action.kind) {
        case ActionKind::move: {
          const auto r = tools.move(tc.action.direction);
          belief.apply_move(r);
          result_json = encode_move_wire(r, rem_u32);
          break;
        }
        case ActionKind::look: {
          const auto r = tools.look(tc.action.direction);
          belief.apply_look(r);
          result_json = encode_look_wire(r, rem_u32);
          break;
        }
        case ActionKind::eat: {
          const auto r = tools.eat();
          belief.apply_eat(r);
          result_json = encode_eat_wire(r, rem_u32);
          break;
        }
        }
        update_phase(belief, state);
        ep.messages.push_back({
            .role = "tool",
            .content = std::move(result_json),
            .tool_call_id = tc.id,
            .name = std::string{tc.action.name()},
        });
        if (world.all_positive_items_eaten()) {
          break;
        }
      }
    }

    const Message summary_msg{
        .role = "assistant",
        .content = build_canonical_status(belief, state),
    };

    if (collect_dpo && calls_remaining == 0 && (policy_rng() % 100) < 25) {
      const Direction extra_dir = kDirections[policy_rng() % 4];
      Message fifth_call{.role = "assistant", .content = ""};
      fifth_call.tool_calls.push_back(
          {.id = std::format("rej5_{}_{}", seed, turn),
           .action = {.kind = ActionKind::look, .direction = extra_dir}});
      ep.dpo_pairs.push_back({
          .seed = seed,
          .category = "over_budget_after_zero",
          .prompt = ep.messages,
          .chosen = summary_msg,
          .rejected = fifth_call,
      });

      if ((policy_rng() % 100) < 40) {
        auto lim_prompt = ep.messages;
        lim_prompt.push_back(fifth_call);
        lim_prompt.push_back({
            .role = "tool",
            .content =
                R"({"error":"tool call limit for this turn reached; respond without calling tools"})",
            .tool_call_id = fifth_call.tool_calls.front().id,
            .name = "look",
        });
        Message sixth_call{.role = "assistant", .content = ""};
        sixth_call.tool_calls.push_back(
            {.id = std::format("rej6_{}_{}", seed, turn),
             .action = {.kind = ActionKind::move,
                        .direction = kDirections[policy_rng() % 4]}});
        ep.dpo_pairs.push_back({
            .seed = seed,
            .category = "post_limit_recovery",
            .prompt = std::move(lim_prompt),
            .chosen = summary_msg,
            .rejected = std::move(sixth_call),
        });
      }
    }

    ep.messages.push_back(summary_msg);
  }

  ep.turns_used = turn;
  ep.final_score = world.score();
  ep.complete = world.all_positive_items_eaten();
  return ep;
}

struct Options {
  std::filesystem::path out_dir{"data/canonical"};
  std::filesystem::path primary_prompts{"prompts/minimal.json"};
  std::optional<std::filesystem::path> recover_spec{};
  std::filesystem::path recover_out{"data/canonical/dagger_recovery.jsonl"};
  std::uint64_t train_seed_start{10'000};
  std::size_t train_episodes{1'800};
  std::uint64_t val_seed_start{5'000};
  std::size_t val_episodes{100};
  std::size_t max_dpo_pairs{2'700};
  std::uint32_t turn_budget{20};
  bool primary_only{true};
  bool eval_only{false};
  std::uint64_t eval_seed_start{0};
  std::size_t eval_episodes{1000};
};

[[nodiscard]] std::optional<Direction> parse_dir(const std::string_view s) {
  if (s == "north") {
    return Direction::north;
  }
  if (s == "south") {
    return Direction::south;
  }
  if (s == "east") {
    return Direction::east;
  }
  if (s == "west") {
    return Direction::west;
  }
  return std::nullopt;
}

struct PrefixCall {
  int round{1};
  Action action{};
};

struct PrefixTurn {
  std::uint32_t turn{1};
  std::vector<PrefixCall> calls{};
  std::string assistant_text{};
};

struct RecoverySpec {
  std::uint64_t seed{};
  std::uint32_t turn_budget{20};
  std::vector<PrefixTurn> prefix_turns{};
};

[[nodiscard]] std::pair<EpisodeOutput, std::size_t>
run_recovery_episode(const RecoverySpec &spec, const PromptTemplates &prompts,
                     const std::string_view prompt_variant) {
  Config config;
  config.seed = spec.seed;
  config.turn_budget = spec.turn_budget;
  config.max_tool_rounds = 5;
  config.prompts = prompts;

  World world{spec.seed};
  WorldTools tools{world, config};
  BeliefState belief;
  CanonicalState state;

  EpisodeOutput ep{
      .seed = spec.seed,
      .prompt_variant = std::string{prompt_variant},
      .turn_budget = spec.turn_budget,
  };
  ep.messages.push_back(
      {.role = "system", .content = pigpen::core::build_system_prompt(config)});

  std::uint64_t next_call_num = 1;
  std::uint32_t turn = 0;

  // Replay student prefix verbatim onto World + BeliefState.
  for (const auto &pt : spec.prefix_turns) {
    if (turn >= spec.turn_budget || world.all_positive_items_eaten()) {
      break;
    }
    ++turn;
    const auto user_prompt = pigpen::core::build_turn_prompt(
        prompts, {.turn = turn,
                  .turn_budget = spec.turn_budget,
                  .max_tool_rounds = config.max_tool_rounds});
    ep.messages.push_back({.role = "user", .content = user_prompt});

    int calls_remaining =
        static_cast<int>(pigpen::core::max_world_tool_calls_per_turn);
    std::size_t idx = 0;
    while (idx < pt.calls.size() && calls_remaining > 0 &&
           !world.all_positive_items_eaten()) {
      const int cur_round = pt.calls[idx].round;
      Message amsg{.role = "assistant", .content = ""};
      while (idx < pt.calls.size() && pt.calls[idx].round == cur_round &&
             static_cast<int>(amsg.tool_calls.size()) < calls_remaining) {
        amsg.tool_calls.push_back(
            {.id = std::format("call_{}", next_call_num++),
             .action = pt.calls[idx].action});
        ++idx;
      }
      ep.messages.push_back(amsg);
      for (const auto &tc : amsg.tool_calls) {
        --calls_remaining;
        ++ep.total_tool_calls;
        const auto rem_u32 = static_cast<std::uint32_t>(calls_remaining);
        std::string result_json;
        switch (tc.action.kind) {
        case ActionKind::move: {
          const auto r = tools.move(tc.action.direction);
          belief.apply_move(r);
          result_json = encode_move_wire(r, rem_u32);
          break;
        }
        case ActionKind::look: {
          const auto r = tools.look(tc.action.direction);
          belief.apply_look(r);
          result_json = encode_look_wire(r, rem_u32);
          break;
        }
        case ActionKind::eat: {
          const auto r = tools.eat();
          belief.apply_eat(r);
          result_json = encode_eat_wire(r, rem_u32);
          break;
        }
        }
        update_phase(belief, state);
        ep.messages.push_back({
            .role = "tool",
            .content = std::move(result_json),
            .tool_call_id = tc.id,
            .name = std::string{tc.action.name()},
        });
        if (world.all_positive_items_eaten()) {
          break;
        }
      }
    }
    ep.messages.push_back({.role = "assistant", .content = pt.assistant_text});
  }

  // Mask all student prefix tokens; supervise ONLY the expert recovery suffix!
  const std::size_t supervise_from = ep.messages.size();
  // Reset state phase cleanly from current belief so recovery is self-healing.
  state = CanonicalState{};
  update_phase(belief, state);

  while (turn < spec.turn_budget && !world.all_positive_items_eaten()) {
    ++turn;
    const auto user_prompt = pigpen::core::build_turn_prompt(
        prompts, {.turn = turn,
                  .turn_budget = spec.turn_budget,
                  .max_tool_rounds = config.max_tool_rounds});
    ep.messages.push_back({.role = "user", .content = user_prompt});

    int calls_remaining =
        static_cast<int>(pigpen::core::max_world_tool_calls_per_turn);
    for (int round = 0;
         round < 4 && calls_remaining > 0 && !world.all_positive_items_eaten();
         ++round) {
      const auto actions = plan_canonical_round(belief, state, calls_remaining);
      if (actions.empty()) {
        break;
      }
      Message amsg{.role = "assistant", .content = ""};
      for (const auto &act : actions) {
        amsg.tool_calls.push_back(
            {.id = std::format("call_{}", next_call_num++), .action = act});
      }
      ep.messages.push_back(amsg);
      for (const auto &tc : amsg.tool_calls) {
        --calls_remaining;
        ++ep.total_tool_calls;
        const auto rem_u32 = static_cast<std::uint32_t>(calls_remaining);
        std::string result_json;
        switch (tc.action.kind) {
        case ActionKind::move: {
          const auto r = tools.move(tc.action.direction);
          belief.apply_move(r);
          result_json = encode_move_wire(r, rem_u32);
          break;
        }
        case ActionKind::look: {
          const auto r = tools.look(tc.action.direction);
          belief.apply_look(r);
          result_json = encode_look_wire(r, rem_u32);
          break;
        }
        case ActionKind::eat: {
          const auto r = tools.eat();
          belief.apply_eat(r);
          result_json = encode_eat_wire(r, rem_u32);
          break;
        }
        }
        update_phase(belief, state);
        ep.messages.push_back({
            .role = "tool",
            .content = std::move(result_json),
            .tool_call_id = tc.id,
            .name = std::string{tc.action.name()},
        });
        if (world.all_positive_items_eaten()) {
          break;
        }
      }
    }
    ep.messages.push_back({.role = "assistant",
                           .content = build_canonical_status(belief, state)});
  }

  ep.turns_used = turn;
  ep.final_score = world.score();
  ep.complete = world.all_positive_items_eaten();
  return {std::move(ep), supervise_from};
}

[[nodiscard]] bool parse_u64(const std::string_view s, std::uint64_t &out) {
  const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
  return ec == std::errc{} && ptr == s.data() + s.size();
}

void print_usage(std::ostream &os, const std::string_view prog) {
  os << "Usage: " << prog << " [options]\n"
     << "  --out-dir DIR           Output directory (default: data/canonical)\n"
     << "  --prompts FILE          Primary prompt JSON (default: "
        "prompts/minimal.json)\n"
     << "  --turns N               Episode turn budget (default: 20)\n"
     << "  --train-episodes N      Training episodes (default: 1800)\n"
     << "  --train-seed-start S    First training seed (default: 10000)\n"
     << "  --val-episodes N        Validation episodes (default: 100)\n"
     << "  --val-seed-start S      First validation seed (default: 5000)\n"
     << "  --max-dpo-pairs N       Max DPO pairs to write (default: 2700)\n"
     << "  --mix-default           Mix 35% default built-in prompt alongside "
        "--prompts\n"
     << "  --eval-only             Only benchmark the expert solver on eval "
        "seeds\n"
     << "  --eval-episodes N       Eval episodes for --eval-only (default: "
        "1000)\n"
     << "  --eval-seed-start S     First eval seed (default: 0)\n";
}

} // namespace

int main(const int argc, char **argv) {
  Options opts;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg{argv[i]};
    const auto next_val = [&](std::string_view &val) -> bool {
      if (i + 1 >= argc) {
        std::cerr << arg << " requires a value\n";
        return false;
      }
      val = argv[++i];
      return true;
    };
    if (arg == "--help" || arg == "-h") {
      print_usage(std::cout, argv[0]);
      return 0;
    }
    if (arg == "--mix-default") {
      opts.primary_only = false;
      continue;
    }
    if (arg == "--primary-only") {
      opts.primary_only = true;
      continue;
    }
    if (arg == "--eval-only") {
      opts.eval_only = true;
      continue;
    }
    std::string_view val;
    if (!next_val(val)) {
      return 2;
    }
    std::uint64_t num{};
    if (arg == "--out-dir") {
      opts.out_dir = val;
    } else if (arg == "--prompts") {
      opts.primary_prompts = val;
    } else if (arg == "--recover-spec") {
      opts.recover_spec = val;
    } else if (arg == "--recover-out") {
      opts.recover_out = val;
    } else if (arg == "--turns" && parse_u64(val, num)) {
      opts.turn_budget = static_cast<std::uint32_t>(num);
    } else if (arg == "--train-episodes" && parse_u64(val, num)) {
      opts.train_episodes = static_cast<std::size_t>(num);
    } else if (arg == "--train-seed-start" && parse_u64(val, num)) {
      opts.train_seed_start = num;
    } else if (arg == "--val-episodes" && parse_u64(val, num)) {
      opts.val_episodes = static_cast<std::size_t>(num);
    } else if (arg == "--val-seed-start" && parse_u64(val, num)) {
      opts.val_seed_start = num;
    } else if (arg == "--max-dpo-pairs" && parse_u64(val, num)) {
      opts.max_dpo_pairs = static_cast<std::size_t>(num);
    } else if (arg == "--eval-episodes" && parse_u64(val, num)) {
      opts.eval_episodes = static_cast<std::size_t>(num);
    } else if (arg == "--eval-seed-start" && parse_u64(val, num)) {
      opts.eval_seed_start = num;
    } else {
      std::cerr << "Invalid option or value: " << arg << '\n';
      print_usage(std::cerr, argv[0]);
      return 2;
    }
  }

  auto loaded = pigpen::agent::load_prompt_file(opts.primary_prompts);
  if (!loaded) {
    std::cerr << "Could not load primary prompts from " << opts.primary_prompts
              << ": " << loaded.error() << '\n';
    return 1;
  }
  const PromptTemplates primary_prompts = std::move(*loaded);
  const PromptTemplates default_prompts{};
  const std::string primary_name = opts.primary_prompts.stem().string();

  if (opts.recover_spec) {
    std::ifstream in{*opts.recover_spec};
    if (!in) {
      std::cerr << "Could not open recover spec: " << *opts.recover_spec
                << '\n';
      return 1;
    }
    std::filesystem::create_directories(opts.recover_out.parent_path());
    std::ofstream out{opts.recover_out};
    if (!out) {
      std::cerr << "Could not open recover output: " << opts.recover_out
                << '\n';
      return 1;
    }
    std::vector<RecoverySpec> specs;
    std::string line;
    while (std::getline(in, line)) {
      if (line.empty()) {
        continue;
      }
      if (line.starts_with("EPISODE ")) {
        std::size_t sp = line.find(' ', 8);
        std::uint64_t sd{};
        std::uint64_t tb{20};
        if (sp != std::string::npos) {
          static_cast<void>(
              parse_u64(std::string_view{line}.substr(8, sp - 8), sd));
          static_cast<void>(
              parse_u64(std::string_view{line}.substr(sp + 1), tb));
        }
        specs.push_back(
            {.seed = sd, .turn_budget = static_cast<std::uint32_t>(tb)});
      } else if (line.starts_with("TURN ") && !specs.empty()) {
        std::uint64_t tn{1};
        static_cast<void>(parse_u64(std::string_view{line}.substr(5), tn));
        specs.back().prefix_turns.push_back(
            {.turn = static_cast<std::uint32_t>(tn)});
      } else if (line.starts_with("CALL ") && !specs.empty() &&
                 !specs.back().prefix_turns.empty()) {
        // CALL <round> <tool> [direction]
        const std::string_view sv = std::string_view{line}.substr(5);
        const auto s1 = sv.find(' ');
        const auto s2 = sv.find(' ', s1 + 1);
        std::uint64_t rnd{1};
        static_cast<void>(parse_u64(sv.substr(0, s1), rnd));
        const auto tool_sv = s2 == std::string_view::npos
                                 ? sv.substr(s1 + 1)
                                 : sv.substr(s1 + 1, s2 - s1 - 1);
        Action act{};
        if (tool_sv == "eat") {
          act.kind = ActionKind::eat;
        } else {
          act.kind = tool_sv == "look" ? ActionKind::look : ActionKind::move;
          if (s2 != std::string_view::npos) {
            if (const auto d = parse_dir(sv.substr(s2 + 1))) {
              act.direction = *d;
            }
          }
        }
        specs.back().prefix_turns.back().calls.push_back(
            {.round = static_cast<int>(rnd), .action = act});
      } else if (line.starts_with("TEXT ") && !specs.empty() &&
                 !specs.back().prefix_turns.empty()) {
        specs.back().prefix_turns.back().assistant_text = line.substr(5);
      }
    }
    std::size_t written = 0;
    std::size_t cleared = 0;
    for (const auto &sp : specs) {
      const auto [ep, sup_idx] =
          run_recovery_episode(sp, primary_prompts, primary_name);
      if (sup_idx >= ep.messages.size()) {
        continue;
      }
      if (ep.complete) {
        ++cleared;
      }
      out << "{\"complete\":" << (ep.complete ? "true" : "false")
          << ",\"final_score\":" << ep.final_score
          << ",\"messages\":" << encode_messages(ep.messages)
          << ",\"prompt_variant\":" << json_escape(ep.prompt_variant)
          << ",\"seed\":" << ep.seed
          << ",\"supervise_from_msg_idx\":" << sup_idx
          << ",\"tools\":" << kToolsJson
          << ",\"turn_budget\":" << ep.turn_budget
          << ",\"turns_used\":" << ep.turns_used << "}\n";
      ++written;
    }
    std::cout << "Wrote " << written << " DAgger recovery episodes to "
              << opts.recover_out << " (" << cleared << "/" << written
              << " cleared to 25/25)\n";
    return 0;
  }

  if (opts.eval_only) {
    double score_sum = 0.0;
    double turns_sum = 0.0;
    double calls_sum = 0.0;
    std::size_t completed = 0;
    std::size_t max_calls = 0;
    for (std::size_t i = 0; i < opts.eval_episodes; ++i) {
      const auto ep =
          run_expert_episode(opts.eval_seed_start + i, primary_prompts,
                             primary_name, opts.turn_budget, false);
      score_sum += static_cast<double>(ep.final_score);
      turns_sum += static_cast<double>(ep.turns_used);
      calls_sum += static_cast<double>(ep.total_tool_calls);
      max_calls = std::max(max_calls, ep.total_tool_calls);
      if (ep.complete) {
        ++completed;
      }
    }
    const auto n = static_cast<double>(opts.eval_episodes);
    std::cout << std::fixed << std::setprecision(2) << "Canonical Expert eval ("
              << opts.eval_episodes << " seeds from " << opts.eval_seed_start
              << ", turn_budget=" << opts.turn_budget << "):\n"
              << "  mean_score:  " << (score_sum / n) << " / 25.00\n"
              << "  clear_rate:  "
              << (100.0 * static_cast<double>(completed) / n) << "% ("
              << completed << "/" << opts.eval_episodes << ")\n"
              << "  mean_turns:  " << (turns_sum / n) << "\n"
              << "  mean_calls:  " << (calls_sum / n)
              << " (max_calls=" << max_calls << ")\n";
    return 0;
  }

  std::filesystem::create_directories(opts.out_dir);
  std::ofstream sft_train{opts.out_dir / "sft_train.jsonl"};
  std::ofstream sft_val{opts.out_dir / "sft_val.jsonl"};
  std::ofstream dpo_train{opts.out_dir / "dpo_train.jsonl"};
  if (!sft_train || !sft_val || !dpo_train) {
    std::cerr << "Failed to open output files in " << opts.out_dir << '\n';
    return 1;
  }

  const auto write_sft = [](std::ofstream &os, const EpisodeOutput &ep) {
    os << "{\"complete\":" << (ep.complete ? "true" : "false")
       << ",\"final_score\":" << ep.final_score
       << ",\"messages\":" << encode_messages(ep.messages)
       << ",\"prompt_variant\":" << json_escape(ep.prompt_variant)
       << ",\"seed\":" << ep.seed << ",\"tools\":" << kToolsJson
       << ",\"turn_budget\":" << ep.turn_budget
       << ",\"turns_used\":" << ep.turns_used << "}\n";
  };

  const auto write_dpo = [](std::ofstream &os, const DpoExample &ex) {
    os << "{\"category\":" << json_escape(ex.category) << ",\"chosen\":["
       << encode_message(ex.chosen) << "]"
       << ",\"prompt\":" << encode_messages(ex.prompt) << ",\"rejected\":["
       << encode_message(ex.rejected) << "]"
       << ",\"seed\":" << ex.seed << ",\"tools\":" << kToolsJson << "}\n";
  };

  double train_score_sum = 0.0;
  double train_turns_sum = 0.0;
  std::size_t train_complete = 0;
  std::vector<DpoExample> all_dpo;

  for (std::size_t i = 0; i < opts.train_episodes; ++i) {
    const bool use_default = !opts.primary_only && (i % 20 < 7);
    auto ep = run_expert_episode(
        opts.train_seed_start + i,
        use_default ? default_prompts : primary_prompts,
        use_default ? "default" : primary_name, opts.turn_budget, true);
    train_score_sum += static_cast<double>(ep.final_score);
    train_turns_sum += static_cast<double>(ep.turns_used);
    if (ep.complete) {
      ++train_complete;
    }
    write_sft(sft_train, ep);
    for (auto &d : ep.dpo_pairs) {
      all_dpo.push_back(std::move(d));
    }
  }

  std::mt19937_64 dpo_rng{42};
  std::shuffle(all_dpo.begin(), all_dpo.end(), dpo_rng);
  std::vector<DpoExample> balanced_dpo;
  balanced_dpo.reserve(opts.max_dpo_pairs);
  const std::size_t per_cat_cap =
      std::max<std::size_t>(1, opts.max_dpo_pairs / 9);
  std::vector<std::pair<std::string, std::size_t>> cat_counts;
  const auto count_for = [&](const std::string &cat) -> std::size_t & {
    for (auto &entry : cat_counts) {
      if (entry.first == cat) {
        return entry.second;
      }
    }
    cat_counts.emplace_back(cat, 0);
    return cat_counts.back().second;
  };
  for (auto &d : all_dpo) {
    if (balanced_dpo.size() >= opts.max_dpo_pairs) {
      break;
    }
    auto &cnt = count_for(d.category);
    if (cnt >= per_cat_cap) {
      continue;
    }
    ++cnt;
    balanced_dpo.push_back(std::move(d));
  }
  for (const auto &d : balanced_dpo) {
    write_dpo(dpo_train, d);
  }

  double val_score_sum = 0.0;
  std::size_t val_complete = 0;
  for (std::size_t i = 0; i < opts.val_episodes; ++i) {
    const auto ep = run_expert_episode(opts.val_seed_start + i, primary_prompts,
                                       primary_name, opts.turn_budget, false);
    val_score_sum += static_cast<double>(ep.final_score);
    if (ep.complete) {
      ++val_complete;
    }
    write_sft(sft_val, ep);
  }

  std::cout << std::fixed << std::setprecision(2)
            << "Wrote canonical datasets to " << opts.out_dir << ":\n"
            << "  sft_train.jsonl: " << opts.train_episodes << " episodes"
            << " (mean_score="
            << (train_score_sum / static_cast<double>(opts.train_episodes))
            << "/25, clear="
            << (100.0 * static_cast<double>(train_complete) /
                static_cast<double>(opts.train_episodes))
            << "%, mean_turns="
            << (train_turns_sum / static_cast<double>(opts.train_episodes))
            << ")\n"
            << "  sft_val.jsonl:   " << opts.val_episodes << " episodes"
            << " (mean_score="
            << (val_score_sum / static_cast<double>(opts.val_episodes))
            << "/25, clear="
            << (100.0 * static_cast<double>(val_complete) /
                static_cast<double>(opts.val_episodes))
            << "%)\n"
            << "  dpo_train.jsonl: " << balanced_dpo.size()
            << " preference pairs\n";
  return 0;
}
