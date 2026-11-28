/// @file prompt_tests.cpp
/// @brief Covers Config defaults and that each prompt flag says what it
/// claims — including that the hidden-values prompt never leaks the reward
/// table.

#include "core/prompt.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

TEST_CASE("Agent configuration requires callers to select a model") {
  const pigpen::core::Config config;

  CHECK(config.base_url == "http://127.0.0.1:11434/v1");
  CHECK(config.model.empty());
  CHECK(config.seed == 0);
  CHECK(config.turn_budget == 20);
  CHECK(config.max_tool_rounds == 5);
  CHECK(config.max_output_tokens == 2'048);
  CHECK(pigpen::core::max_world_tool_calls_per_turn == 4);
  CHECK(config.temperature == 0.0);
  CHECK_FALSE(config.top_p.has_value());
  CHECK(config.reasoning_mode == pigpen::core::ReasoningMode::disabled);
  CHECK(config.known_item_values);
  CHECK(config.reward_feedback);
  CHECK_FALSE(config.opaque_look);
}

TEST_CASE(
    "System prompt establishes embodiment tools autonomy and finite limits") {
  pigpen::core::Config config;
  config.turn_budget = 11;
  config.max_tool_rounds = 6;
  const auto prompt = pigpen::core::build_system_prompt(config);

  CHECK(prompt.contains("autonomous blob"));
  CHECK(prompt.contains("Act on your own immediately"));
  CHECK(prompt.contains("do not wait for the human"));
  CHECK(prompt.contains("south-west corner is (0,0)"));
  CHECK(prompt.contains("x grows east and y grows north"));
  CHECK(prompt.contains("begin at (5,5)"));
  CHECK(prompt.contains("look(direction)"));
  CHECK(prompt.contains("move(direction)"));
  CHECK(prompt.contains("eat()"));
  CHECK(prompt.contains("at most 11 conversation turns"));
  CHECK(prompt.contains("at most 6 tool rounds per turn"));
  CHECK(prompt.contains("allows at most 4 world-tool requests"));
  CHECK(prompt.contains("including invalid requests"));
  CHECK(prompt.contains("followed by a short final action summary"));
  CHECK(prompt.contains("Prioritize calling the registered world tools"));
  CHECK(prompt.contains("over extended thinking"));
  CHECK(prompt.contains("Use look and move calls proactively"));
  CHECK(prompt.contains("move never collects or consumes an item"));
  CHECK(prompt.contains("Only eat can consume one"));
  CHECK(prompt.contains("call eat while still on that cell"));
  CHECK(prompt.contains("Do not provide hidden chain-of-thought"));
}

TEST_CASE("Known-values prompt states the complete reward table") {
  pigpen::core::Config config;
  config.known_item_values = true;
  const auto prompt = pigpen::core::build_system_prompt(config);

  CHECK(prompt.contains("berry = +1"));
  CHECK(prompt.contains("apple = +3"));
  CHECK(prompt.contains("truffle = +10"));
  CHECK(prompt.contains("toadstool = -5"));
  CHECK(prompt.contains("Avoid eating negative-value food"));
  CHECK(prompt.contains("Walking across a toadstool cell is safe"));
  CHECK(prompt.contains("avoid eating the toadstool, not traversing"));
}

TEST_CASE("Hidden-values prompt does not leak the reward table") {
  pigpen::core::Config config;
  config.known_item_values = false;
  const auto prompt = pigpen::core::build_system_prompt(config);

  CHECK(prompt.contains("Item values are hidden"));
  CHECK(prompt.contains("Different foods can have different values"));
  CHECK_FALSE(prompt.contains("berry ="));
  CHECK_FALSE(prompt.contains("apple ="));
  CHECK_FALSE(prompt.contains("truffle ="));
  CHECK_FALSE(prompt.contains("toadstool ="));
  CHECK_FALSE(prompt.contains("+10"));
  CHECK_FALSE(prompt.contains("-5"));
}

TEST_CASE("Prompt accurately describes observation and feedback toggles") {
  pigpen::core::Config transparent;
  const auto default_prompt = pigpen::core::build_system_prompt(transparent);
  CHECK(default_prompt.contains("look identifies the item type"));
  CHECK(default_prompt.contains("numeric reward and your cumulative score"));

  auto opaque = transparent;
  opaque.opaque_look = true;
  opaque.reward_feedback = false;
  const auto experimental_prompt = pigpen::core::build_system_prompt(opaque);
  CHECK(experimental_prompt.contains("as 'something'"));
  CHECK(experimental_prompt.contains("without revealing its item type"));
  CHECK(experimental_prompt.contains("withholds numeric reward"));
}

TEST_CASE("Turn prompts sustain exploration and carry optional human input") {
  const pigpen::core::PromptTemplates prompts;
  const auto automatic =
      pigpen::core::build_turn_prompt(prompts, {.turn = 7, .turn_budget = 20});
  CHECK(automatic.contains("Continue exploring autonomously"));
  CHECK(automatic.contains("up to 4 world-tool calls"));
  CHECK(automatic.contains("brief action summary"));
  CHECK(automatic.contains("move never eats an item"));
  CHECK(automatic.contains("call eat explicitly"));
  CHECK(automatic.contains("Turn 7 of 20."));
  CHECK(automatic.contains("Automatic turn instructions:"));

  const auto guided = pigpen::core::build_turn_prompt(
      prompts, {.turn = 8,
                .turn_budget = 20,
                .human_input = "Please inspect the north wall."});
  CHECK(guided.contains("Turn 8 of 20."));
  CHECK(guided.contains("Human guidance:\nPlease inspect the north wall."));
  CHECK(guided.contains("up to 4 world-tool calls"));

  const auto corrective = pigpen::core::build_turn_prompt(
      prompts, {.turn = 9, .turn_budget = 20, .recover_zero_tool_turn = true});
  CHECK(corrective.contains("previous turn executed zero world tools"));
  CHECK(corrective.contains("Model narration is not an action"));
  CHECK(corrective.contains("Begin this turn with a valid"));
}

TEST_CASE("turn recovery instructions remain separate from human guidance") {
  const pigpen::core::PromptTemplates prompts;
  const auto prompt = pigpen::core::build_turn_prompt(
      prompts, {.turn = 2,
                .turn_budget = 20,
                .human_input = "Please inspect the north wall.",
                .recover_zero_tool_turn = true,
                .unexecuted_tool_calls = 3});
  const auto notice = prompt.find("3 requested tool calls were not executed");
  REQUIRE(notice != std::string::npos);
  CHECK(notice < prompt.find("Human guidance:"));
  CHECK(prompt.ends_with("Human guidance:\nPlease inspect the north wall."));
  CHECK_FALSE(
      pigpen::core::build_turn_prompt(prompts, {.turn = 3, .turn_budget = 20})
          .contains("requested tool calls were not executed"));
}

namespace {

// The prompt text exactly as the builders produced it before the templates
// existed. Do not edit these to match a template change: they pin the
// default templates to the historical bytes.
constexpr std::string_view legacy_embodiment =
    "You are an autonomous blob embodied in a walled 10 by 10 pen. Your goal "
    "is to explore and maximize your score by finding and eating valuable "
    "items. Act on your own immediately and keep exploring; do not wait for "
    "the human to tell you where to move.";
constexpr std::string_view legacy_coordinates =
    "Coordinates run from 0 through 9. The south-west corner is (0,0); x grows "
    "east and y grows north. You begin at (5,5). The human can see the whole "
    "pen, but you cannot. Never claim to see cells that a tool has not "
    "revealed.";
constexpr std::string_view legacy_world_tools =
    "Use only these world tools: look(direction) scans north, south, east, or "
    "west to the wall; move(direction) moves exactly one cell; eat() consumes "
    "the item at your current cell. A wall-blocked move and eating an empty "
    "cell are recoverable outcomes, so adjust and continue. Use look and move "
    "calls proactively rather than merely describing what you might do. "
    "Critical mechanic: move never collects or consumes an item and never "
    "changes your score. Only eat can consume one. When move reports an "
    "item_here that you intend to collect, call eat while still on that "
    "cell.";
constexpr std::string_view legacy_known_values =
    "Item values are known: berry = +1, apple = +3, truffle = +10, and "
    "toadstool = -5. Avoid eating negative-value food. Walking across a "
    "toadstool cell is safe because movement does not eat it; avoid eating "
    "the toadstool, not traversing its cell.";
constexpr std::string_view legacy_hidden_values =
    "Item values are hidden. Different foods can have different values; "
    "explore and use only the feedback actually returned by tools to decide "
    "what is worthwhile.";
constexpr std::string_view legacy_opaque_look =
    "In this episode look reports an occupied cell as 'something' without "
    "revealing its item type.";
constexpr std::string_view legacy_transparent_look =
    "In this episode look identifies the item type in an occupied cell.";
constexpr std::string_view legacy_reward_feedback =
    "A successful eat reports the item's numeric reward and your cumulative "
    "score.";
constexpr std::string_view legacy_withheld_feedback =
    "A successful eat reports what was eaten but withholds numeric reward and "
    "cumulative score.";
// Rendered with turn_budget = 11 and max_tool_rounds = 6.
constexpr std::string_view legacy_limits =
    "You have at most 11 conversation turns, with at most 6 tool rounds per "
    "turn. Pig Pen allows at most 4 world-tool requests per conversation "
    "turn, including invalid requests. Excess calls are refused without "
    "acting. Each conversation turn should contain one or more useful tool "
    "calls, followed by a short final action summary with no more tool calls. "
    "Prioritize calling the registered world tools over extended thinking or "
    "describing what you might do. Do not try to finish the whole episode or "
    "consume every allowed tool round at once; another Continue message will "
    "arrive. Do not provide hidden chain-of-thought. Stop when all "
    "positive-value items are gone or the episode ends.";

// Rendered for turn 7 of 20.
constexpr std::string_view legacy_turn_instructions =
    "Automatic turn instructions:\n"
    "Continue exploring autonomously. Use up to 4 world-tool calls now, then "
    "finish this turn with a brief action summary and no further tool call. "
    "Remember: move never eats an item; call eat explicitly to consume an "
    "item_here. Turn 7 of 20.";
constexpr std::string_view legacy_zero_tool_correction =
    "\nCorrection: the previous turn executed zero world tools. Model "
    "narration is not an action. Begin this turn with a valid look, move, or "
    "eat tool call before summarizing.";
// Rendered with 3 unexecuted calls.
constexpr std::string_view legacy_round_limit_notice =
    "\nThe previous turn reached its tool-round limit. 3 requested tool calls "
    "were not executed. Choose your next action from the tool results "
    "actually received.";
constexpr std::string_view legacy_guidance =
    "\n\nHuman guidance:\nPlease inspect the north wall.";

[[nodiscard]] std::string legacy_system_prompt(const bool known_item_values,
                                               const bool opaque_look,
                                               const bool reward_feedback) {
  std::string prompt;
  for (const auto section : {
           legacy_embodiment,
           legacy_coordinates,
           legacy_world_tools,
           known_item_values ? legacy_known_values : legacy_hidden_values,
           opaque_look ? legacy_opaque_look : legacy_transparent_look,
           reward_feedback ? legacy_reward_feedback : legacy_withheld_feedback,
           legacy_limits,
       }) {
    prompt += section;
    prompt += '\n';
  }
  return prompt;
}

} // namespace

TEST_CASE("Default prompts match the legacy text byte for byte") {
  for (const auto known_item_values : {false, true}) {
    for (const auto opaque_look : {false, true}) {
      for (const auto reward_feedback : {false, true}) {
        CAPTURE(known_item_values, opaque_look, reward_feedback);
        pigpen::core::Config config;
        config.turn_budget = 11;
        config.max_tool_rounds = 6;
        config.known_item_values = known_item_values;
        config.opaque_look = opaque_look;
        config.reward_feedback = reward_feedback;
        CHECK(pigpen::core::build_system_prompt(config) ==
              legacy_system_prompt(known_item_values, opaque_look,
                                   reward_feedback));
      }
    }
  }

  for (const auto recover : {false, true}) {
    for (const auto unexecuted : {std::size_t{0}, std::size_t{3}}) {
      for (const auto guided : {false, true}) {
        CAPTURE(recover, unexecuted, guided);
        std::string expected{legacy_turn_instructions};
        if (recover) {
          expected += legacy_zero_tool_correction;
        }
        if (unexecuted != 0U) {
          expected += legacy_round_limit_notice;
        }
        if (guided) {
          expected += legacy_guidance;
        }
        CHECK(pigpen::core::build_turn_prompt(
                  {}, {.turn = 7,
                       .turn_budget = 20,
                       .max_tool_rounds = 6,
                       .human_input =
                           guided ? "Please inspect the north wall." : "",
                       .recover_zero_tool_turn = recover,
                       .unexecuted_tool_calls = unexecuted}) == expected);
      }
    }
  }
}

TEST_CASE("Default prompt templates are valid") {
  CHECK(pigpen::core::validate_prompts({}));
}

TEST_CASE("Prompt validation names the field and the placeholder") {
  pigpen::core::PromptTemplates prompts;
  prompts.turn_instructions = "Turn {turns}.";
  const auto unknown = pigpen::core::validate_prompts(prompts);
  REQUIRE_FALSE(unknown);
  CHECK(unknown.error() ==
        "prompts.turn_instructions: unknown placeholder {turns}; allowed: "
        "turn, turns_remaining, spawn_x, spawn_y, turn_budget, "
        "max_tool_rounds, max_tool_calls");

  prompts = {};
  prompts.limits = "You have {turn_budget turns.";
  const auto unmatched = pigpen::core::validate_prompts(prompts);
  REQUIRE_FALSE(unmatched);
  CHECK(unmatched.error() == "prompts.limits: unmatched '{' at offset 9");
}

TEST_CASE("Each template accepts only its own placeholders") {
  const auto valid = [](auto field, std::string text) {
    pigpen::core::PromptTemplates prompts;
    prompts.*field = std::move(text);
    return pigpen::core::validate_prompts(prompts).has_value();
  };
  using pigpen::core::PromptTemplates;

  CHECK(valid(&PromptTemplates::turn_instructions, "{turn}"));
  CHECK(valid(&PromptTemplates::zero_tool_correction, "{turns_remaining}"));
  CHECK_FALSE(valid(&PromptTemplates::limits, "{turn}"));
  CHECK_FALSE(valid(&PromptTemplates::system, "{turn}"));

  CHECK(valid(&PromptTemplates::round_limit_notice, "{unexecuted_tool_calls}"));
  CHECK_FALSE(
      valid(&PromptTemplates::turn_instructions, "{unexecuted_tool_calls}"));

  CHECK(valid(&PromptTemplates::system, "{item_values}"));
  CHECK_FALSE(valid(&PromptTemplates::embodiment, "{item_values}"));

  CHECK(valid(&PromptTemplates::limits, "{spawn_x} {max_tool_calls}"));
  CHECK(valid(&PromptTemplates::round_limit_notice, "{max_tool_rounds}"));
  CHECK_FALSE(valid(&PromptTemplates::description, "{turn_budget}"));
  CHECK_FALSE(valid(&PromptTemplates::guidance_header, "{turn_budget}"));
  CHECK(valid(&PromptTemplates::description, "{{literal}}"));
  CHECK_FALSE(valid(&PromptTemplates::guidance_header, "}"));
}

TEST_CASE("Human guidance is sent exactly as written") {
  pigpen::core::PromptTemplates prompts;
  prompts.guidance_header = "\n{{guidance}}\n";
  const auto prompt = pigpen::core::build_turn_prompt(
      prompts,
      {.turn = 2, .turn_budget = 5, .human_input = "Try {turn} and {{x}}."});
  CHECK(prompt.ends_with("\n{guidance}\nTry {turn} and {{x}}."));
}

TEST_CASE("Turn templates receive the turn and the common values") {
  pigpen::core::PromptTemplates prompts;
  prompts.turn_instructions =
      "{turn}/{turn_budget} left={turns_remaining} rounds={max_tool_rounds} "
      "calls={max_tool_calls} at={spawn_x},{spawn_y}";
  prompts.round_limit_notice = " dropped={unexecuted_tool_calls}";
  REQUIRE(pigpen::core::validate_prompts(prompts));
  CHECK(
      pigpen::core::build_turn_prompt(prompts, {.turn = 3,
                                                .turn_budget = 10,
                                                .max_tool_rounds = 6,
                                                .unexecuted_tool_calls = 2}) ==
      "3/10 left=7 rounds=6 calls=4 at=5,5 dropped=2");
}

TEST_CASE("Rendered sections are not expanded again by the system template") {
  pigpen::core::Config config;
  config.prompts.embodiment = "Literal {{limits}} and {turn_budget} turns.";
  config.prompts.system = "{embodiment}|{limits}";
  config.prompts.limits = "L";
  config.turn_budget = 9;
  REQUIRE(pigpen::core::validate_prompts(config.prompts));
  CHECK(pigpen::core::build_system_prompt(config) ==
        "Literal {limits} and 9 turns.|L");
}

TEST_CASE("A custom system template can reorder and drop sections") {
  pigpen::core::Config config;
  config.known_item_values = false;
  config.opaque_look = true;
  config.prompts.system = "{look}\n\n{item_values}\n";
  REQUIRE(pigpen::core::validate_prompts(config.prompts));
  CHECK(pigpen::core::build_system_prompt(config) ==
        config.prompts.opaque_look + "\n\n" + config.prompts.hidden_values +
            "\n");
}
