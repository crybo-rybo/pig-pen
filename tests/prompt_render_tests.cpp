/// @file prompt_render_tests.cpp
/// @brief Covers the `{name}` template syntax: escapes, unknown names, and
/// unmatched braces, checked and rendered by the same scanner.

#include "core/prompt_render.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>

using pigpen::core::check_template;
using pigpen::core::PromptVariable;
using pigpen::core::render_template;

namespace {

const std::array variables{
    PromptVariable{.name = "turn", .value = "7"},
    PromptVariable{.name = "turn_budget", .value = "20"},
};

} // namespace

TEST_CASE("templates insert named values") {
  CHECK(check_template("Turn {turn} of {turn_budget}.", variables));
  CHECK(render_template("Turn {turn} of {turn_budget}.", variables) ==
        "Turn 7 of 20.");
  CHECK(render_template("{turn}{turn}", variables) == "77");
  CHECK(render_template("", variables).empty());
}

TEST_CASE("doubled braces are literal braces") {
  CHECK(check_template("{{turn}} is {turn}; }} and {{", variables));
  CHECK(render_template("{{turn}} is {turn}; }} and {{", variables) ==
        "{turn} is 7; } and {");
}

TEST_CASE("inserted values are never scanned again") {
  const std::array braced{PromptVariable{.name = "a", .value = "{b}"},
                          PromptVariable{.name = "b", .value = "no"}};
  CHECK(render_template("{a}", braced) == "{b}");
}

TEST_CASE("unknown placeholders are rejected with the allowed names") {
  const auto unknown = check_template("Turn {turns}.", variables);
  REQUIRE_FALSE(unknown);
  CHECK(unknown.error() ==
        "unknown placeholder {turns}; allowed: turn, turn_budget");

  const auto positional = check_template("Turn {}.", variables);
  REQUIRE_FALSE(positional);
  CHECK(positional.error() ==
        "unknown placeholder {}; allowed: turn, turn_budget");

  const auto none = check_template("{turn}", {});
  REQUIRE_FALSE(none);
  CHECK(none.error() == "unknown placeholder {turn}; allowed: none");
}

TEST_CASE("unmatched braces are rejected with their offset") {
  const auto open = check_template("Turn {turn", variables);
  REQUIRE_FALSE(open);
  CHECK(open.error() == "unmatched '{' at offset 5");

  const auto nested = check_template("a {b {turn}", variables);
  REQUIRE_FALSE(nested);
  CHECK(nested.error() == "unmatched '{' at offset 2");

  const auto close = check_template("Turn {turn}}", variables);
  REQUIRE_FALSE(close);
  CHECK(close.error() == "unmatched '}' at offset 11");

  const auto lone = check_template("a } b", variables);
  REQUIRE_FALSE(lone);
  CHECK(lone.error() == "unmatched '}' at offset 2");
}

TEST_CASE("a syntax error is reported before an unknown name") {
  const auto checked = check_template("{nope} {", variables);
  REQUIRE_FALSE(checked);
  CHECK(checked.error() == "unmatched '{' at offset 7");
}
