/// @file tui_main.cpp
/// @brief Interactive FTXUI terminal entry point (`pig-pen`).
///
/// Creates a CLI-configured agent::Session, drives Session::pump() and
/// ui::WorldAnimationState strictly on the main thread via ftxui::Loop, pauses
/// at the end of the episode so the user can inspect the score and log path
/// (and optionally restart with a fresh Session via `r`), and handles
/// cooperative cancellation on q, Ctrl+C, SIGINT, and SIGTERM.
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
#include <expected>
#include <iomanip>
#include <iostream>
#include <memory>
#include <pthread.h>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <utility>

namespace {

using namespace std::chrono_literals;

constexpr int usage_error_exit = 2;
constexpr int runtime_error_exit = 1;
constexpr int metrics_error_exit = 4;
constexpr int signal_exit_base = 128;

// Block before Session or FTXUI starts any threads. The mask is inherited
// and stays in effect even when FTXUI replaces its handlers on resume.
// Leave the first request pending through process teardown.
bool block_termination_signals() {
  sigset_t signals{};
  sigemptyset(&signals);
  sigaddset(&signals, SIGINT);
  sigaddset(&signals, SIGTERM);
  return pthread_sigmask(SIG_BLOCK, &signals, nullptr) == 0;
}

int pending_termination_signal() {
  sigset_t pending{};
  sigpending(&pending);
  if (sigismember(&pending, SIGINT) == 1) {
    return SIGINT;
  }
  return sigismember(&pending, SIGTERM) == 1 ? SIGTERM : 0;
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

  if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
    std::cerr << "pig-pen requires a terminal for input and output. "
                 "Use pig-pen-headless for scripted runs.\n";
    return usage_error_exit;
  }
  if (!block_termination_signals()) {
    std::cerr << "runtime error: could not block SIGINT/SIGTERM\n";
    return runtime_error_exit;
  }

  const pigpen::agent::SessionLabels labels{
      .prompt_variant = options->prompt_variant,
      .prompt_file = options->prompt_file,
  };
  const auto create_session = [&]()
      -> std::expected<std::shared_ptr<pigpen::agent::Session>, std::string> {
    auto created = pigpen::agent::Session::create(
        options->config, options->log_directory, labels);
    if (!created) {
      return std::unexpected(std::move(created.error()));
    }
    if (options->user_input) {
      static_cast<void>((*created)->queue_user_input(*options->user_input));
    }
    if (!(*created)->play()) {
      return std::unexpected("episode could not enter playing state");
    }
    return created;
  };

  auto initial_session = create_session();
  if (!initial_session) {
    std::cerr << "startup error: " << initial_session.error() << '\n';
    return runtime_error_exit;
  }

  int termination_signal = 0;
  bool unexpected_exit = false;
  std::shared_ptr<pigpen::agent::Session> session;
  {
    // Move ownership into TuiApp so restarting destroys the previous Session
    // immediately instead of keeping its worker thread alive until exit.
    pigpen::ui::TuiApp app(std::move(*initial_session), create_session);

    auto screen = ftxui::ScreenInteractive::Fullscreen();
    // Handle Ctrl+C inside TuiApp so an active episode cancels cooperatively
    // and finalizes its JSONL footer before exiting.
    screen.ForceHandleCtrlC(false);

    ftxui::Loop loop(&screen, app.component());

    const auto start = std::chrono::steady_clock::now();
    const auto now_seconds = [&]() {
      return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                           start)
          .count();
    };

    while (!app.ready_to_exit()) {
      if (termination_signal == 0) {
        termination_signal = pending_termination_signal();
      }
      // If FTXUI exits independently, keep pumping the session without
      // posting any more screen events until cancellation completes.
      unexpected_exit = loop.HasQuitted();
      if (termination_signal != 0 || unexpected_exit) {
        app.request_quit();
      }

      const auto tick = app.tick(now_seconds());
      if (!unexpected_exit && !app.ready_to_exit()) {
        if (tick.redraw_needed) {
          screen.PostEvent(ftxui::Event::Custom);
        }
        loop.RunOnce();
      }

      if (tick.callbacks_delivered == 0U && tick.events_remaining == 0U) {
        std::this_thread::sleep_for(16ms);
      }
    }

    session = app.session();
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
  using enum pigpen::core::FinishReason;
  if (unexpected_exit || !snapshot.finish_reason ||
      snapshot.finish_reason == error || snapshot.finish_reason == cancelled) {
    return runtime_error_exit;
  }
  return 0;
}
