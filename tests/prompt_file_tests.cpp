/// @file prompt_file_tests.cpp
/// @brief Covers the prompt file format: the checked-in files, partial
/// overrides, the encode round trip, and errors that name the file and field.

#include "agent/prompt_file.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

const std::filesystem::path prompts_directory =
    std::filesystem::path{PIGPEN_SOURCE_DIR} / "prompts";

/// @brief Writes @p text to a unique temp file and removes it on scope exit.
class TempPromptFile {
public:
  explicit TempPromptFile(const std::string_view text)
      : path_(
            std::filesystem::temp_directory_path() /
            ("pigpen-prompt-file-tests-" +
             std::to_string(
                 std::chrono::steady_clock::now().time_since_epoch().count()) +
             ".json")) {
    std::ofstream{path_} << text;
  }
  ~TempPromptFile() {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
  }
  TempPromptFile(const TempPromptFile &) = delete;
  TempPromptFile &operator=(const TempPromptFile &) = delete;

  [[nodiscard]] const std::filesystem::path &path() const noexcept {
    return path_;
  }

private:
  std::filesystem::path path_;
};

/// @brief The load error for @p text, which must fail.
[[nodiscard]] std::string load_error(const std::string_view text,
                                     std::string &file) {
  const TempPromptFile prompt_file{text};
  file = prompt_file.path().string();
  const auto loaded = pigpen::agent::load_prompt_file(prompt_file.path());
  REQUIRE_FALSE(loaded);
  return loaded.error();
}

} // namespace

TEST_CASE("prompts/default.json is the built-in prompt text") {
  const auto loaded =
      pigpen::agent::load_prompt_file(prompts_directory / "default.json");
  REQUIRE(loaded);
  CHECK(*loaded == pigpen::core::PromptTemplates{});
}

TEST_CASE("prompts/terse.json overrides only the templates that it sets") {
  const auto loaded =
      pigpen::agent::load_prompt_file(prompts_directory / "terse.json");
  REQUIRE(loaded);
  const pigpen::core::PromptTemplates defaults;
  CHECK_FALSE(loaded->description.empty());
  CHECK(loaded->turn_instructions != defaults.turn_instructions);

  auto expected = *loaded;
  expected.description = defaults.description;
  expected.turn_instructions = defaults.turn_instructions;
  CHECK(expected == defaults);
}

TEST_CASE("encoded prompts decode to the same templates") {
  pigpen::core::PromptTemplates prompts;
  prompts.description = "quotes \" and braces {{ }} survive";
  prompts.limits = "Use {turn_budget} turns.\n";
  const auto encoded = pigpen::agent::encode_prompts(prompts);
  REQUIRE(encoded);
  const auto decoded = pigpen::agent::decode_prompts(*encoded);
  REQUIRE(decoded);
  CHECK(*decoded == prompts);
}

TEST_CASE("prompt file errors name the file and the field") {
  std::string file;

  SECTION("an unknown key") {
    const auto error = load_error(R"({"turn_instruction": "x"})", file);
    CHECK(error.starts_with(file + ": $ "));
    CHECK(error.contains("turn_instruction"));
  }
  SECTION("a value that is not a string") {
    const auto error = load_error(R"({"limits": 4})", file);
    CHECK(error == file + ": $.limits must be a string");
  }
  SECTION("malformed JSON") {
    const auto error = load_error(R"({"limits": )", file);
    CHECK(error.starts_with(file + ": "));
    CHECK(error.contains("not valid JSON"));
  }
  SECTION("a placeholder that the template may not use") {
    const auto error = load_error(R"({"limits": "Turn {turn}."})", file);
    CHECK(error.starts_with(
        file + ": prompts.limits: unknown placeholder {turn}; allowed: "));
  }
  SECTION("every issue gets its own line") {
    const auto error = load_error(R"({"limits": 4, "system": false})", file);
    CHECK(error == file + ": $.system must be a string\n" + file +
                       ": $.limits must be a string");
  }
}

TEST_CASE("a missing prompt file is an error that names it") {
  const auto missing = std::filesystem::temp_directory_path() /
                       "pigpen-prompt-file-tests-missing.json";
  const auto loaded = pigpen::agent::load_prompt_file(missing);
  REQUIRE_FALSE(loaded);
  CHECK(loaded.error() == missing.string() + ": cannot read the prompt file");
}
