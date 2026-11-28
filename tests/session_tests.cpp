/// @file session_tests.cpp
/// @brief Covers config rejection and that a session atomically owns a seeded
/// world, a registered tool harness, and an already-open truthful log.
///
/// Session is the reset unit: creation either yields the whole composed
/// object or fails without side effects (no directory, no log file).

#include "agent/session.hpp"

#include "core/prompt.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

namespace {

/// @brief Yields a unique temp-directory path per invocation so concurrent
/// test runs never share a log directory.
[[nodiscard]] std::filesystem::path session_test_directory() {
  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         ("pigpen-session-tests-" + std::to_string(stamp));
}

} // namespace

TEST_CASE("session rejects unsafe or incomplete runtime configuration") {
  const auto directory = session_test_directory();
  pigpen::core::Config config;
  config.model = "registry.example/pig-model:Q4_K_M";

  config.base_url = "localhost:11434/v1";
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.base_url.clear();
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.base_url = "http://127.0.0.1:11434/v1";

  config.model.clear();
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.model = "registry.example/pig-model:Q4_K_M";

  config.turn_budget = 0;
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.turn_budget = 10'001;
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.turn_budget = 20;

  config.max_tool_rounds = 0;
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.max_tool_rounds = 65;
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));

  config.max_tool_rounds = 5;
  config.max_output_tokens = 0;
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.max_output_tokens = pigpen::core::max_output_tokens_limit + 1U;
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));

  config.max_output_tokens = 2'048;
  config.temperature = -0.1;
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.temperature = 2.1;
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.temperature = std::numeric_limits<double>::infinity();
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.temperature = std::numeric_limits<double>::quiet_NaN();
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.temperature = 0.0;

  config.top_p = -0.1;
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.top_p = 1.1;
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.top_p = std::numeric_limits<double>::infinity();
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.top_p = std::numeric_limits<double>::quiet_NaN();
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  config.top_p.reset();

  config.reasoning_mode = static_cast<pigpen::core::ReasoningMode>(99);
  CHECK_FALSE(pigpen::agent::Session::create(config, directory));
  CHECK_FALSE(std::filesystem::exists(directory));
}

TEST_CASE("session rejects invalid prompt templates before opening a log") {
  const auto directory = session_test_directory();
  pigpen::core::Config config;
  config.model = "registry.example/pig-model:Q4_K_M";
  config.prompts.limits = "At most {turn} turns.";

  const auto session = pigpen::agent::Session::create(config, directory);
  REQUIRE_FALSE(session);
  CHECK(session.error().starts_with(
      "prompts.limits: unknown placeholder {turn}; allowed: "));
  CHECK_FALSE(std::filesystem::exists(directory));
}

TEST_CASE("session atomically owns a seeded world registered harness and "
          "truthful log") {
  const auto directory = session_test_directory();
  pigpen::core::Config config;
  config.model = "registry.example/pig-model:Q4_K_M";
  config.seed = 2026;
  config.temperature = 0.2;
  std::filesystem::path log_path;
  {
    auto created = pigpen::agent::Session::create(
        config, directory, {.prompt_variant = "test-preset"});
    REQUIRE(created.has_value());
    const auto &session = *created;
    CHECK(session->config() == config);
    CHECK(session->system_prompt() ==
          pigpen::core::build_system_prompt(config));
    CHECK(session->world().seed() == 2026);
    CHECK(session->runner().snapshot().state == pigpen::core::RunState::idle);
    CHECK(session->tool_activities().empty());
    CHECK(session->metrics_error().empty());
    log_path = session->metrics_path();
    CHECK(std::filesystem::exists(log_path));
  }

  std::ifstream stream{log_path};
  std::string header_line;
  std::string footer_line;
  REQUIRE(std::getline(stream, header_line));
  REQUIRE(std::getline(stream, footer_line));
  const auto header = nlohmann::json::parse(header_line);
  const auto footer = nlohmann::json::parse(footer_line);
  CHECK(header.at("prompt_variant") == "test-preset");
  CHECK(header.at("prompt_file").is_null());
  CHECK(header.at("system_prompt") ==
        pigpen::core::build_system_prompt(config));
  CHECK(header.at("model") == config.model);
  CHECK(header.at("seed") == 2026);
  CHECK(header.at("temperature") == 0.2);
  CHECK(header.at("top_p").is_null());
  CHECK(header.at("reasoning_mode") == "disabled");
  CHECK(header.at("max_output_tokens") == config.max_output_tokens);
  CHECK(header.at("scenario").at("max_world_tool_calls_per_turn") == 4);
  CHECK(footer.at("type") == "footer");
  CHECK(footer.at("finish_reason") == "abandoned");
  CHECK(footer.at("complete") == false);

  std::error_code ignored;
  std::filesystem::remove_all(directory, ignored);
}
