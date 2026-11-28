/// @file prompt_templates.hpp
/// @brief Every piece of text that Pig Pen writes to the model.
///
/// A template inserts a value with `{name}`; `{{` and `}}` are literal
/// braces. validate_prompts() (core/prompt.hpp) lists the names each template
/// may use. The defaults are the built-in prompts.
#pragma once

#include <string>

namespace pigpen::core {

struct PromptTemplates {
  /// Free text for the author; never sent to the model.
  std::string description{};
  /// Assembles the rendered sections into the system prompt.
  std::string system{"{embodiment}\n{coordinates}\n{world_tools}\n"
                     "{item_values}\n{look}\n{feedback}\n{limits}\n"};
  std::string embodiment{
      "You are an autonomous blob embodied in a walled 10 by 10 pen. Your "
      "goal is to explore and maximize your score by finding and eating "
      "valuable items. Act on your own immediately and keep exploring; do not "
      "wait for the human to tell you where to move."};
  std::string coordinates{
      "Coordinates run from 0 through 9. The south-west corner is (0,0); x "
      "grows east and y grows north. You begin at ({spawn_x},{spawn_y}). The "
      "human can see the whole pen, but you cannot. Never claim to see cells "
      "that a tool has not revealed."};
  std::string world_tools{
      "Use only these world tools: look(direction) scans north, south, east, "
      "or west to the wall; move(direction) moves exactly one cell; eat() "
      "consumes the item at your current cell. A wall-blocked move and eating "
      "an empty cell are recoverable outcomes, so adjust and continue. Use "
      "look and move calls proactively rather than merely describing what you "
      "might do. Critical mechanic: move never collects or consumes an item "
      "and never changes your score. Only eat can consume one. When move "
      "reports an item_here that you intend to collect, call eat while still "
      "on that cell."};
  // Each Config visibility flag selects one of two sections; with
  // known_item_values off the reward table must never appear.
  std::string known_values{
      "Item values are known: berry = +1, apple = +3, truffle = +10, and "
      "toadstool = -5. Avoid eating negative-value food. Walking across a "
      "toadstool cell is safe because movement does not eat it; avoid eating "
      "the toadstool, not traversing its cell."};
  std::string hidden_values{
      "Item values are hidden. Different foods can have different values; "
      "explore and use only the feedback actually returned by tools to decide "
      "what is worthwhile."};
  std::string opaque_look{
      "In this episode look reports an occupied cell as 'something' without "
      "revealing its item type."};
  std::string transparent_look{
      "In this episode look identifies the item type in an occupied cell."};
  std::string reward_feedback{
      "A successful eat reports the item's numeric reward and your cumulative "
      "score."};
  std::string withheld_feedback{
      "A successful eat reports what was eaten but withholds numeric reward "
      "and cumulative score."};
  std::string limits{
      "You have at most {turn_budget} conversation turns, with at most "
      "{max_tool_rounds} tool rounds per turn. Pig Pen allows at most "
      "{max_tool_calls} world-tool requests per conversation turn, including "
      "invalid requests. Excess calls are refused without acting. Each "
      "conversation turn should contain one or more useful tool calls, "
      "followed by a short final action summary with no more tool calls. "
      "Prioritize calling the registered world tools over extended thinking "
      "or describing what you might do. Do not try to finish the whole "
      "episode or consume every allowed tool round at once; another Continue "
      "message will arrive. Do not provide hidden chain-of-thought. Stop when "
      "all positive-value items are gone or the episode ends."};
  std::string turn_instructions{
      "Automatic turn instructions:\n"
      "Continue exploring autonomously. Use up to {max_tool_calls} world-tool "
      "calls now, then finish this turn with a brief action summary and no "
      "further tool call. Remember: move never eats an item; call eat "
      "explicitly to consume an item_here. Turn {turn} of {turn_budget}."};
  std::string zero_tool_correction{
      "\nCorrection: the previous turn executed zero world tools. Model "
      "narration is not an action. Begin this turn with a valid look, move, "
      "or eat tool call before summarizing."};
  std::string round_limit_notice{
      "\nThe previous turn reached its tool-round limit. "
      "{unexecuted_tool_calls} requested tool calls were not executed. Choose "
      "your next action from the tool results actually received."};
  /// Precedes the human guidance, which is appended exactly as written.
  std::string guidance_header{"\n\nHuman guidance:\n"};

  friend bool operator==(const PromptTemplates &,
                         const PromptTemplates &) = default;
};

} // namespace pigpen::core
