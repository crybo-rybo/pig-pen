/// @file tui_app.hpp
/// @brief Interactive single-run FTXUI terminal UI for Pig Pen.
///
/// TuiApp renders one CLI-configured agent::Session, drives Session::pump()
/// and WorldAnimationState solely from tick() on the main thread, stays open
/// when the episode finishes so the user can inspect the score and log path,
/// and exposes an ftxui::Component for both tui_main and offscreen Catch2
/// tests.
#pragma once

#include "agent/metrics_writer.hpp"
#include "agent/session.hpp"
#include "core/episode_runner.hpp"
#include "ui/world_animation.hpp"

#include <ftxui/component/component.hpp>
#include <ftxui/dom/elements.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace pigpen::ui {

/// @brief Right-pane view selection.
enum class TuiTab : std::uint8_t {
  transcript = 0,
  event_log = 1,
  stats = 2,
};

/// @brief Summary of one TuiApp::tick() pass for the host event loop.
struct TuiTickResult {
  std::size_t callbacks_delivered{};
  std::size_t events_remaining{};
  bool animating{false};
  bool redraw_needed{false};
};

/// @brief FTXUI application state, layout, and input handling for one run.
class TuiApp final {
public:
  /// @brief Construct around an already-created non-null Session.
  explicit TuiApp(std::shared_ptr<agent::Session> session);
  ~TuiApp() = default;

  TuiApp(const TuiApp &) = delete;
  TuiApp &operator=(const TuiApp &) = delete;

  /// @brief Root FTXUI component for Loop or offscreen test rendering.
  [[nodiscard]] ftxui::Component component() const noexcept { return root_; }

  /// @brief Pump the session and advance world animations to @p now_seconds
  /// (monotonic clock seconds). Main thread only.
  [[nodiscard]] TuiTickResult tick(double now_seconds);

  /// @brief Begin cooperative shutdown. If the run is still active, stops it
  /// and keeps pumping until finished or the grace timeout elapses. If the run
  /// has already finished, exits immediately.
  void request_quit();

  /// @brief True once shutdown is complete and the loop may exit.
  [[nodiscard]] bool ready_to_exit() const noexcept { return ready_to_exit_; }

  [[nodiscard]] const std::shared_ptr<agent::Session> &
  session() const noexcept {
    return session_;
  }
  [[nodiscard]] TuiTab active_tab() const noexcept { return active_tab_; }
  [[nodiscard]] bool guidance_open() const noexcept { return guidance_open_; }
  [[nodiscard]] const std::string &guidance_draft() const noexcept {
    return guidance_text_;
  }
  [[nodiscard]] WorldAnimationState &animation() noexcept { return animation_; }
  [[nodiscard]] const WorldAnimationState &animation() const noexcept {
    return animation_;
  }

  /// @brief Render the left world-grid pane (useful for focused unit checks).
  [[nodiscard]] ftxui::Element render_world_pane() const;

private:
  void toggle_play_pause();
  void stop_episode();
  void step_anim_speed(int delta);
  void open_guidance();
  void close_guidance();
  void submit_guidance();
  void select_tab(TuiTab tab);
  void scroll_active_view(int delta);
  void jump_active_view(bool to_end);

  [[nodiscard]] bool handle_event(ftxui::Event event);

  [[nodiscard]] ftxui::Element render_root() const;
  [[nodiscard]] ftxui::Element render_header() const;
  [[nodiscard]] ftxui::Element render_right_pane() const;
  [[nodiscard]] ftxui::Element render_transcript_tab() const;
  [[nodiscard]] ftxui::Element render_event_log_tab() const;
  [[nodiscard]] ftxui::Element render_stats_tab() const;
  [[nodiscard]] ftxui::Element render_footer() const;

  std::shared_ptr<agent::Session> session_{};
  WorldAnimationState animation_{};
  agent::PumpStats last_pump_stats_{};
  std::size_t anim_speed_index_{1};

  TuiTab active_tab_{TuiTab::transcript};
  bool guidance_open_{false};
  std::string guidance_text_{};

  bool transcript_follow_{true};
  int transcript_scroll_{0};
  mutable int last_transcript_row_count_{0};
  bool event_follow_{true};
  int event_scroll_{0};
  mutable int last_event_row_count_{0};
  int stats_scroll_{0};
  mutable int last_stats_row_count_{0};

  // Cached change detection to avoid redundant frames when idle.
  double last_tick_seconds_{0.0};
  bool quitting_{false};
  double quit_requested_at_{0.0};
  bool ready_to_exit_{false};
  bool dirty_frame_{true};
  std::size_t last_activity_count_{0};
  std::size_t last_transcript_count_{0};
  std::size_t last_assistant_length_{0};
  core::RunState last_run_state_{core::RunState::idle};
  bool last_turn_in_flight_{false};

  ftxui::Component guidance_input_{};
  ftxui::Component root_{};
};

} // namespace pigpen::ui
