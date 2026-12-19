/// @file cli_options.cpp
/// @brief Implements shared CLI option parsing and usage output.
#include "core/cli_options.hpp"

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <ostream>
#include <type_traits>
#include <utility>
#include <vector>

namespace pigpen::core {

std::expected<CliOptions, std::string>
parse_cli_options(const std::span<const std::string_view> arguments,
                  const CliMode mode) {
  using Result = std::expected<void, std::string>;
  CliOptions options;
  auto &config = options.config;

  for (std::size_t index = 0; index < arguments.size(); ++index) {
    const std::string_view argument = arguments[index];
    if (!argument.starts_with("--")) {
      return std::unexpected("unexpected positional argument: " +
                             std::string{argument});
    }
    const auto equals = argument.find('=');
    const std::string name{argument.substr(0, equals)};
    const auto inline_value = equals == std::string_view::npos
                                  ? std::optional<std::string_view>{}
                                  : argument.substr(equals + 1);

    const auto value = [&]() -> std::expected<std::string_view, std::string> {
      if (inline_value && !inline_value->empty()) {
        return *inline_value;
      }
      if (!inline_value && index + 1 < arguments.size() &&
          !arguments[index + 1].starts_with("--")) {
        return arguments[++index];
      }
      return std::unexpected(name + " requires a value");
    };
    const auto flag = [&](bool &target, const bool setting) -> Result {
      if (inline_value) {
        return std::unexpected(name + " does not take a value");
      }
      target = setting;
      return {};
    };
    const auto text = [&](auto &target) -> Result {
      return value().transform(
          [&](const std::string_view parsed) { target = std::string{parsed}; });
    };
    // from_chars rejects signs for unsigned targets, so "-1" cannot wrap.
    const auto integer = [&](auto &target, const std::uint64_t minimum,
                             const std::uint64_t maximum) -> Result {
      const auto parsed = value();
      if (!parsed) {
        return std::unexpected(parsed.error());
      }
      std::uint64_t number{};
      const auto *const end = parsed->data() + parsed->size();
      if (const auto [last, error] =
              std::from_chars(parsed->data(), end, number);
          error != std::errc{} || last != end || number < minimum ||
          number > maximum) {
        return std::unexpected(name + " must be in the range " +
                               std::to_string(minimum) + ".." +
                               std::to_string(maximum));
      }
      target = static_cast<std::remove_cvref_t<decltype(target)>>(number);
      return {};
    };
    const auto bounded_number =
        [&](auto &target, const double minimum, const double maximum,
            const std::string_view range_label) -> Result {
      const auto parsed = value();
      if (!parsed) {
        return std::unexpected(parsed.error());
      }
      double number{};
      const auto *const end = parsed->data() + parsed->size();
      if (const auto [last, error] =
              std::from_chars(parsed->data(), end, number);
          error != std::errc{} || last != end || !std::isfinite(number) ||
          number < minimum || number > maximum) {
        return std::unexpected(name + " must be a finite number in the range " +
                               std::string{range_label});
      }
      target = number;
      return {};
    };
    const auto reasoning_mode = [&]() -> Result {
      const auto parsed = value();
      if (!parsed) {
        return std::unexpected(parsed.error());
      }
      if (*parsed == "disabled") {
        config.reasoning_mode = ReasoningMode::disabled;
        return {};
      }
      if (*parsed == "provider_default") {
        config.reasoning_mode = ReasoningMode::provider_default;
        return {};
      }
      return std::unexpected(
          "--reasoning-mode must be disabled or provider_default");
    };

    constexpr auto u32_max = std::numeric_limits<std::uint32_t>::max();
    Result result;
    if (name == "--help") {
      result = flag(options.help, true);
    } else if (name == "--hidden-values") {
      result = flag(config.known_item_values, false);
    } else if (name == "--no-reward-feedback") {
      result = flag(config.reward_feedback, false);
    } else if (name == "--opaque-look") {
      result = flag(config.opaque_look, true);
    } else if (name == "--base-url") {
      result = text(config.base_url);
    } else if (name == "--model") {
      result = text(config.model);
    } else if (name == "--log-dir") {
      result = text(options.log_directory);
    } else if (name == "--prompts") {
      result = text(options.prompt_file);
    } else if (name == "--prompt-variant") {
      result = text(options.prompt_variant);
    } else if (name == "--input") {
      result = text(options.user_input);
    } else if (name == "--seed") {
      result =
          integer(config.seed, 0, std::numeric_limits<std::uint64_t>::max());
    } else if (name == "--sampling-seed") {
      std::uint32_t parsed_seed{};
      result = integer(parsed_seed, 0, u32_max);
      if (result) {
        config.sampling_seed = parsed_seed;
      }
    } else if (name == "--turns") {
      result = integer(config.turn_budget, 1, turn_budget_limit);
    } else if (name == "--max-tool-rounds") {
      result = integer(config.max_tool_rounds, 1, tool_rounds_limit);
    } else if (name == "--max-output-tokens") {
      result = integer(config.max_output_tokens, 1, max_output_tokens_limit);
    } else if (name == "--temperature") {
      result = bounded_number(config.temperature, 0.0, 2.0, "0.0..2.0");
    } else if (name == "--top-p") {
      double parsed_top_p{};
      result = bounded_number(parsed_top_p, 0.0, 1.0, "0.0..1.0");
      if (result) {
        config.top_p = parsed_top_p;
      }
    } else if (name == "--reasoning-mode") {
      result = reasoning_mode();
    } else if (mode == CliMode::headless && name == "--timeout-seconds") {
      std::uint32_t seconds{};
      result = integer(seconds, 1, 86'400);
      if (result) {
        options.timeout = std::chrono::seconds{seconds};
      }
    } else {
      result = std::unexpected("unknown option: " + name);
    }
    if (!result) {
      return std::unexpected(std::move(result.error()));
    }
  }

  if (options.help) {
    return options;
  }
  if (config.base_url.empty()) {
    return std::unexpected("--base-url cannot be empty");
  }
  if (mode == CliMode::headless && config.model.empty()) {
    return std::unexpected("--model is required");
  }
  if (options.log_directory.empty()) {
    return std::unexpected("--log-dir cannot be empty");
  }
  if (options.prompt_variant.empty()) {
    return std::unexpected("--prompt-variant cannot be empty");
  }
  return options;
}

std::expected<CliOptions, std::string>
parse_cli_options(const int argc, const char *const *const argv,
                  const CliMode mode) {
  std::vector<std::string_view> arguments;
  if (argc > 1 && argv != nullptr) {
    arguments.reserve(static_cast<std::size_t>(argc - 1));
    for (int index = 1; index < argc; ++index) {
      arguments.emplace_back(argv[index]);
    }
  }
  return parse_cli_options(arguments, mode);
}

void print_cli_usage(std::ostream &output, const std::string_view program,
                     const CliMode mode) {
  if (mode == CliMode::headless) {
    output << "Usage: " << program << R"( --model NAME [options]

Run a bounded pig-pen episode against an OpenAI-compatible model server.

Options:
  --base-url URL            Model endpoint (default: http://127.0.0.1:11434/v1)
  --model NAME              Exact model identifier sent to the server (required)
  --seed INTEGER            Deterministic world seed (default: 0)
  --turns INTEGER           Episode turn budget, 1..10000 (default: 20)
  --max-tool-rounds INTEGER Tool rounds per turn, 1..64 (default: 5)
  --max-output-tokens INT   Max output tokens per request, 1..131072 (default: 2048)
  --temperature NUMBER      Sampling temperature, 0.0..2.0 (default: 0.0)
  --top-p NUMBER            Nucleus sampling top_p, 0.0..1.0 (default: unset)
  --sampling-seed INTEGER   Provider sampling seed, 0..4294967295 (default: unset)
  --reasoning-mode MODE     Reasoning mode: disabled or provider_default (default: disabled)
  --log-dir PATH            JSONL output directory (default: logs)
  --timeout-seconds INTEGER Overall episode timeout, 1..86400 (default: 300)
  --hidden-values           Omit item values from the system prompt
  --no-reward-feedback      Hide numeric reward and score from eat results
  --opaque-look             Report occupied cells as 'something'
  --prompts FILE            JSON prompt templates (default: the built-in text)
  --prompt-variant NAME     Label recorded in the metrics header
  --input TEXT              Human guidance queued for the first turn
  --help                    Show this help and exit

Values may also use --option=value. PIGPEN_API_KEY supplies an optional API key.

Exit codes: 0 success, 1 runtime error, 2 invalid options, 3 timeout,
            4 metrics error, 5 no decoded world-tool calls, 130 SIGINT,
            143 SIGTERM. Signals request graceful cancellation and log finalization.
)";
    return;
  }

  output << "Usage: " << program << R"( [options]

Launch the interactive pig-pen terminal UI. If --model is given, the episode
starts playing immediately; otherwise the UI opens idle so you can configure
a model and press r to start.

Options:
  --base-url URL            Model endpoint (default: http://127.0.0.1:11434/v1)
  --model NAME              Exact model identifier sent to the server (optional)
  --seed INTEGER            Deterministic world seed (default: 0)
  --turns INTEGER           Episode turn budget, 1..10000 (default: 20)
  --max-tool-rounds INTEGER Tool rounds per turn, 1..64 (default: 5)
  --max-output-tokens INT   Max output tokens per request, 1..131072 (default: 2048)
  --temperature NUMBER      Sampling temperature, 0.0..2.0 (default: 0.0)
  --top-p NUMBER            Nucleus sampling top_p, 0.0..1.0 (default: unset)
  --sampling-seed INTEGER   Provider sampling seed, 0..4294967295 (default: unset)
  --reasoning-mode MODE     Reasoning mode: disabled or provider_default (default: disabled)
  --log-dir PATH            JSONL output directory (default: logs)
  --hidden-values           Omit item values from the system prompt
  --no-reward-feedback      Hide numeric reward and score from eat results
  --opaque-look             Report occupied cells as 'something'
  --prompts FILE            JSON prompt templates (default: the built-in text)
  --prompt-variant NAME     Label recorded in the metrics header
  --input TEXT              Human guidance queued for the first turn
  --help                    Show this help and exit

Values may also use --option=value. PIGPEN_API_KEY supplies an optional API key.
)";
}

} // namespace pigpen::core
