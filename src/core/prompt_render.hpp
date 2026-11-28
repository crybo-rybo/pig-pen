/// @file prompt_render.hpp
/// @brief The `{name}` template syntax. One scanner serves both the check and
/// the render, so they cannot disagree about what a template means.
#pragma once

#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace pigpen::core {

/// @brief A value that a template inserts with `{name}`.
struct PromptVariable {
  std::string_view name{};
  std::string value{};
};

/// @brief Checks the syntax of a template and that it uses only the names in
/// `variables`.
/// @return An error such as `unmatched '{' at offset 41` or
/// `unknown placeholder {turns}; allowed: turn, turns_remaining`.
[[nodiscard]] std::expected<void, std::string>
check_template(std::string_view text,
               std::span<const PromptVariable> variables);

/// @brief Replaces each `{name}` with its value, and `{{` and `}}` with one
/// brace. Values are inserted as they are and are never scanned again.
/// @pre check_template() accepts `text` with the same variable names; on a
/// template it rejects, the result is unspecified.
[[nodiscard]] std::string
render_template(std::string_view text,
                std::span<const PromptVariable> variables);

} // namespace pigpen::core
