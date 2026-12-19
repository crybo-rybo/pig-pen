/// @file tui_app.cpp
/// @brief Implements the single-run FTXUI terminal user interface for Pig Pen.
#include "ui/tui_app.hpp"

#include "core/config.hpp"
#include "core/episode_runner.hpp"
#include "core/events.hpp"
#include "ui/tool_format.hpp"
#include "world/world.hpp"

#include <ftxui/component/component.hpp>
#include <ftxui/component/component_options.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/color.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace pigpen::ui {
namespace {

constexpr double quit_grace_seconds = 5.0;
constexpr std::array<float, 5> anim_speed_values{0.5F, 1.0F, 2.0F, 4.0F, 8.0F};
constexpr std::array<std::string_view, 5> anim_speed_labels{
    "0.5x", "1.0x", "2.0x", "4.0x", "8.0x",
};

[[nodiscard]] std::string_view trim_ascii(std::string_view value) noexcept {
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t' ||
                            value.front() == '\r' || value.front() == '\n')) {
    value.remove_prefix(1U);
  }
  while (!value.empty() && (value.back() == ' ' || value.back() == '\t' ||
                            value.back() == '\r' || value.back() == '\n')) {
    value.remove_suffix(1U);
  }
  return value;
}

[[nodiscard]] std::string format_double_compact(const double value) {
  std::array<char, 64> buffer{};
  const auto [ptr, error] =
      std::to_chars(buffer.data(), buffer.data() + buffer.size(), value,
                    std::chars_format::general, 6);
  if (error != std::errc{}) {
    return std::to_string(value);
  }
  return std::string{buffer.data(), ptr};
}

[[nodiscard]] std::string format_signed_int(const int value) {
  return value > 0 ? ("+" + std::to_string(value)) : std::to_string(value);
}

[[nodiscard]] bool is_on_look_ray(const world::Position cell,
                                  const VisualEffect &effect) noexcept {
  if (effect.kind != core::ToolKind::look || !effect.direction) {
    return false;
  }
  switch (*effect.direction) {
  case world::Direction::north:
    return cell.x == effect.origin.x && cell.y > effect.origin.y;
  case world::Direction::south:
    return cell.x == effect.origin.x && cell.y < effect.origin.y;
  case world::Direction::east:
    return cell.y == effect.origin.y && cell.x > effect.origin.x;
  case world::Direction::west:
    return cell.y == effect.origin.y && cell.x < effect.origin.x;
  }
  return false;
}

[[nodiscard]] ftxui::Color item_color(const world::ItemType item) noexcept {
  switch (item) {
  case world::ItemType::berry:
    return ftxui::Color::MagentaLight;
  case world::ItemType::apple:
    return ftxui::Color::RedLight;
  case world::ItemType::truffle:
    return ftxui::Color::YellowLight;
  case world::ItemType::toadstool:
    return ftxui::Color::GreenLight;
  }
  return ftxui::Color::White;
}

[[nodiscard]] char item_symbol(const world::ItemType item) noexcept {
  switch (item) {
  case world::ItemType::berry:
    return 'b';
  case world::ItemType::apple:
    return 'a';
  case world::ItemType::truffle:
    return 'T';
  case world::ItemType::toadstool:
    return 'x';
  }
  return '?';
}

[[nodiscard]] std::size_t
count_observed_cells(const world::World &world) noexcept {
  std::size_t count = 0U;
  for (int y = 0; y < world::World::height; ++y) {
    for (int x = 0; x < world::World::width; ++x) {
      if (world.is_observed({.x = x, .y = y})) {
        ++count;
      }
    }
  }
  return count;
}

[[nodiscard]] ftxui::Color score_color(const int score) noexcept {
  if (score > 0) {
    return ftxui::Color::GreenLight;
  }
  if (score < 0) {
    return ftxui::Color::RedLight;
  }
  return ftxui::Color::GrayLight;
}

} // namespace

TuiApp::TuiApp(std::shared_ptr<agent::Session> session)
    : session_(std::move(session)) {
  if (!session_) {
    throw std::invalid_argument("TuiApp requires a non-null Session");
  }

  animation_.reset(session_->world().position());
  animation_.set_speed(anim_speed_values[anim_speed_index_]);

  const auto snap = session_->runner().snapshot();
  last_run_state_ = snap.state;
  last_turn_in_flight_ = snap.turn_in_flight;
  last_activity_count_ = session_->tool_activities().size();
  last_transcript_count_ = session_->runner().transcript().size();

  ftxui::InputOption opt;
  opt.content = &guidance_text_;
  opt.placeholder = "Type guidance for the next turn...";
  opt.multiline = false;
  opt.on_enter = [this] { submit_guidance(); };
  opt.on_change = [this] { dirty_frame_ = true; };
  guidance_input_ = ftxui::Input(opt);

  const auto rendered =
      ftxui::Renderer(guidance_input_, [this] { return render_root(); });
  root_ = ftxui::CatchEvent(rendered, [this](ftxui::Event event) {
    return handle_event(std::move(event));
  });
}

void TuiApp::toggle_play_pause() {
  const auto snap = session_->runner().snapshot();
  if (snap.state == core::RunState::idle ||
      snap.state == core::RunState::paused) {
    static_cast<void>(session_->play());
    dirty_frame_ = true;
  } else if (snap.state == core::RunState::playing) {
    static_cast<void>(session_->pause());
    dirty_frame_ = true;
  }
}

void TuiApp::stop_episode() {
  if (session_->runner().snapshot().state != core::RunState::finished) {
    static_cast<void>(session_->stop());
    dirty_frame_ = true;
  }
}

void TuiApp::step_anim_speed(const int delta) {
  const int next = std::clamp(static_cast<int>(anim_speed_index_) + delta, 0,
                              static_cast<int>(anim_speed_values.size()) - 1);
  anim_speed_index_ = static_cast<std::size_t>(next);
  animation_.set_speed(anim_speed_values[anim_speed_index_]);
  dirty_frame_ = true;
}

void TuiApp::open_guidance() {
  if (session_->runner().snapshot().state == core::RunState::finished) {
    return;
  }
  guidance_open_ = true;
  dirty_frame_ = true;
}

void TuiApp::close_guidance() {
  guidance_open_ = false;
  guidance_text_.clear();
  dirty_frame_ = true;
}

void TuiApp::submit_guidance() {
  if (const auto trimmed = trim_ascii(guidance_text_); !trimmed.empty()) {
    static_cast<void>(session_->queue_user_input(std::string{trimmed}));
  }
  close_guidance();
}

void TuiApp::select_tab(const TuiTab tab) {
  active_tab_ = tab;
  dirty_frame_ = true;
}

void TuiApp::scroll_active_view(const int delta) {
  const auto scroll_feed = [&](bool &follow, int &scroll_index,
                               const int row_count) {
    const int max_row = std::max(0, row_count - 1);
    if (delta < 0) {
      if (follow) {
        follow = false;
        scroll_index = std::max(0, max_row + delta);
      } else {
        scroll_index = std::max(0, std::min(scroll_index, max_row) + delta);
      }
    } else if (delta > 0 && !follow) {
      scroll_index = std::min(max_row, scroll_index + delta);
      if (scroll_index >= max_row) {
        follow = true;
      }
    }
  };

  if (active_tab_ == TuiTab::transcript) {
    scroll_feed(transcript_follow_, transcript_scroll_,
                last_transcript_row_count_);
  } else if (active_tab_ == TuiTab::event_log) {
    scroll_feed(event_follow_, event_scroll_, last_event_row_count_);
  } else {
    const int max_row = std::max(0, last_stats_row_count_ - 1);
    stats_scroll_ = std::clamp(stats_scroll_ + delta, 0, max_row);
  }
  dirty_frame_ = true;
}

void TuiApp::jump_active_view(const bool to_end) {
  if (active_tab_ == TuiTab::transcript) {
    transcript_follow_ = to_end;
    if (!to_end) {
      transcript_scroll_ = 0;
    }
  } else if (active_tab_ == TuiTab::event_log) {
    event_follow_ = to_end;
    if (!to_end) {
      event_scroll_ = 0;
    }
  } else {
    stats_scroll_ = to_end ? std::max(0, last_stats_row_count_ - 1) : 0;
  }
  dirty_frame_ = true;
}

void TuiApp::request_quit() {
  if (quitting_) {
    return;
  }
  quitting_ = true;
  quit_requested_at_ = last_tick_seconds_;
  dirty_frame_ = true;

  if (session_->runner().snapshot().state == core::RunState::finished) {
    ready_to_exit_ = true;
    return;
  }
  static_cast<void>(session_->stop());
  last_pump_stats_ = session_->pump();
  if (session_->runner().snapshot().state == core::RunState::finished) {
    ready_to_exit_ = true;
  }
}

TuiTickResult TuiApp::tick(const double now_seconds) {
  last_tick_seconds_ = now_seconds;
  TuiTickResult result{};

  const auto pump = session_->pump();
  last_pump_stats_ = pump;
  result.callbacks_delivered = pump.callbacks_delivered;
  result.events_remaining = pump.events_remaining;

  const auto &activities = session_->tool_activities();
  const auto was_animating = animation_.queued_action_count() > 0U;
  animation_.update(activities, session_->world().position(), now_seconds);
  const auto is_animating = animation_.queued_action_count() > 0U;
  result.animating = is_animating;

  const auto snap = session_->runner().snapshot();
  if (snap.state == core::RunState::finished && guidance_open_) {
    close_guidance();
  }

  const auto &transcript = session_->runner().transcript();
  const std::size_t tail_len =
      transcript.empty() ? 0U : transcript.back().text.size();

  if (pump.callbacks_delivered > 0U || was_animating || is_animating ||
      activities.size() != last_activity_count_ ||
      transcript.size() != last_transcript_count_ ||
      tail_len != last_assistant_length_ || snap.state != last_run_state_ ||
      snap.turn_in_flight != last_turn_in_flight_) {
    dirty_frame_ = true;
    last_activity_count_ = activities.size();
    last_transcript_count_ = transcript.size();
    last_assistant_length_ = tail_len;
    last_run_state_ = snap.state;
    last_turn_in_flight_ = snap.turn_in_flight;
  }

  if (quitting_ && !ready_to_exit_) {
    if (snap.state == core::RunState::finished ||
        (now_seconds - quit_requested_at_) >= quit_grace_seconds) {
      ready_to_exit_ = true;
    }
    dirty_frame_ = true;
  }

  result.redraw_needed = dirty_frame_;
  dirty_frame_ = false;
  return result;
}

bool TuiApp::handle_event(ftxui::Event event) {
  if (event == ftxui::Event::CtrlC) {
    request_quit();
    return true;
  }

  if (guidance_open_) {
    if (event == ftxui::Event::Escape) {
      close_guidance();
      return true;
    }
    if (event == ftxui::Event::Return) {
      submit_guidance();
      return true;
    }
    static_cast<void>(guidance_input_->OnEvent(std::move(event)));
    dirty_frame_ = true;
    return true;
  }

  if (event == ftxui::Event::Character('q')) {
    request_quit();
    return true;
  }
  if (event == ftxui::Event::Character(' ')) {
    toggle_play_pause();
    return true;
  }
  if (event == ftxui::Event::Character('s')) {
    stop_episode();
    return true;
  }
  if (event == ftxui::Event::Character('g')) {
    open_guidance();
    return true;
  }
  if (event == ftxui::Event::Character('+') ||
      event == ftxui::Event::Character('=')) {
    step_anim_speed(+1);
    return true;
  }
  if (event == ftxui::Event::Character('-')) {
    step_anim_speed(-1);
    return true;
  }
  if (event == ftxui::Event::Character('1')) {
    select_tab(TuiTab::transcript);
    return true;
  }
  if (event == ftxui::Event::Character('2')) {
    select_tab(TuiTab::event_log);
    return true;
  }
  if (event == ftxui::Event::Character('3')) {
    select_tab(TuiTab::stats);
    return true;
  }
  if (event == ftxui::Event::Tab || event == ftxui::Event::TabReverse) {
    const int delta = event == ftxui::Event::Tab ? +1 : -1;
    const int next = (static_cast<int>(active_tab_) + delta + 3) % 3;
    select_tab(static_cast<TuiTab>(next));
    return true;
  }
  if (event == ftxui::Event::Character('j') ||
      event == ftxui::Event::ArrowDown) {
    scroll_active_view(+1);
    return true;
  }
  if (event == ftxui::Event::Character('k') || event == ftxui::Event::ArrowUp) {
    scroll_active_view(-1);
    return true;
  }
  if (event == ftxui::Event::PageDown) {
    scroll_active_view(+10);
    return true;
  }
  if (event == ftxui::Event::PageUp) {
    scroll_active_view(-10);
    return true;
  }
  if (event == ftxui::Event::Character('G') || event == ftxui::Event::End) {
    jump_active_view(true);
    return true;
  }
  if (event == ftxui::Event::Home) {
    jump_active_view(false);
    return true;
  }

  return false;
}

ftxui::Element TuiApp::render_root() const {
  using namespace ftxui;

  auto body = hbox({
                  render_world_pane() | size(WIDTH, EQUAL, 34),
                  separator(),
                  render_right_pane() | flex,
              }) |
              flex;

  return vbox({
             render_header(),
             separator(),
             std::move(body),
             separator(),
             render_footer(),
         }) |
         border;
}

ftxui::Element TuiApp::render_header() const {
  using namespace ftxui;

  const auto &world = session_->world();
  const auto snap = session_->runner().snapshot();
  const int score = world.score();

  std::string badge_text = "IDLE";
  Color badge_bg = Color::GrayDark;
  Color badge_fg = Color::White;

  if (quitting_) {
    badge_text = "STOPPING";
    badge_bg = Color::Yellow;
    badge_fg = Color::Black;
  } else if (!session_->metrics_error().empty() ||
             (snap.state == core::RunState::finished &&
              snap.finish_reason == core::FinishReason::error)) {
    badge_text = "ERROR";
    badge_bg = Color::Red;
    badge_fg = Color::White;
  } else if (snap.state == core::RunState::finished &&
             snap.finish_reason == core::FinishReason::objective_complete) {
    badge_text = "CLEARED";
    badge_bg = Color::Green;
    badge_fg = Color::Black;
  } else if (snap.state == core::RunState::finished) {
    badge_text = "FINISHED";
    badge_bg = Color::Blue;
    badge_fg = Color::White;
  } else if (snap.state == core::RunState::playing && snap.turn_in_flight) {
    badge_text = "THINKING";
    badge_bg = Color::Cyan;
    badge_fg = Color::Black;
  } else if (snap.state == core::RunState::playing) {
    badge_text = "PLAYING";
    badge_bg = Color::GreenLight;
    badge_fg = Color::Black;
  } else if (snap.state == core::RunState::paused) {
    badge_text = "PAUSED";
    badge_bg = Color::Yellow;
    badge_fg = Color::Black;
  }

  Elements lines;
  lines.push_back(hbox({
      text(" pig-pen ") | bold | color(Color::CyanLight),
      text("│ ") | dim,
      text("model: ") | dim,
      text(session_->config().model) | bold,
      text("  seed: ") | dim,
      text(std::to_string(world.seed())),
      text("  turn: ") | dim,
      text(std::to_string(snap.turns_used) + "/" +
           std::to_string(snap.turn_budget)),
      text("  score: ") | dim,
      text(format_signed_int(score)) | bold | color(score_color(score)),
      filler(),
      text(" " + badge_text + " ") | bold | bgcolor(badge_bg) | color(badge_fg),
  }));

  if (snap.state == core::RunState::finished && !quitting_) {
    const std::string reason =
        snap.finish_reason
            ? std::string{core::finish_reason_name(*snap.finish_reason)}
            : "finished";
    const Color banner_color =
        snap.finish_reason == core::FinishReason::error
            ? Color::RedLight
            : (snap.finish_reason == core::FinishReason::objective_complete
                   ? Color::GreenLight
                   : Color::CyanLight);
    lines.push_back(text(" Run finished (" + reason + ") — final score: " +
                         format_signed_int(score) + " — press q to quit") |
                    bold | color(banner_color));
    lines.push_back(text(" Log: " + session_->metrics_path().string()) | dim);
  }
  if (!session_->metrics_error().empty()) {
    lines.push_back(text(" Metrics error: " + session_->metrics_error()) |
                    bold | color(Color::RedLight));
  }

  return vbox(std::move(lines));
}

ftxui::Element TuiApp::render_world_pane() const {
  using namespace ftxui;

  const auto &world = session_->world();
  const auto anim_pos = animation_.blob_position();
  const world::Position blob_pos{
      .x = std::clamp(static_cast<int>(std::lround(anim_pos.x)), 0,
                      world::World::width - 1),
      .y = std::clamp(static_cast<int>(std::lround(anim_pos.y)), 0,
                      world::World::height - 1),
  };
  const auto effect = animation_.active_effect();

  Elements rows;
  rows.push_back(text(" World (10x10)") | bold | color(Color::White));
  rows.push_back(separator());

  for (int y = world::World::height - 1; y >= 0; --y) {
    Elements row_cells;
    row_cells.push_back(text(" " + std::to_string(y) + " ") |
                        color(Color::GrayLight));
    for (int x = 0; x < world::World::width; ++x) {
      const world::Position cell{.x = x, .y = y};
      const bool is_blob = (cell == blob_pos);
      const bool observed = world.is_observed(cell);
      const bool on_ray = effect && is_on_look_ray(cell, *effect);
      const bool on_eat = effect && effect->kind == core::ToolKind::eat &&
                          cell == effect->origin;

      char symbol = '.';
      Color fg = observed ? Color::GrayLight : Color::GrayDark;
      bool is_bold = false;

      if (is_blob) {
        symbol = '@';
        fg = Color::CyanLight;
        is_bold = true;
      } else if (const auto item = world.item_at(cell)) {
        symbol = item_symbol(*item);
        fg = item_color(*item);
        is_bold = observed && (*item == world::ItemType::truffle);
      }

      auto cell_el = text(std::string{" "} + symbol) | color(fg);
      if (is_bold) {
        cell_el = std::move(cell_el) | bold;
      }

      if (on_eat) {
        cell_el = std::move(cell_el) | bgcolor(Color::Yellow) |
                  color(Color::Black) | bold;
      } else if (on_ray) {
        cell_el = std::move(cell_el) | bgcolor(Color::Blue);
        if (symbol == '.') {
          cell_el = std::move(cell_el) | color(Color::CyanLight);
        }
      } else if (observed) {
        cell_el = std::move(cell_el) | bgcolor(Color::RGB(30, 38, 48));
      } else if (!is_blob) {
        cell_el = std::move(cell_el) | dim;
      }

      row_cells.push_back(std::move(cell_el));
    }
    rows.push_back(hbox(std::move(row_cells)));
  }

  Elements x_axis;
  x_axis.push_back(text("   "));
  for (int x = 0; x < world::World::width; ++x) {
    x_axis.push_back(text(" " + std::to_string(x)) | color(Color::GrayLight));
  }
  rows.push_back(hbox(std::move(x_axis)));

  rows.push_back(separator());
  rows.push_back(hbox({
      text(" "),
      text("b") | color(Color::MagentaLight),
      text(":+1  ") | dim,
      text("a") | color(Color::RedLight),
      text(":+3  ") | dim,
      text("T") | bold | color(Color::YellowLight),
      text(":+10  ") | dim,
      text("x") | color(Color::GreenLight),
      text(":-5") | dim,
  }));

  const auto real_pos = world.position();
  const auto underfoot = world.item_at(real_pos);
  const std::string underfoot_str =
      underfoot ? (std::string{world::item_name(*underfoot)} + " (" +
                   format_signed_int(world::item_reward(*underfoot)) + ")")
                : "empty";
  rows.push_back(text(" Pos: (" + std::to_string(real_pos.x) + "," +
                      std::to_string(real_pos.y) + ")  Obs: " +
                      std::to_string(count_observed_cells(world)) + "/100"));
  rows.push_back(text(" Here: " + underfoot_str) | color(Color::GrayLight));

  if (!session_->tool_activities().empty()) {
    const auto summary =
        summarize_tool_activity(session_->tool_activities().back());
    rows.push_back(hbox({
        text(" Last: ") | dim,
        text(summary.action + " -> " + summary.detail) |
            color(summary.ok ? Color::GreenLight : Color::RedLight),
    }));
  } else {
    rows.push_back(text(" Last: (none)") | dim);
  }

  return vbox(std::move(rows));
}

ftxui::Element TuiApp::render_right_pane() const {
  using namespace ftxui;

  const auto tab_badge = [this](const TuiTab tab, const std::string &label) {
    auto el = text(" " + label + " ");
    if (active_tab_ == tab) {
      return std::move(el) | bold | underlined | color(Color::CyanLight);
    }
    return std::move(el) | dim;
  };

  Elements header_items{
      tab_badge(TuiTab::transcript, "[1] Transcript"), text("│") | dim,
      tab_badge(TuiTab::event_log, "[2] Event Log"),   text("│") | dim,
      tab_badge(TuiTab::stats, "[3] Stats"),           filler(),
  };

  if (active_tab_ == TuiTab::transcript) {
    header_items.push_back(
        text(transcript_follow_ ? "[LIVE] " : "[SCROLL] ") |
        color(transcript_follow_ ? Color::GreenLight : Color::YellowLight));
  } else if (active_tab_ == TuiTab::event_log) {
    header_items.push_back(
        text(event_follow_ ? "[LIVE] " : "[SCROLL] ") |
        color(event_follow_ ? Color::GreenLight : Color::YellowLight));
  }

  Element content;
  switch (active_tab_) {
  case TuiTab::transcript:
    content = render_transcript_tab();
    break;
  case TuiTab::event_log:
    content = render_event_log_tab();
    break;
  case TuiTab::stats:
    content = render_stats_tab();
    break;
  }

  return vbox({
      hbox(std::move(header_items)),
      separator(),
      std::move(content) | flex,
  });
}

ftxui::Element TuiApp::render_transcript_tab() const {
  using namespace ftxui;

  const auto &transcript = session_->runner().transcript();
  const auto &activities = session_->tool_activities();
  const auto snap = session_->runner().snapshot();

  std::set<std::uint32_t> turns;
  for (const auto &entry : transcript) {
    turns.insert(entry.turn);
  }
  for (const auto &activity : activities) {
    turns.insert(static_cast<std::uint32_t>(activity.turn));
  }

  Elements rows;
  if (turns.empty()) {
    rows.push_back(text(" Waiting for first turn...") | dim);
  } else {
    for (const std::uint32_t turn : turns) {
      if (turn > 0U) {
        rows.push_back(hbox({
            text(" ── Turn " + std::to_string(turn) + " ") | bold |
                color(Color::CyanLight),
            separatorLight() | flex | dim,
        }));
      }

      for (const auto &entry : transcript) {
        if (entry.turn == turn &&
            entry.role == core::TranscriptRole::guidance) {
          rows.push_back(hbox({
              text("  Guide: ") | bold | color(Color::YellowLight),
              paragraph(entry.text) | color(Color::YellowLight),
          }));
        }
      }

      std::size_t turn_tool_count = 0U;
      for (const auto &activity : activities) {
        if (activity.turn != turn) {
          continue;
        }
        ++turn_tool_count;
        const auto summary = summarize_tool_activity(activity);
        rows.push_back(hbox({
            text(summary.ok ? "  [ok]   " : "  [fail] ") | bold |
                color(summary.ok ? Color::GreenLight : Color::RedLight),
            text(summary.action) | bold,
            text(" -> ") | dim,
            text(summary.detail) |
                color(summary.ok ? Color::White : Color::RedLight),
        }));
      }

      const bool turn_completed =
          turn > 0U && turn <= snap.turns_used &&
          !(snap.turn_in_flight && turn == snap.turns_used + 1U);
      if (turn_completed && turn_tool_count == 0U) {
        rows.push_back(text("  ! Zero decoded world-tool calls this turn") |
                       bold | color(Color::YellowLight));
      }

      for (const auto &entry : transcript) {
        if (entry.turn != turn) {
          continue;
        }
        if (entry.role == core::TranscriptRole::assistant) {
          if (!entry.text.empty()) {
            rows.push_back(hbox({
                text("  "),
                paragraph(entry.text) | color(Color::White),
            }));
          } else if (snap.turn_in_flight && turn == snap.turns_used + 1U) {
            rows.push_back(text("  (thinking...)") | dim);
          }
        } else if (entry.role == core::TranscriptRole::error) {
          rows.push_back(hbox({
              text("  Error: ") | bold | color(Color::RedLight),
              paragraph(entry.text) | color(Color::RedLight),
          }));
        }
      }
      rows.push_back(text(""));
    }
  }

  last_transcript_row_count_ = static_cast<int>(rows.size());
  if (!rows.empty()) {
    const int last_index = static_cast<int>(rows.size()) - 1;
    const int focus_index = transcript_follow_
                                ? last_index
                                : std::clamp(transcript_scroll_, 0, last_index);
    rows[static_cast<std::size_t>(focus_index)] =
        std::move(rows[static_cast<std::size_t>(focus_index)]) | focus;
  }

  return vbox(std::move(rows)) | vscroll_indicator | yframe | flex;
}

ftxui::Element TuiApp::render_event_log_tab() const {
  using namespace ftxui;

  if (session_->tool_activities().empty()) {
    return vbox({text(" No decoded tool events yet.") | dim}) | flex;
  }

  Elements rows;
  for (const auto &activity : session_->tool_activities()) {
    const std::string header =
        " #" + std::to_string(activity.tick) +
        " turn=" + std::to_string(activity.turn) + " " +
        std::string{core::tool_kind_name(activity.kind)} + " (" +
        std::to_string(activity.before.x) + "," +
        std::to_string(activity.before.y) + ")->(" +
        std::to_string(activity.after.x) + "," +
        std::to_string(activity.after.y) + ")";
    rows.push_back(hbox({
        text(header) | bold |
            color(activity.succeeded() ? Color::GreenLight : Color::RedLight),
        text("  [" + std::string{core::tool_outcome_name(activity.outcome)} +
             "]") |
            dim,
    }));
    rows.push_back(text("   args:   " + activity.arguments_json) |
                   color(Color::GrayLight));
    rows.push_back(text("   result: " + activity.result_json) |
                   color(Color::GrayLight));
  }

  last_event_row_count_ = static_cast<int>(rows.size());
  if (!rows.empty()) {
    const int last_index = static_cast<int>(rows.size()) - 1;
    const int focus_index =
        event_follow_ ? last_index : std::clamp(event_scroll_, 0, last_index);
    rows[static_cast<std::size_t>(focus_index)] =
        std::move(rows[static_cast<std::size_t>(focus_index)]) | focus;
  }

  return vbox(std::move(rows)) | vscroll_indicator | yframe | flex;
}

ftxui::Element TuiApp::render_stats_tab() const {
  using namespace ftxui;

  const auto &world = session_->world();
  const auto &config = session_->config();
  const auto snap = session_->runner().snapshot();
  const float progress = snap.turn_budget > 0U
                             ? static_cast<float>(snap.turns_used) /
                                   static_cast<float>(snap.turn_budget)
                             : 0.0F;

  std::size_t look_count = 0U;
  std::size_t move_count = 0U;
  std::size_t eat_count = 0U;
  std::size_t eat_ok = 0U;
  std::size_t eat_fail = 0U;
  for (const auto &activity : session_->tool_activities()) {
    switch (activity.kind) {
    case core::ToolKind::look:
      ++look_count;
      break;
    case core::ToolKind::move:
      ++move_count;
      break;
    case core::ToolKind::eat:
      ++eat_count;
      if (activity.succeeded()) {
        ++eat_ok;
      } else {
        ++eat_fail;
      }
      break;
    }
  }

  const std::string status_str =
      snap.finish_reason
          ? std::string{core::finish_reason_name(*snap.finish_reason)}
          : std::string{core::run_state_name(snap.state)};
  const std::string latency_str =
      snap.last_turn_latency.count() > 0
          ? (std::to_string(snap.last_turn_latency.count()) + " ms")
          : "--";

  Elements rows;
  rows.push_back(text(" Run Stats") | bold | color(Color::CyanLight));
  rows.push_back(hbox({
      text(" Score: ") | dim,
      text(format_signed_int(world.score())) | bold |
          color(score_color(world.score())),
      text("   Turns: " + std::to_string(snap.turns_used) + "/" +
           std::to_string(snap.turn_budget) + " "),
      gauge(std::clamp(progress, 0.0F, 1.0F)) | size(WIDTH, EQUAL, 16) |
          color(Color::CyanLight),
      text("   Latency: " + latency_str + "   Status: " + status_str),
  }));
  rows.push_back(text(
      " Eaten: berry=" +
      std::to_string(world.eaten_count(world::ItemType::berry)) + "  apple=" +
      std::to_string(world.eaten_count(world::ItemType::apple)) + "  truffle=" +
      std::to_string(world.eaten_count(world::ItemType::truffle)) +
      "  toadstool=" +
      std::to_string(world.eaten_count(world::ItemType::toadstool))));
  rows.push_back(text(" Tools: look=" + std::to_string(look_count) +
                      "  move=" + std::to_string(move_count) +
                      "  eat=" + std::to_string(eat_count) +
                      " (ok=" + std::to_string(eat_ok) +
                      " fail=" + std::to_string(eat_fail) + ")"));
  rows.push_back(text(" Log:   " + session_->metrics_path().string()) | dim);
  rows.push_back(
      text(
          " Pump:  cb=" + std::to_string(last_pump_stats_.callbacks_delivered) +
          " rem=" + std::to_string(last_pump_stats_.events_remaining) +
          "  Anim queue: " + std::to_string(animation_.queued_action_count()) +
          "  Speed: " + std::string{anim_speed_labels[anim_speed_index_]}) |
      dim);

  rows.push_back(separator());
  rows.push_back(text(" Run Config (CLI)") | bold | color(Color::CyanLight));
  rows.push_back(text(" Base URL:  " + config.base_url));
  rows.push_back(text(" Model:     " + config.model));
  rows.push_back(
      text(" Seed:      " + std::to_string(config.seed) +
           "   Turns: " + std::to_string(config.turn_budget) +
           "   Max rounds: " + std::to_string(config.max_tool_rounds) +
           "   Max tokens: " + std::to_string(config.max_output_tokens)));
  rows.push_back(text(
      " Sampling:  temp=" + format_double_compact(config.temperature) +
      "  top_p=" +
      (config.top_p ? format_double_compact(*config.top_p) : "unset") +
      "  seed=" +
      (config.sampling_seed ? std::to_string(*config.sampling_seed) : "unset") +
      "  reasoning=" +
      std::string{core::reasoning_mode_name(config.reasoning_mode)}));

  std::string flags;
  if (!config.known_item_values) {
    flags += "hidden-values ";
  }
  if (!config.reward_feedback) {
    flags += "no-reward-feedback ";
  }
  if (config.opaque_look) {
    flags += "opaque-look ";
  }
  rows.push_back(text(" Flags:     " + (flags.empty() ? "default" : flags)));

  last_stats_row_count_ = static_cast<int>(rows.size());
  if (!rows.empty()) {
    const int last_index = static_cast<int>(rows.size()) - 1;
    const int clamped = std::clamp(stats_scroll_, 0, last_index);
    rows[static_cast<std::size_t>(clamped)] =
        std::move(rows[static_cast<std::size_t>(clamped)]) | focus;
  }

  return vbox(std::move(rows)) | vscroll_indicator | yframe | flex;
}

ftxui::Element TuiApp::render_footer() const {
  using namespace ftxui;

  if (guidance_open_) {
    return hbox({
        text(" Guide: ") | bold | color(Color::YellowLight),
        guidance_input_->Render() | flex,
        text("  [Enter] send  [Esc] cancel ") | dim,
    });
  }

  const auto snap = session_->runner().snapshot();
  if (snap.state == core::RunState::finished) {
    return hbox({
        text(" [q] quit  [1-3/Tab] views  [j/k/PgUp/PgDn/G] scroll  [+/-] "
             "speed:") |
            dim,
        text(" " + std::string{anim_speed_labels[anim_speed_index_]}) |
            color(Color::CyanLight),
        filler(),
    });
  }

  std::size_t pending_guidance = 0U;
  for (const auto &entry : session_->runner().guidance()) {
    if (entry.status == core::GuidanceStatus::pending) {
      ++pending_guidance;
    }
  }

  Elements items{
      text(" [Space] play/pause  [s] stop  [g] guide  [+/-] speed:") | dim,
      text(" " + std::string{anim_speed_labels[anim_speed_index_]}) |
          color(Color::CyanLight),
      text("  [1-3/Tab] views  [j/k] scroll  [q] quit") | dim,
      filler(),
  };
  if (pending_guidance > 0U) {
    items.push_back(
        text(" queued guidance: " + std::to_string(pending_guidance) + " ") |
        bold | color(Color::YellowLight));
  }

  return hbox(std::move(items));
}

} // namespace pigpen::ui
