/// @file cli_options_tests.cpp
/// @brief Covers shared CLI option parsing for headless and TUI modes.

#include "core/cli_options.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <sstream>
#include <string>
#include <string_view>

using pigpen::core::CliMode;
using pigpen::core::parse_cli_options;
using pigpen::core::print_cli_usage;

TEST_CASE("headless mode requires --model while TUI mode allows omitting it") {
  const std::array<std::string_view, 0> empty{};

  const auto headless = parse_cli_options(empty, CliMode::headless);
  REQUIRE_FALSE(headless);
  CHECK(headless.error() == "--model is required");

  const auto tui = parse_cli_options(empty, CliMode::tui);
  REQUIRE(tui.has_value());
  CHECK(tui->config.model.empty());
  CHECK(tui->config.base_url == "http://127.0.0.1:11434/v1");
  CHECK(tui->log_directory == "logs");
  CHECK(tui->prompt_variant == "default");
}

TEST_CASE("parses both space-separated and inline-equals option values") {
  const std::array<std::string_view, 25> args{
      "--base-url",
      "http://localhost:8080/v1",
      "--model=llama3.1:8b",
      "--seed",
      "42",
      "--turns=12",
      "--max-tool-rounds",
      "8",
      "--max-output-tokens=4096",
      "--temperature",
      "0.75",
      "--top-p=0.9",
      "--sampling-seed",
      "12345",
      "--reasoning-mode=provider_default",
      "--log-dir",
      "/tmp/pig-logs",
      "--timeout-seconds=90",
      "--prompts",
      "prompts/terse.json",
      "--prompt-variant=terse",
      "--input=head north",
      "--hidden-values",
      "--no-reward-feedback",
      "--opaque-look",
  };

  const auto parsed = parse_cli_options(args, CliMode::headless);
  REQUIRE(parsed.has_value());
  CHECK(parsed->config.base_url == "http://localhost:8080/v1");
  CHECK(parsed->config.model == "llama3.1:8b");
  CHECK(parsed->config.seed == 42U);
  CHECK(parsed->config.turn_budget == 12U);
  CHECK(parsed->config.max_tool_rounds == 8U);
  CHECK(parsed->config.max_output_tokens == 4'096U);
  CHECK(parsed->config.temperature == 0.75);
  REQUIRE(parsed->config.top_p.has_value());
  CHECK(*parsed->config.top_p == 0.9);
  REQUIRE(parsed->config.sampling_seed.has_value());
  CHECK(*parsed->config.sampling_seed == 12'345U);
  CHECK(parsed->config.reasoning_mode ==
        pigpen::core::ReasoningMode::provider_default);
  CHECK(parsed->log_directory == "/tmp/pig-logs");
  CHECK(parsed->timeout == std::chrono::seconds{90});
  REQUIRE(parsed->prompt_file.has_value());
  CHECK(*parsed->prompt_file == "prompts/terse.json");
  CHECK(parsed->prompt_variant == "terse");
  REQUIRE(parsed->user_input.has_value());
  CHECK(*parsed->user_input == "head north");
  CHECK_FALSE(parsed->config.known_item_values);
  CHECK_FALSE(parsed->config.reward_feedback);
  CHECK(parsed->config.opaque_look);
}

TEST_CASE("TUI mode accepts shared flags and rejects headless-only timeout") {
  const std::array<std::string_view, 7> valid_tui{
      "--model", "demo",          "--seed=7",         "--turns",
      "5",       "--opaque-look", "--input=go south",
  };
  const auto parsed = parse_cli_options(valid_tui, CliMode::tui);
  REQUIRE(parsed.has_value());
  CHECK(parsed->config.model == "demo");
  CHECK(parsed->config.seed == 7U);
  CHECK(parsed->config.turn_budget == 5U);
  CHECK(parsed->config.opaque_look);
  REQUIRE(parsed->user_input.has_value());
  CHECK(*parsed->user_input == "go south");

  const std::array<std::string_view, 2> with_timeout{"--timeout-seconds", "30"};
  const auto rejected = parse_cli_options(with_timeout, CliMode::tui);
  REQUIRE_FALSE(rejected);
  CHECK(rejected.error() == "unknown option: --timeout-seconds");
}

TEST_CASE("validates bounds, flags, missing values, and unknown arguments") {
  const auto check_error =
      [](const std::initializer_list<std::string_view> arg_list,
         const std::string_view expected_substring,
         const CliMode mode = CliMode::headless) {
        const std::vector<std::string_view> args{arg_list};
        const auto parsed = parse_cli_options(args, mode);
        REQUIRE_FALSE(parsed);
        CHECK(parsed.error().find(expected_substring) != std::string::npos);
      };

  check_error({"positional"}, "unexpected positional argument");
  check_error({"--model", "m", "--bogus"}, "unknown option: --bogus");
  check_error({"--model"}, "--model requires a value");
  check_error({"--model="}, "--model requires a value");
  check_error({"--model", "--seed", "1"}, "--model requires a value");
  check_error({"--model", "m", "--opaque-look=true"},
              "--opaque-look does not take a value");
  check_error({"--model", "m", "--turns", "0"},
              "--turns must be in the range 1..10000");
  check_error({"--model", "m", "--turns", "10001"},
              "--turns must be in the range 1..10000");
  check_error({"--model", "m", "--max-tool-rounds", "65"},
              "--max-tool-rounds must be in the range 1..64");
  check_error({"--model", "m", "--max-output-tokens", "0"},
              "--max-output-tokens must be in the range");
  check_error({"--model", "m", "--temperature", "nan"},
              "--temperature must be a finite number");
  check_error({"--model", "m", "--temperature", "2.5"},
              "--temperature must be a finite number");
  check_error({"--model", "m", "--top-p", "1.5"},
              "--top-p must be a finite number");
  check_error({"--model", "m", "--sampling-seed", "4294967296"},
              "--sampling-seed must be in the range");
  check_error({"--model", "m", "--seed", "-1"}, "--seed must be in the range");
  check_error({"--model", "m", "--reasoning-mode", "auto"},
              "--reasoning-mode must be disabled or provider_default");
  check_error({"--model", "m", "--timeout-seconds", "0"},
              "--timeout-seconds must be in the range 1..86400");
}

TEST_CASE("--help succeeds without --model and usage reflects mode") {
  const std::array<std::string_view, 1> help_args{"--help"};
  const auto headless = parse_cli_options(help_args, CliMode::headless);
  REQUIRE(headless.has_value());
  CHECK(headless->help);

  const auto tui = parse_cli_options(help_args, CliMode::tui);
  REQUIRE(tui.has_value());
  CHECK(tui->help);

  std::ostringstream headless_usage;
  print_cli_usage(headless_usage, "pig-pen-headless", CliMode::headless);
  CHECK(headless_usage.str().find("--timeout-seconds") != std::string::npos);
  CHECK(headless_usage.str().find("(required)") != std::string::npos);

  std::ostringstream tui_usage;
  print_cli_usage(tui_usage, "pig-pen", CliMode::tui);
  CHECK(tui_usage.str().find("--timeout-seconds") == std::string::npos);
  CHECK(tui_usage.str().find("(optional)") != std::string::npos);
}
