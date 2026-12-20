/// @file headless_main.cpp
/// @brief CLI entry point: run one bounded episode and exit.
///
/// Everything here is SIGINT/SIGTERM handling, incremental printing of the
/// transcript and activity feed, and the exit-code policy from
/// docs/running.md. Option parsing lives in core::parse_cli_options and
/// episode behavior lives in agent::Session.
#include "agent/prompt_file.hpp"
#include "agent/session.hpp"
#include "core/cli_options.hpp"
#include "core/episode_runner.hpp"

#include <chrono>
#include <csignal>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;

constexpr int usage_error_exit = 2;
constexpr int runtime_error_exit = 1;
constexpr int timeout_exit = 3;
constexpr int metrics_error_exit = 4;
constexpr int no_tools_exit = 5;
constexpr int signal_exit_base = 128;
constexpr auto cancellation_grace = 15s;

/// Only a volatile sig_atomic_t store is async-signal-safe; the pump loop
/// polls it and starts the cooperative cancellation itself.
volatile std::sig_atomic_t requested_termination_signal = 0;

extern "C" void request_termination(const int signal_number) noexcept {
  requested_termination_signal = signal_number;
}

[[nodiscard]] std::string_view
transcript_role_name(const pigpen::core::TranscriptRole role) noexcept {
  switch (role) {
  case pigpen::core::TranscriptRole::automatic:
    return "automatic";
  case pigpen::core::TranscriptRole::guidance:
    return "guidance";
  case pigpen::core::TranscriptRole::assistant:
    return "assistant";
  case pigpen::core::TranscriptRole::error:
    return "error";
  }
  return "unknown";
}

/// @brief How much of the transcript and activity feed has been printed.
struct OutputCursor {
  /// Bytes printed per transcript entry; only assistant entries grow.
  std::vector<std::size_t> transcript_offsets{};
  std::size_t activities_printed{};
};

/// @brief Prints what is new since the last call: assistant text streams one
/// line per delta, other roles are final when appended and print once, and
/// each decoded tool call gets one line.
void print_updates(const pigpen::agent::Session &session,
                   OutputCursor &cursor) {
  const auto &transcript = session.runner().transcript();
  const auto previous_size = cursor.transcript_offsets.size();
  cursor.transcript_offsets.resize(transcript.size());

  for (std::size_t index = 0; index < transcript.size(); ++index) {
    const auto &entry = transcript[index];
    auto &emitted = cursor.transcript_offsets[index];
    if (entry.role != pigpen::core::TranscriptRole::assistant) {
      if (index >= previous_size) {
        auto &stream = entry.role == pigpen::core::TranscriptRole::error
                           ? std::cerr
                           : std::cout;
        stream << transcript_role_name(entry.role) << "[turn=" << entry.turn
               << "]: " << entry.text << '\n';
      }
      continue;
    }
    if (entry.text.size() <= emitted) {
      continue;
    }
    const auto delta = std::string_view{entry.text}.substr(emitted);
    std::cout << "assistant[turn=" << entry.turn << "]: " << delta;
    if (delta.back() != '\n') {
      std::cout << '\n';
    }
    emitted = entry.text.size();
  }

  const auto &activities = session.tool_activities();
  for (; cursor.activities_printed < activities.size();
       ++cursor.activities_printed) {
    const auto &activity = activities[cursor.activities_printed];
    std::cout << "tool[turn=" << activity.turn << ",tick=" << activity.tick
              << "] " << pigpen::core::tool_kind_name(activity.kind)
              << " args=" << activity.arguments_json
              << " result=" << activity.result_json << " position=("
              << activity.before.x << ',' << activity.before.y << ")->("
              << activity.after.x << ',' << activity.after.y << ")\n";
  }
  std::cout.flush();
}

/// @brief Pumps one session to completion and maps the outcome to an exit
/// code.
[[nodiscard]] int run(const pigpen::core::CliOptions &options) {
  const pigpen::agent::SessionLabels labels{
      .prompt_variant = options.prompt_variant,
      .prompt_file = options.prompt_file,
  };
  auto created = pigpen::agent::Session::create(options.config,
                                                options.log_directory, labels);
  if (!created) {
    std::cerr << "startup error: " << created.error() << '\n';
    return runtime_error_exit;
  }
  const auto session = std::move(*created);
  const auto &config = options.config;

  std::cout << "session model=" << std::quoted(config.model)
            << " base_url=" << std::quoted(config.base_url)
            << " seed=" << config.seed << " turns=" << config.turn_budget
            << " max_tool_rounds=" << config.max_tool_rounds
            << " max_world_tool_calls_per_turn="
            << pigpen::core::max_world_tool_calls_per_turn
            << " max_output_tokens=" << config.max_output_tokens
            << " temperature=" << config.temperature << " top_p=";
  if (config.top_p) {
    std::cout << *config.top_p;
  } else {
    std::cout << "unset";
  }
  std::cout << " reasoning_mode="
            << pigpen::core::reasoning_mode_name(config.reasoning_mode)
            << " sampling_seed=";
  if (config.sampling_seed) {
    std::cout << *config.sampling_seed;
  } else {
    std::cout << "unset";
  }
  std::cout << " prompts=";
  if (const auto &file = labels.prompt_file) {
    std::cout << std::quoted(file->string());
  } else {
    std::cout << "built-in";
  }
  std::cout << "\nlog_path=" << std::quoted(session->metrics_path().string())
            << std::endl;

  if (options.user_input) {
    static_cast<void>(session->queue_user_input(*options.user_input));
  }
  if (!session->play()) {
    std::cerr << "startup error: episode could not enter playing state\n";
    return runtime_error_exit;
  }

  // Cancellation is cooperative: after stop() we keep pumping until harnesscpp
  // delivers the terminal callback, so the JSONL footer is still written. A
  // signal waits for that indefinitely; a timeout allows a finite grace period
  // so the command stays scriptable.
  OutputCursor cursor;
  auto deadline = std::chrono::steady_clock::now() + options.timeout;
  bool timed_out = false;
  int termination_signal = 0;
  for (;;) {
    if (termination_signal == 0 && requested_termination_signal != 0) {
      termination_signal = requested_termination_signal;
      std::cerr << "received signal " << termination_signal
                << "; cancelling active turn and finalizing metrics\n";
      static_cast<void>(session->stop());
    }

    const auto pump = session->pump();
    print_updates(*session, cursor);
    if (session->runner().snapshot().state ==
        pigpen::core::RunState::finished) {
      break;
    }

    if (const auto now = std::chrono::steady_clock::now(); now >= deadline) {
      if (timed_out) {
        if (termination_signal == 0) {
          std::cerr << "timeout: cancellation did not finish within 15 "
                       "seconds\n";
          break;
        }
      } else {
        timed_out = true;
        deadline = now + cancellation_grace;
        std::cerr << "timeout after " << options.timeout.count()
                  << " seconds; cancelling active turn\n";
        static_cast<void>(session->stop());
      }
    }

    if (pump.callbacks_delivered == 0 && pump.events_remaining == 0) {
      std::this_thread::sleep_for(1ms);
    }
  }

  const auto snapshot = session->runner().snapshot();
  std::cout << "summary finish_reason="
            << (snapshot.finish_reason
                    ? pigpen::core::finish_reason_name(*snapshot.finish_reason)
                    : "unfinished")
            << " turns_used=" << snapshot.turns_used
            << " turn_budget=" << snapshot.turn_budget
            << " score=" << session->world().score()
            << " tool_calls=" << session->tool_activities().size() << '\n'
            << "log_path=" << std::quoted(session->metrics_path().string())
            << std::endl;

  if (!session->metrics_error().empty()) {
    std::cerr << "metrics error: " << session->metrics_error() << '\n';
    return metrics_error_exit;
  }
  if (termination_signal != 0) {
    return signal_exit_base + termination_signal;
  }
  if (timed_out) {
    return timeout_exit;
  }
  // Only the timeout path can leave the loop unfinished, so the reason is set.
  using enum pigpen::core::FinishReason;
  if (const auto reason = *snapshot.finish_reason;
      reason == error || reason == cancelled || reason == stopped) {
    if (!snapshot.error.empty()) {
      std::cerr << "terminal error: " << snapshot.error << '\n';
    }
    return runtime_error_exit;
  }
  if (session->tool_activities().empty()) {
    std::cerr << "validation error: model completed without a successfully "
                 "decoded world-tool invocation\n";
    return no_tools_exit;
  }
  return 0;
}

} // namespace

int main(const int argc, char **argv) {
  if (std::signal(SIGINT, request_termination) == SIG_ERR ||
      std::signal(SIGTERM, request_termination) == SIG_ERR) {
    std::cerr << "runtime error: could not install SIGINT/SIGTERM handlers\n";
    return runtime_error_exit;
  }
  const std::string_view program = argc > 0 ? argv[0] : "pig-pen-headless";
  auto options = pigpen::core::parse_cli_options(
      argc, argv, pigpen::core::CliMode::headless);
  if (!options) {
    std::cerr << "option error: " << options.error() << "\n\n";
    pigpen::core::print_cli_usage(std::cerr, program,
                                  pigpen::core::CliMode::headless);
    return usage_error_exit;
  }
  if (options->help) {
    pigpen::core::print_cli_usage(std::cout, program,
                                  pigpen::core::CliMode::headless);
    return 0;
  }
  // The option itself parsed, so a bad file gets its own message, not usage.
  if (const auto &file = options->prompt_file) {
    auto prompts = pigpen::agent::load_prompt_file(*file);
    if (!prompts) {
      std::cerr << "option error: " << prompts.error() << '\n';
      return usage_error_exit;
    }
    options->config.prompts = std::move(*prompts);
  }
  return run(*options);
}
