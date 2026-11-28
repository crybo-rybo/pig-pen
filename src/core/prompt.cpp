/// @file prompt.cpp
/// @brief Renders the system prompt and per-turn nudge from PromptTemplates.
#include "core/prompt.hpp"

#include "core/prompt_render.hpp"
#include "world/world.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace pigpen::core {
namespace {

using Variables = std::vector<PromptVariable>;

/// @brief Adds the variables that every template except `description` and
/// `guidance_header` may use.
[[nodiscard]] Variables with_common(Variables variables,
                                    const std::uint32_t turn_budget,
                                    const std::uint32_t max_tool_rounds) {
  variables.append_range(Variables{
      {.name = "spawn_x", .value = std::to_string(world::World::spawn.x)},
      {.name = "spawn_y", .value = std::to_string(world::World::spawn.y)},
      {.name = "turn_budget", .value = std::to_string(turn_budget)},
      {.name = "max_tool_rounds", .value = std::to_string(max_tool_rounds)},
      {.name = "max_tool_calls",
       .value = std::to_string(max_world_tool_calls_per_turn)},
  });
  return variables;
}

[[nodiscard]] Variables section_variables(const Config &config) {
  return with_common({}, config.turn_budget, config.max_tool_rounds);
}

/// @brief The variables of `system`: each section, already rendered.
[[nodiscard]] Variables system_variables(const Config &config) {
  const auto &prompts = config.prompts;
  const auto common = section_variables(config);
  const auto section = [&common](const std::string &text) {
    return render_template(text, common);
  };
  return with_common(
      {
          {.name = "embodiment", .value = section(prompts.embodiment)},
          {.name = "coordinates", .value = section(prompts.coordinates)},
          {.name = "world_tools", .value = section(prompts.world_tools)},
          {.name = "item_values",
           .value = section(config.known_item_values ? prompts.known_values
                                                     : prompts.hidden_values)},
          {.name = "look",
           .value = section(config.opaque_look ? prompts.opaque_look
                                               : prompts.transparent_look)},
          {.name = "feedback",
           .value =
               section(config.reward_feedback ? prompts.reward_feedback
                                              : prompts.withheld_feedback)},
          {.name = "limits", .value = section(prompts.limits)},
      },
      config.turn_budget, config.max_tool_rounds);
}

/// @brief The variables of `turn_instructions` and `zero_tool_correction`.
[[nodiscard]] Variables turn_variables(const TurnPromptInput &input) {
  const auto remaining =
      input.turn_budget > input.turn ? input.turn_budget - input.turn : 0U;
  return with_common(
      {
          {.name = "turn", .value = std::to_string(input.turn)},
          {.name = "turns_remaining", .value = std::to_string(remaining)},
      },
      input.turn_budget, input.max_tool_rounds);
}

/// @brief The variables of `round_limit_notice`.
[[nodiscard]] Variables round_limit_variables(const TurnPromptInput &input) {
  auto variables = turn_variables(input);
  variables.insert(variables.begin() + 2,
                   {.name = "unexecuted_tool_calls",
                    .value = std::to_string(input.unexecuted_tool_calls)});
  return variables;
}

} // namespace

std::expected<void, std::string>
validate_prompts(const PromptTemplates &prompts) {
  // Validation uses the variable lists that rendering uses, with sample
  // values, so the allowed names and the supplied names cannot drift apart.
  const Config sample{};
  const auto sections = section_variables(sample);
  const auto system = system_variables(sample);
  const auto turn = turn_variables({});
  const auto round_limit = round_limit_variables({});
  const Variables none{};

  struct Field {
    std::string_view name;
    const std::string &text;
    const Variables &variables;
  };
  const std::array fields{
      Field{"description", prompts.description, none},
      Field{"system", prompts.system, system},
      Field{"embodiment", prompts.embodiment, sections},
      Field{"coordinates", prompts.coordinates, sections},
      Field{"world_tools", prompts.world_tools, sections},
      Field{"known_values", prompts.known_values, sections},
      Field{"hidden_values", prompts.hidden_values, sections},
      Field{"opaque_look", prompts.opaque_look, sections},
      Field{"transparent_look", prompts.transparent_look, sections},
      Field{"reward_feedback", prompts.reward_feedback, sections},
      Field{"withheld_feedback", prompts.withheld_feedback, sections},
      Field{"limits", prompts.limits, sections},
      Field{"turn_instructions", prompts.turn_instructions, turn},
      Field{"zero_tool_correction", prompts.zero_tool_correction, turn},
      Field{"round_limit_notice", prompts.round_limit_notice, round_limit},
      Field{"guidance_header", prompts.guidance_header, none},
  };
  for (const auto &field : fields) {
    if (auto checked = check_template(field.text, field.variables); !checked) {
      return std::unexpected("prompts." + std::string{field.name} + ": " +
                             checked.error());
    }
  }
  return {};
}

std::string build_system_prompt(const Config &config) {
  return render_template(config.prompts.system, system_variables(config));
}

std::string build_turn_prompt(const PromptTemplates &prompts,
                              const TurnPromptInput &input) {
  const auto variables = turn_variables(input);
  auto prompt = render_template(prompts.turn_instructions, variables);
  if (input.recover_zero_tool_turn) {
    prompt += render_template(prompts.zero_tool_correction, variables);
  }
  if (input.unexecuted_tool_calls != 0U) {
    prompt += render_template(prompts.round_limit_notice,
                              round_limit_variables(input));
  }
  if (!input.human_input.empty()) {
    prompt += render_template(prompts.guidance_header, {});
    prompt += input.human_input;
  }
  return prompt;
}

} // namespace pigpen::core
