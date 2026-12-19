/// @file cli_options.hpp
/// @brief Shared command-line option parsing for pig-pen and pig-pen-headless.
#pragma once

#include "core/config.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace pigpen::core {

/// @brief Selects front-end-specific CLI rules and usage text.
enum class CliMode : std::uint8_t {
  headless,
  tui,
};

/// @brief Parsed command-line options shared by both front ends.
struct CliOptions {
  Config config{};
  std::filesystem::path log_directory{"logs"};
  std::chrono::seconds timeout{300};
  std::string prompt_variant{"default"};
  std::optional<std::filesystem::path> prompt_file{};
  std::optional<std::string> user_input{};
  bool help{false};
};

/// @brief Parses `--option value` and `--option=value` arguments (excluding
/// argv[0]).
/// @note `--help` skips required-value checks so it works on its own.
[[nodiscard]] std::expected<CliOptions, std::string>
parse_cli_options(std::span<const std::string_view> arguments, CliMode mode);

/// @brief Convenience overload parsing main()'s argc/argv (skips argv[0]).
[[nodiscard]] std::expected<CliOptions, std::string>
parse_cli_options(int argc, const char *const *argv, CliMode mode);

/// @brief Prints CLI usage text for @p mode to @p output.
void print_cli_usage(std::ostream &output, std::string_view program,
                     CliMode mode);

} // namespace pigpen::core
