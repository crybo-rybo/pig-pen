/// @file config.hpp
/// @brief Episode settings shared verbatim by the GUI and headless front
/// ends.
#pragma once

#include "core/prompt_templates.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace pigpen::core {

/// @brief Hard limit on tool requests per turn, enforced by Scry before
/// dispatch; unknown tools and invalid arguments also spend this budget.
inline constexpr std::uint32_t max_world_tool_calls_per_turn{4};
/// @brief Inclusive upper bounds Session::create accepts.
inline constexpr std::uint32_t turn_budget_limit{10'000};
inline constexpr std::uint32_t tool_rounds_limit{64};
inline constexpr std::uint32_t max_output_tokens_limit{131'072};

/// @brief Reasoning behavior requested from OpenAI-compatible servers.
enum class ReasoningMode : std::uint8_t {
  disabled,
  provider_default,
};

/// @brief Canonical spelling of @p mode, matching CLI and JSONL records.
[[nodiscard]] constexpr std::string_view
reasoning_mode_name(const ReasoningMode mode) noexcept {
  switch (mode) {
  case ReasoningMode::disabled:
    return "disabled";
  case ReasoningMode::provider_default:
    return "provider_default";
  }
  return "unknown";
}

/// @note The three visibility flags change only what the model is told; the
/// world, the scoring, and the log always record the truth.
struct Config {
  std::string base_url{"http://127.0.0.1:11434/v1"};
  /// Exact provider model identifier. It is forwarded without normalization.
  std::string model{};
  std::uint64_t seed{};
  std::uint32_t turn_budget{20};
  std::uint32_t max_tool_rounds{5};
  std::uint32_t max_output_tokens{2'048};
  double temperature{0.0};
  /// Optional nucleus sampling parameter in [0.0, 1.0]; omitted when unset.
  std::optional<double> top_p{};
  /// Provider sampling seed, independent of the world seed. Sent as the
  /// OpenAI-compatible `seed` field when set and omitted when unset;
  /// repeatability is best-effort and entirely up to the server.
  std::optional<std::uint32_t> sampling_seed{};
  /// Request reasoning disabled (`reasoning_effort: "none"`) or defer to the
  /// server/model default.
  ReasoningMode reasoning_mode{ReasoningMode::disabled};

  /// Include the item/reward table in the system prompt.
  bool known_item_values{true};
  /// Include numeric reward and cumulative score in successful eat results.
  bool reward_feedback{true};
  /// Report occupied cells as "something" rather than revealing item types.
  bool opaque_look{false};

  /// Every piece of text sent to the model; Session::create rejects invalid
  /// templates.
  PromptTemplates prompts{};

  friend bool operator==(const Config &, const Config &) = default;
};

} // namespace pigpen::core
