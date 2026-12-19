/// @file tui_app.hpp
/// @brief Interactive FTXUI terminal UI for Pig Pen.
///
/// TuiApp owns at most one agent::Session (the atomic reset unit), drives
/// Session::pump() and WorldAnimationState solely from tick() on the main
/// thread, and exposes an ftxui::Component so both tui_main and offscreen
/// Catch2 tests can render and dispatch events identically.
#pragma once

#include "agent/metrics_writer.hpp"
#include "agent/session.hpp"
#include "core/cli_options.hpp"
#include "core/config.hpp"
#include "ui/world_animation.hpp"
#include "world/world.hpp"

#include <ftxui/component/component.hpp>
#include <ftxui/dom/elements.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pigpen::ui {

/// @brief Right-pane view selection.
enum class TuiTab : std::uint8_t {
  transcript = 0,
  event_log = 1,
  stats_settings = 2,
};

/// @brief Summary of one TuiApp::tick() pass for the host event loop.
struct TuiTickResult {
  std::size_t callbacks_delivered{};
  std::size_t events_remaining{};
  bool animating{false};
  bool redraw_needed{false};
};

/// @brief FTXUI application state, layout, and input handling.
class TuiApp final {
public:
  /// @brief Construct from parsed CLI options.
  /// @param auto_start_if_model_set When true and options.config.model is
  /// non-empty, immediately creates the session, queues options.user_input,
  /// and starts playing.
  explicit TuiApp(const core::CliOptions &options,
                  bool auto_start_if_model_set = true);
  ~TuiApp() = default;

  TuiApp(const TuiApp &) = delete;
  TuiApp &operator=(const TuiApp &) = delete;

  /// @brief Root FTXUI component for Loop or offscreen test rendering.
  [[nodiscard]] ftxui::Component component() const noexcept { return root_; }

  /// @brief Pump the active session (if any) and advance world animations to
  /// @p now_seconds (monotonic clock seconds). Main thread only.
  [[nodiscard]] TuiTickResult tick(double now_seconds);

  /// @brief Begin cooperative shutdown. Cancels an active turn and keeps
  /// pumping until finished or the grace timeout elapses.
  void request_quit();

  /// @brief True once cooperative shutdown has finished and the loop may exit.
  [[nodiscard]] bool ready_to_exit() const noexcept { return ready_to_exit_; }

  /// @brief Active session, or nullptr when opened idle without a model.
  [[nodiscard]] const std::shared_ptr<agent::Session> &
  session() const noexcept {
    return session_;
  }

  /// @brief Replace the active session directly (used by tests to inject a
  /// known session without starting HTTP I/O).
  void adopt_session(std::shared_ptr<agent::Session> session);

  [[nodiscard]] TuiTab active_tab() const noexcept { return active_tab_; }
  [[nodiscard]] bool guidance_open() const noexcept { return guidance_open_; }
  [[nodiscard]] bool settings_focused() const noexcept {
    return focus_layer_ == 2;
  }
  [[nodiscard]] bool settings_dirty() const noexcept { return settings_dirty_; }
  [[nodiscard]] const std::string &inline_error() const noexcept {
    return inline_error_;
  }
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
  struct SettingsFormState {
    std::string base_url{};
    std::string model{};
    std::string seed{};
    std::string turn_budget{};
    std::string max_tool_rounds{};
    std::string max_output_tokens{};
    std::string temperature{};
    std::string top_p{};
    int reasoning_mode_index{0};
    std::string sampling_seed{};
    std::string prompt_file{};
    bool hidden_values{false};
    bool no_reward_feedback{false};
    bool opaque_look{false};

    friend bool operator==(const SettingsFormState &,
                           const SettingsFormState &) = default;
  };

  struct ValidatedSessionSpec {
    core::Config config{};
    agent::SessionLabels labels{};
  };

  void populate_form_from_options(const core::CliOptions &options);
  void
  populate_form_from_config(const core::Config &config,
                            const std::optional<std::filesystem::path> &file);
  void build_components();
  void sync_preset_from_flags();
  void apply_preset_to_flags(int preset_index);
  void refresh_dirty_state();
  void refresh_preview_world();

  [[nodiscard]] std::expected<ValidatedSessionSpec, std::string>
  validate_form() const;
  bool reset_session(bool auto_play);
  void toggle_play_pause();
  void stop_episode();
  void reroll_seed();
  void open_guidance();
  void close_guidance();
  void submit_guidance();
  void select_tab(TuiTab tab);
  void cycle_tab(int delta);
  void scroll_active_view(int delta);
  void jump_active_view_to_end();
  void jump_active_view_to_top();

  [[nodiscard]] bool is_settings_text_input_focused() const;
  [[nodiscard]] bool handle_event(ftxui::Event event);

  [[nodiscard]] ftxui::Element render_root() const;
  [[nodiscard]] ftxui::Element render_header() const;
  [[nodiscard]] ftxui::Element render_right_pane() const;
  [[nodiscard]] ftxui::Element render_transcript_tab() const;
  [[nodiscard]] ftxui::Element render_event_log_tab() const;
  [[nodiscard]] ftxui::Element render_stats_settings_tab() const;
  [[nodiscard]] ftxui::Element render_footer() const;

  std::shared_ptr<agent::Session> session_{};
  world::World preview_world_{0};
  WorldAnimationState animation_{};
  agent::PumpStats last_pump_stats_{};
  std::filesystem::path log_directory_{"logs"};
  std::string prompt_variant_{"default"};
  std::optional<std::string> pending_initial_input_{};
  std::optional<core::PromptTemplates> initial_loaded_prompts_{};
  std::optional<std::filesystem::path> initial_prompt_file_{};

  SettingsFormState form_{};
  SettingsFormState applied_form_{};
  bool settings_dirty_{false};
  std::string inline_error_{};

  int scenario_preset_index_{0};
  int anim_speed_index_{1};
  std::vector<std::string> reasoning_entries_{"disabled", "provider_default"};
  std::vector<std::string> scenario_entries_{
      "Default",     "Hidden values",  "No reward feedback",
      "Opaque look", "Blind learning", "Custom",
  };
  std::vector<std::string> speed_entries_{"0.5x", "1.0x", "2.0x", "4.0x",
                                          "8.0x"};

  TuiTab active_tab_{TuiTab::transcript};
  bool guidance_open_{false};
  std::string guidance_text_{};

  // 0 = browsing (global hotkeys), 1 = guidance input, 2 = settings form.
  int focus_layer_{0};
  int settings_selected_{0};

  // Scroll positions for Transcript, Event Log, and Stats/Settings.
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

  // FTXUI components.
  ftxui::Component idle_focus_{};
  ftxui::Component guidance_input_{};
  ftxui::Component base_url_input_{};
  ftxui::Component model_input_{};
  ftxui::Component seed_input_{};
  ftxui::Component turns_input_{};
  ftxui::Component max_tool_rounds_input_{};
  ftxui::Component max_output_tokens_input_{};
  ftxui::Component temperature_input_{};
  ftxui::Component top_p_input_{};
  ftxui::Component sampling_seed_input_{};
  ftxui::Component prompt_file_input_{};
  std::vector<ftxui::Component> settings_text_inputs_{};
  ftxui::Component reasoning_toggle_{};
  ftxui::Component scenario_toggle_{};
  ftxui::Component hidden_values_checkbox_{};
  ftxui::Component no_reward_checkbox_{};
  ftxui::Component opaque_look_checkbox_{};
  ftxui::Component anim_speed_toggle_{};
  ftxui::Component apply_reset_button_{};
  ftxui::Component settings_container_{};
  ftxui::Component focus_tab_{};
  ftxui::Component root_{};
};

} // namespace pigpen::ui
