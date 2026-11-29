/// @file app_ui.hpp
/// @brief The Dear ImGui front end: session ownership and panel drawing.
#pragma once

#include "agent/session.hpp"
#include "core/config.hpp"
#include "ui/world_animation.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace pigpen::ui {

/// @brief The GUI application: session, top bar, and dockable workspace panels.
/// The GUI entry point only constructs it and calls pump() and draw() each
/// frame.
///
/// A Session is the reset unit, so connection and scenario edits never touch
/// a live episode; they take effect when Reset rebuilds the session wholesale.
class AppUi final {
public:
  /// @brief Seeds the settings from @p initial_config and the Prompt file
  /// field from @p initial_prompt_file; a non-empty model identifier creates
  /// and auto-starts a session immediately.
  explicit AppUi(const core::Config &initial_config,
                 std::string initial_prompt_file = {});

  /// @brief Advances the session and the animation timeline; call once per
  /// frame, before draw().
  /// @param now_seconds Monotonic time supplied by the frame loop.
  void pump(double now_seconds);

  /// @brief Emits the top bar and every panel for the current ImGui frame.
  void draw();

private:
  /// @brief The Config the settings widgets describe; Session::create validates
  /// it.
  [[nodiscard]] core::Config config_from_controls() const;
  /// @brief True when settings differ from the active session's config.
  [[nodiscard]] bool has_pending_settings() const;
  /// @brief Replaces the session with one built from the settings — the only
  /// way settings changes are applied. A non-empty prompt file is read again
  /// each time. Failures leave the old session and surface in visible_error_.
  void recreate_session(bool auto_play);
  void reroll_and_reset();
  void build_default_dock_layout(std::uint32_t dockspace_id);

  void draw_top_bar();
  void draw_status_banner();
  void draw_world_panel();
  void draw_transcript_panel();
  void draw_event_log_panel();
  void draw_settings_panel();
  void draw_stats_panel();

  std::shared_ptr<agent::Session> session_{};
  WorldAnimationState animation_{};
  agent::PumpStats pump_stats_{};

  /// Settings for the next session. turn_budget, max_tool_rounds,
  /// max_output_tokens, top_p, and sampling_seed are edited through the widget
  /// mirrors below instead.
  core::Config controls_{};
  int turn_budget_{};
  int max_tool_rounds_{};
  int max_output_tokens_{};
  bool use_top_p_{};
  double top_p_{1.0};
  bool use_sampling_seed_{};
  std::uint32_t sampling_seed_{};
  /// Index into the scenario presets; nullopt once a flag is edited by hand.
  std::optional<std::size_t> preset_{0};
  /// Prompt file for the next session; empty selects the built-in text.
  std::string prompt_file_{};
  /// The trimmed prompt file the current session loaded, or empty.
  std::string session_prompt_file_{};

  std::string event_filter_{};
  bool transcript_auto_scroll_{true};
  bool transcript_show_prompts_{false};
  float animation_speed_{1.0F};

  std::string visible_error_{};
  bool dock_layout_checked_{false};
  bool focus_default_tab_{false};
};

} // namespace pigpen::ui
