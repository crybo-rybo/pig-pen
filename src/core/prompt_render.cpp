/// @file prompt_render.cpp
/// @brief The template scanner, checker, and renderer.
#include "core/prompt_render.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace pigpen::core {
namespace {

/// @brief One piece of a template: literal text, or a placeholder name.
struct Token {
  std::string_view text{};
  bool placeholder{false};
};

/// @brief Splits a template into literal text and placeholder names.
/// @return The first syntax error, with its byte offset.
[[nodiscard]] std::expected<std::vector<Token>, std::string>
scan(const std::string_view text) {
  std::vector<Token> tokens;
  std::size_t position = 0;
  while (position < text.size()) {
    const auto brace = text.find_first_of("{}", position);
    if (brace == std::string_view::npos) {
      tokens.push_back({.text = text.substr(position)});
      break;
    }
    if (brace > position) {
      tokens.push_back({.text = text.substr(position, brace - position)});
    }
    if (brace + 1 < text.size() && text[brace + 1] == text[brace]) {
      tokens.push_back({.text = text.substr(brace, 1)});
      position = brace + 2;
      continue;
    }
    if (text[brace] == '}') {
      return std::unexpected("unmatched '}' at offset " +
                             std::to_string(brace));
    }
    const auto close = text.find_first_of("{}", brace + 1);
    if (close == std::string_view::npos || text[close] == '{') {
      return std::unexpected("unmatched '{' at offset " +
                             std::to_string(brace));
    }
    tokens.push_back({.text = text.substr(brace + 1, close - brace - 1),
                      .placeholder = true});
    position = close + 1;
  }
  return tokens;
}

[[nodiscard]] const PromptVariable *
find_variable(const std::span<const PromptVariable> variables,
              const std::string_view name) {
  const auto found = std::ranges::find(variables, name, &PromptVariable::name);
  return found == variables.end() ? nullptr : &*found;
}

} // namespace

std::expected<void, std::string>
check_template(const std::string_view text,
               const std::span<const PromptVariable> variables) {
  const auto tokens = scan(text);
  if (!tokens) {
    return std::unexpected(tokens.error());
  }
  for (const auto &token : *tokens) {
    if (!token.placeholder || find_variable(variables, token.text) != nullptr) {
      continue;
    }
    std::string allowed;
    for (const auto &variable : variables) {
      allowed += allowed.empty() ? "" : ", ";
      allowed += variable.name;
    }
    return std::unexpected(
        "unknown placeholder {" + std::string{token.text} +
        "}; allowed: " + (allowed.empty() ? "none" : allowed));
  }
  return {};
}

std::string render_template(const std::string_view text,
                            const std::span<const PromptVariable> variables) {
  const auto tokens = scan(text);
  if (!tokens) {
    return std::string{text};
  }
  std::string rendered;
  for (const auto &token : *tokens) {
    if (!token.placeholder) {
      rendered += token.text;
    } else if (const auto *variable = find_variable(variables, token.text)) {
      rendered += variable->value;
    } else {
      rendered += '{';
      rendered += token.text;
      rendered += '}';
    }
  }
  return rendered;
}

} // namespace pigpen::core
