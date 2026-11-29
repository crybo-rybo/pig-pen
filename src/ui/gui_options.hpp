/// @file gui_options.hpp
/// @brief Command-line parsing for the GUI entry point.
#pragma once

#include "core/config.hpp"

#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace pigpen::ui {

/// @brief Result of parsing the GUI command line.
struct GuiOptions {
  /// Config seeded with any `--model` / `--base-url` values; other fields
  /// keep their defaults and are edited in the top bar or Settings panel.
  core::Config config{};
  /// `--prompts` value that prefills the Prompt file field, or empty for the
  /// built-in text. The GUI loads it when it creates a session.
  std::string prompt_file{};
  /// `--help` was requested; the caller prints usage and exits 0.
  bool help{};
};

/// @brief Parses `--model`, `--base-url`, `--prompts`, and `--help` from
/// @p arguments, accepting both `--option value` and `--option=value` forms.
/// @return Parsed options, or a human-readable error for the caller to print.
[[nodiscard]] std::expected<GuiOptions, std::string>
parse_gui_options(std::span<const std::string_view> arguments);

} // namespace pigpen::ui
