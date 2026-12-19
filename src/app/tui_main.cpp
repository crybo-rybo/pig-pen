/// @file tui_main.cpp
/// @brief Interactive single-run FTXUI terminal entry point (`pig-pen`).
///
/// Creates one CLI-configured agent::Session, drives Session::pump() and
/// ui::WorldAnimationState strictly on the main thread via ftxui::Loop, pauses
/// at the end of the episode so the user can inspect the score and log path,
/// and handles cooperative cancellation on q, Ctrl+C, SIGINT, and SIGTERM.
#include "agent/prompt_file.hpp"
#include "agent/session.hpp"
#include "core/cli_options.hpp"
#include "core/episode_runner.hpp"
#include "ui/tui_app.hpp"

#include <ftxui/component/event.hpp>
#include <ftxui/component/loop.hpp>
#include <ftxui/component/screen_interactive.hpp>

#include <chrono>
#include <csignal>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <thread>
#include <utility>

namespace {

using namespace std::chrono_literals;

constexpr int usage_error_exit = 2;
constexpr int runtime_error_exit = 1;
constexpr int signal_exit_base = 128;

/// Async-signal-safe termination request; polled by the main pump loop.
volatile std::sig_atomic_t requested_termination_signal = 0;

extern "C" void request_termination(const int signal_number) noexcept {
  requested_termination_signal = signal_number;
}

} // namespace

int main(const int argc, char **argv) {
  const std::string_view program = argc > 0 ? argv[0] : "pig-pen";
  auto options =
      pigpen::core::parse_cli_options(argc, argv, pigpen::core::CliMode::tui);
  if (!options) {
    std::cerr << "option error: " << options.error() << "\n\n";
    pigpen::core::print_cli_usage(std::cerr, program,
                                  pigpen::core::CliMode::tui);
    return usage_error_exit;
  }
  if (options->help) {
    pigpen::core::print_cli_usage(std::cout, program,
                                  pigpen::core::CliMode::tui);
    return 0;
  }
  if (const auto &file = options->prompt_file) {
    auto prompts = pigpen::agent::load_prompt_file(*file);
    if (!prompts) {
      std::cerr << "option error: " << prompts.error() << '\n';
      return usage_error_exit;
    }
    options->config.prompts = std::move(*prompts);
  }

  const pigpen::agent::SessionLabels labels{
      .prompt_variant = options->prompt_variant,
      .prompt_file = options->prompt_file,
  };
  auto created = pigpen::agent::Session::create(options->config,
                                                options->log_directory, labels);
  if (!created) {
    std::cerr << "startup error: " << created.error() << '\n';
    return runtime_error_exit;
  }
  const auto session = std::move(*created);
  if (options->user_input) {
    static_cast<void>(session->queue_user_input(*options->user_input));
  }
  if (!session->play()) {
    std::cerr << "startup error: episode could not enter playing state\n";
    return runtime_error_exit;
  }

  {
    pigpen::ui::TuiApp app(session);

    auto screen = ftxui::ScreenInteractive::Fullscreen();
    // Handle Ctrl+C inside TuiApp so an active episode cancels cooperatively
    // and finalizes its JSONL footer before exiting.
    screen.ForceHandleCtrlC(false);

    ftxui::Loop loop(&screen, app.component());

    // Install after Loop::Loop() (which calls ScreenInteractive::Install()) so
    // SIGINT and SIGTERM route into cooperative cancellation rather than
    // abrupt teardown.
    if (std::signal(SIGINT, request_termination) == SIG_ERR ||
        std::signal(SIGTERM, request_termination) == SIG_ERR) {
      std::cerr << "runtime error: could not install SIGINT/SIGTERM handlers\n";
      return runtime_error_exit;
    }

    const auto start = std::chrono::steady_clock::now();
    const auto now_seconds = [&]() {
      return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                           start)
          .count();
    };

    while (!loop.HasQuitted()) {
      if (requested_termination_signal != 0) {
        app.request_quit();
      }

      const auto tick = app.tick(now_seconds());
      if (app.ready_to_exit()) {
        screen.Exit();
        break;
      }

      if (tick.redraw_needed) {
        screen.PostEvent(ftxui::Event::Custom);
      }

      loop.RunOnce();

      if (app.ready_to_exit()) {
        screen.Exit();
        break;
      }

      if (tick.callbacks_delivered == 0U && tick.events_remaining == 0U) {
        std::this_thread::sleep_for(16ms);
      }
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

  if (requested_termination_signal != 0) {
    return signal_exit_base + static_cast<int>(requested_termination_signal);
  }
  return 0;
}
