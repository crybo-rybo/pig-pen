/// @file tui_app.cpp
/// @brief Implements the FTXUI terminal user interface for Pig Pen.
#include "ui/tui_app.hpp"

#include "agent/prompt_file.hpp"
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
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pigpen::ui {
namespace {

constexpr double quit_grace_seconds = 5.0;
constexpr std::array<float, 5> anim_speed_values{0.5F, 1.0F, 2.0F, 4.0F, 8.0F};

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
  if (value > 0) {
    return "+" + std::to_string(value);
  }
  return std::to_string(value);
}

template <typename Target>
[[nodiscard]] std::expected<Target, std::string>
parse_uint_field(const std::string_view raw, const std::string_view label,
                 const std::uint64_t minimum, const std::uint64_t maximum) {
  const auto trimmed = trim_ascii(raw);
  if (trimmed.empty()) {
    return std::unexpected(std::string{label} + " is required");
  }
  std::uint64_t number{};
  const auto *const end = trimmed.data() + trimmed.size();
  const auto [last, error] = std::from_chars(trimmed.data(), end, number);
  if (error != std::errc{} || last != end || number < minimum ||
      number > maximum) {
    return std::unexpected(std::string{label} + " must be in " +
                           std::to_string(minimum) + ".." +
                           std::to_string(maximum));
  }
  return static_cast<Target>(number);
}

[[nodiscard]] std::expected<double, std::string>
parse_double_field(const std::string_view raw, const std::string_view label,
                   const double minimum, const double maximum,
                   const std::string_view range_label) {
  const auto trimmed = trim_ascii(raw);
  if (trimmed.empty()) {
    return std::unexpected(std::string{label} + " is required");
  }
  double number{};
  const auto *const end = trimmed.data() + trimmed.size();
  const auto [last, error] = std::from_chars(trimmed.data(), end, number);
  if (error != std::errc{} || last != end || !std::isfinite(number) ||
      number < minimum || number > maximum) {
    return std::unexpected(std::string{label} + " must be in " +
                           std::string{range_label});
  }
  return number;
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

[[nodiscard]] ftxui::InputOption
make_single_line_input(std::string &storage, std::string placeholder,
                       std::function<void()> on_change) {
  ftxui::InputOption option;
  option.content = &storage;
  option.placeholder = std::move(placeholder);
  option.multiline = false;
  option.on_change = std::move(on_change);
  return option;
}

[[nodiscard]] ftxui::Element labeled_row(const std::string_view label,
                                         ftxui::Element control) {
  using namespace ftxui;
  return hbox({
      text(std::string{label}) | size(WIDTH, EQUAL, 19) |
          color(Color::GrayLight),
      std::move(control) | flex,
  });
}

} // namespace

TuiApp::TuiApp(const core::CliOptions &options,
               const bool auto_start_if_model_set)
    : preview_world_(options.config.seed),
      log_directory_(options.log_directory),
      prompt_variant_(options.prompt_variant),
      pending_initial_input_(options.user_input),
      initial_prompt_file_(options.prompt_file) {
  if (options.prompt_file) {
    initial_loaded_prompts_ = options.config.prompts;
  }
  populate_form_from_options(options);
  applied_form_ = form_;
  animation_.reset(preview_world_.position());
  animation_.set_speed(
      anim_speed_values[static_cast<std::size_t>(anim_speed_index_)]);
  build_components();

  if (auto_start_if_model_set && !trim_ascii(form_.model).empty()) {
    static_cast<void>(reset_session(true));
  }
}

void TuiApp::populate_form_from_options(const core::CliOptions &options) {
  populate_form_from_config(options.config, options.prompt_file);
}

void TuiApp::populate_form_from_config(
    const core::Config &config,
    const std::optional<std::filesystem::path> &file) {
  form_.base_url = config.base_url;
  form_.model = config.model;
  form_.seed = std::to_string(config.seed);
  form_.turn_budget = std::to_string(config.turn_budget);
  form_.max_tool_rounds = std::to_string(config.max_tool_rounds);
  form_.max_output_tokens = std::to_string(config.max_output_tokens);
  form_.temperature = format_double_compact(config.temperature);
  form_.top_p = config.top_p ? format_double_compact(*config.top_p) : "";
  form_.reasoning_mode_index =
      config.reasoning_mode == core::ReasoningMode::provider_default ? 1 : 0;
  form_.sampling_seed =
      config.sampling_seed ? std::to_string(*config.sampling_seed) : "";
  form_.prompt_file = file ? file->string() : "";
  form_.hidden_values = !config.known_item_values;
  form_.no_reward_feedback = !config.reward_feedback;
  form_.opaque_look = config.opaque_look;
  sync_preset_from_flags();
}

void TuiApp::build_components() {
  const auto on_field_change = [this] {
    refresh_dirty_state();
    refresh_preview_world();
    dirty_frame_ = true;
  };

  idle_focus_ = ftxui::Renderer([] { return ftxui::emptyElement(); });

  {
    ftxui::InputOption opt;
    opt.content = &guidance_text_;
    opt.placeholder = "Type guidance for the next turn...";
    opt.multiline = false;
    opt.on_enter = [this] { submit_guidance(); };
    opt.on_change = [this] { dirty_frame_ = true; };
    guidance_input_ = ftxui::Input(opt);
  }

  base_url_input_ = ftxui::Input(make_single_line_input(
      form_.base_url, "http://127.0.0.1:11434/v1", on_field_change));
  model_input_ = ftxui::Input(make_single_line_input(
      form_.model, "model identifier (required)", on_field_change));
  seed_input_ =
      ftxui::Input(make_single_line_input(form_.seed, "0", on_field_change));
  turns_input_ = ftxui::Input(
      make_single_line_input(form_.turn_budget, "20", on_field_change));
  max_tool_rounds_input_ = ftxui::Input(
      make_single_line_input(form_.max_tool_rounds, "5", on_field_change));
  max_output_tokens_input_ = ftxui::Input(
      make_single_line_input(form_.max_output_tokens, "2048", on_field_change));
  temperature_input_ = ftxui::Input(
      make_single_line_input(form_.temperature, "0.0", on_field_change));
  top_p_input_ = ftxui::Input(
      make_single_line_input(form_.top_p, "(unset)", on_field_change));
  sampling_seed_input_ = ftxui::Input(
      make_single_line_input(form_.sampling_seed, "(unset)", on_field_change));
  prompt_file_input_ = ftxui::Input(
      make_single_line_input(form_.prompt_file, "(built-in)", on_field_change));

  settings_text_inputs_ = {
      base_url_input_,    model_input_,           seed_input_,
      turns_input_,       max_tool_rounds_input_, max_output_tokens_input_,
      temperature_input_, top_p_input_,           sampling_seed_input_,
      prompt_file_input_,
  };

  {
    auto opt = ftxui::MenuOption::Toggle();
    opt.on_change = [this] {
      refresh_dirty_state();
      dirty_frame_ = true;
    };
    reasoning_toggle_ =
        ftxui::Menu(&reasoning_entries_, &form_.reasoning_mode_index, opt);
  }

  {
    auto opt = ftxui::MenuOption::Toggle();
    opt.on_change = [this] {
      apply_preset_to_flags(scenario_preset_index_);
      refresh_dirty_state();
      dirty_frame_ = true;
    };
    scenario_toggle_ =
        ftxui::Menu(&scenario_entries_, &scenario_preset_index_, opt);
  }

  const auto on_flag_change = [this] {
    sync_preset_from_flags();
    refresh_dirty_state();
    dirty_frame_ = true;
  };
  {
    auto opt = ftxui::CheckboxOption::Simple();
    opt.label = "Hidden values (--hidden-values)";
    opt.checked = &form_.hidden_values;
    opt.on_change = on_flag_change;
    hidden_values_checkbox_ = ftxui::Checkbox(opt);
  }
  {
    auto opt = ftxui::CheckboxOption::Simple();
    opt.label = "No reward feedback (--no-reward-feedback)";
    opt.checked = &form_.no_reward_feedback;
    opt.on_change = on_flag_change;
    no_reward_checkbox_ = ftxui::Checkbox(opt);
  }
  {
    auto opt = ftxui::CheckboxOption::Simple();
    opt.label = "Opaque look (--opaque-look)";
    opt.checked = &form_.opaque_look;
    opt.on_change = on_flag_change;
    opaque_look_checkbox_ = ftxui::Checkbox(opt);
  }

  {
    auto opt = ftxui::MenuOption::Toggle();
    opt.on_change = [this] {
      const auto clamped = std::clamp(
          anim_speed_index_, 0, static_cast<int>(anim_speed_values.size()) - 1);
      animation_.set_speed(
          anim_speed_values[static_cast<std::size_t>(clamped)]);
      dirty_frame_ = true;
    };
    anim_speed_toggle_ = ftxui::Menu(&speed_entries_, &anim_speed_index_, opt);
  }

  {
    auto opt = ftxui::ButtonOption::Ascii();
    opt.label = "Apply & Reset";
    opt.on_click = [this] {
      if (reset_session(false)) {
        focus_layer_ = 0;
      }
    };
    apply_reset_button_ = ftxui::Button(opt);
  }

  settings_container_ = ftxui::Container::Vertical(
      {
          base_url_input_,
          model_input_,
          seed_input_,
          turns_input_,
          max_tool_rounds_input_,
          max_output_tokens_input_,
          temperature_input_,
          top_p_input_,
          reasoning_toggle_,
          sampling_seed_input_,
          prompt_file_input_,
          scenario_toggle_,
          hidden_values_checkbox_,
          no_reward_checkbox_,
          opaque_look_checkbox_,
          anim_speed_toggle_,
          apply_reset_button_,
      },
      &settings_selected_);

  focus_tab_ = ftxui::Container::Tab(
      {idle_focus_, guidance_input_, settings_container_}, &focus_layer_);

  const auto rendered =
      ftxui::Renderer(focus_tab_, [this] { return render_root(); });

  root_ = ftxui::CatchEvent(rendered, [this](ftxui::Event event) {
    return handle_event(std::move(event));
  });
}

void TuiApp::sync_preset_from_flags() {
  if (!form_.hidden_values && !form_.no_reward_feedback && !form_.opaque_look) {
    scenario_preset_index_ = 0;
  } else if (form_.hidden_values && !form_.no_reward_feedback &&
             !form_.opaque_look) {
    scenario_preset_index_ = 1;
  } else if (!form_.hidden_values && form_.no_reward_feedback &&
             !form_.opaque_look) {
    scenario_preset_index_ = 2;
  } else if (!form_.hidden_values && !form_.no_reward_feedback &&
             form_.opaque_look) {
    scenario_preset_index_ = 3;
  } else if (form_.hidden_values && form_.no_reward_feedback &&
             form_.opaque_look) {
    scenario_preset_index_ = 4;
  } else {
    scenario_preset_index_ = 5;
  }
}

void TuiApp::apply_preset_to_flags(const int preset_index) {
  switch (preset_index) {
  case 0:
    form_.hidden_values = false;
    form_.no_reward_feedback = false;
    form_.opaque_look = false;
    break;
  case 1:
    form_.hidden_values = true;
    form_.no_reward_feedback = false;
    form_.opaque_look = false;
    break;
  case 2:
    form_.hidden_values = false;
    form_.no_reward_feedback = true;
    form_.opaque_look = false;
    break;
  case 3:
    form_.hidden_values = false;
    form_.no_reward_feedback = false;
    form_.opaque_look = true;
    break;
  case 4:
    form_.hidden_values = true;
    form_.no_reward_feedback = true;
    form_.opaque_look = true;
    break;
  default:
    break;
  }
}

void TuiApp::refresh_dirty_state() {
  settings_dirty_ = (form_ != applied_form_);
}

void TuiApp::refresh_preview_world() {
  if (session_) {
    return;
  }
  const auto parsed_seed = parse_uint_field<std::uint64_t>(
      form_.seed, "Seed", 0U, std::numeric_limits<std::uint64_t>::max());
  if (parsed_seed && *parsed_seed != preview_world_.seed()) {
    preview_world_ = world::World{*parsed_seed};
    animation_.reset(preview_world_.position());
  }
}

std::expected<TuiApp::ValidatedSessionSpec, std::string>
TuiApp::validate_form() const {
  ValidatedSessionSpec spec;
  auto &config = spec.config;

  config.base_url = std::string{trim_ascii(form_.base_url)};
  if (config.base_url.empty()) {
    return std::unexpected("Base URL cannot be empty");
  }
  config.model = std::string{trim_ascii(form_.model)};
  if (config.model.empty()) {
    return std::unexpected("Model is required");
  }

  const auto seed = parse_uint_field<std::uint64_t>(
      form_.seed, "Seed", 0U, std::numeric_limits<std::uint64_t>::max());
  if (!seed) {
    return std::unexpected(seed.error());
  }
  config.seed = *seed;

  const auto turns = parse_uint_field<std::uint32_t>(
      form_.turn_budget, "Turn budget", 1U, core::turn_budget_limit);
  if (!turns) {
    return std::unexpected(turns.error());
  }
  config.turn_budget = *turns;

  const auto rounds = parse_uint_field<std::uint32_t>(
      form_.max_tool_rounds, "Max tool rounds", 1U, core::tool_rounds_limit);
  if (!rounds) {
    return std::unexpected(rounds.error());
  }
  config.max_tool_rounds = *rounds;

  const auto max_tokens = parse_uint_field<std::uint32_t>(
      form_.max_output_tokens, "Max output tokens", 1U,
      core::max_output_tokens_limit);
  if (!max_tokens) {
    return std::unexpected(max_tokens.error());
  }
  config.max_output_tokens = *max_tokens;

  const auto temperature = parse_double_field(form_.temperature, "Temperature",
                                              0.0, 2.0, "0.0..2.0");
  if (!temperature) {
    return std::unexpected(temperature.error());
  }
  config.temperature = *temperature;

  if (const auto top_p_trimmed = trim_ascii(form_.top_p);
      !top_p_trimmed.empty()) {
    const auto top_p =
        parse_double_field(top_p_trimmed, "Top-p", 0.0, 1.0, "0.0..1.0");
    if (!top_p) {
      return std::unexpected(top_p.error());
    }
    config.top_p = *top_p;
  }

  config.reasoning_mode = form_.reasoning_mode_index == 1
                              ? core::ReasoningMode::provider_default
                              : core::ReasoningMode::disabled;

  if (const auto sampling_seed_trimmed = trim_ascii(form_.sampling_seed);
      !sampling_seed_trimmed.empty()) {
    const auto sampling_seed = parse_uint_field<std::uint32_t>(
        sampling_seed_trimmed, "Sampling seed", 0U,
        std::numeric_limits<std::uint32_t>::max());
    if (!sampling_seed) {
      return std::unexpected(sampling_seed.error());
    }
    config.sampling_seed = *sampling_seed;
  }

  config.known_item_values = !form_.hidden_values;
  config.reward_feedback = !form_.no_reward_feedback;
  config.opaque_look = form_.opaque_look;

  spec.labels.prompt_variant = prompt_variant_;
  if (const auto prompt_path_trimmed = trim_ascii(form_.prompt_file);
      !prompt_path_trimmed.empty()) {
    const std::filesystem::path prompt_path{prompt_path_trimmed};
    if (initial_loaded_prompts_ && initial_prompt_file_ &&
        *initial_prompt_file_ == prompt_path) {
      config.prompts = *initial_loaded_prompts_;
    } else {
      auto loaded = agent::load_prompt_file(prompt_path);
      if (!loaded) {
        return std::unexpected(std::move(loaded.error()));
      }
      config.prompts = std::move(*loaded);
    }
    spec.labels.prompt_file = prompt_path;
  }

  return spec;
}

bool TuiApp::reset_session(const bool auto_play) {
  auto validated = validate_form();
  if (!validated) {
    inline_error_ = std::move(validated.error());
    dirty_frame_ = true;
    return false;
  }

  auto created = agent::Session::create(validated->config, log_directory_,
                                        validated->labels);
  if (!created) {
    inline_error_ = std::move(created.error());
    dirty_frame_ = true;
    return false;
  }

  // Only replace the existing session once the new one succeeded.
  session_ = std::move(*created);
  animation_.reset(session_->world().position());
  last_pump_stats_ = {};
  inline_error_.clear();
  applied_form_ = form_;
  settings_dirty_ = false;
  transcript_follow_ = true;
  transcript_scroll_ = 0;
  event_follow_ = true;
  event_scroll_ = 0;
  last_activity_count_ = 0;
  last_transcript_count_ = 0;
  last_assistant_length_ = 0;
  last_run_state_ = session_->runner().snapshot().state;
  last_turn_in_flight_ = session_->runner().snapshot().turn_in_flight;

  if (auto_play) {
    if (pending_initial_input_) {
      static_cast<void>(session_->queue_user_input(*pending_initial_input_));
      pending_initial_input_.reset();
    }
    if (!session_->play()) {
      inline_error_ = "Episode could not enter playing state";
    }
  }

  dirty_frame_ = true;
  return true;
}

void TuiApp::adopt_session(std::shared_ptr<agent::Session> session) {
  session_ = std::move(session);
  inline_error_.clear();
  last_pump_stats_ = {};
  transcript_follow_ = true;
  transcript_scroll_ = 0;
  event_follow_ = true;
  event_scroll_ = 0;
  if (session_) {
    populate_form_from_config(session_->config(), initial_prompt_file_);
    applied_form_ = form_;
    settings_dirty_ = false;
    animation_.reset(session_->world().position());
    const auto snap = session_->runner().snapshot();
    last_run_state_ = snap.state;
    last_turn_in_flight_ = snap.turn_in_flight;
    last_activity_count_ = session_->tool_activities().size();
    last_transcript_count_ = session_->runner().transcript().size();
    last_assistant_length_ = 0;
  } else {
    animation_.reset(preview_world_.position());
  }
  dirty_frame_ = true;
}

void TuiApp::toggle_play_pause() {
  if (!session_) {
    static_cast<void>(reset_session(true));
    return;
  }
  const auto snap = session_->runner().snapshot();
  if (snap.state == core::RunState::idle ||
      snap.state == core::RunState::paused) {
    if (pending_initial_input_) {
      static_cast<void>(session_->queue_user_input(*pending_initial_input_));
      pending_initial_input_.reset();
    }
    static_cast<void>(session_->play());
  } else if (snap.state == core::RunState::playing) {
    static_cast<void>(session_->pause());
  }
  dirty_frame_ = true;
}

void TuiApp::stop_episode() {
  if (session_) {
    static_cast<void>(session_->stop());
    dirty_frame_ = true;
  }
}

void TuiApp::reroll_seed() {
  const auto parsed = parse_uint_field<std::uint64_t>(
      form_.seed, "Seed", 0U, std::numeric_limits<std::uint64_t>::max());
  const std::uint64_t next_seed = parsed ? (*parsed + 1U) : 1U;
  form_.seed = std::to_string(next_seed);
  refresh_dirty_state();
  refresh_preview_world();
  if (session_ || !trim_ascii(form_.model).empty()) {
    static_cast<void>(reset_session(false));
  }
  dirty_frame_ = true;
}

void TuiApp::open_guidance() {
  guidance_open_ = true;
  focus_layer_ = 1;
  dirty_frame_ = true;
}

void TuiApp::close_guidance() {
  guidance_open_ = false;
  guidance_text_.clear();
  focus_layer_ = 0;
  dirty_frame_ = true;
}

void TuiApp::submit_guidance() {
  const auto trimmed = trim_ascii(guidance_text_);
  if (!trimmed.empty()) {
    if (session_) {
      static_cast<void>(session_->queue_user_input(std::string{trimmed}));
      inline_error_.clear();
    } else {
      inline_error_ = "No active session — configure a model and press r first";
    }
  }
  close_guidance();
}

void TuiApp::select_tab(const TuiTab tab) {
  active_tab_ = tab;
  if (focus_layer_ == 2 && tab != TuiTab::stats_settings) {
    focus_layer_ = 0;
  }
  dirty_frame_ = true;
}

void TuiApp::cycle_tab(const int delta) {
  const int current = static_cast<int>(active_tab_);
  const int next = (current + delta + 3) % 3;
  select_tab(static_cast<TuiTab>(next));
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
  } else if (active_tab_ == TuiTab::stats_settings) {
    const int max_row = std::max(0, last_stats_row_count_ - 1);
    stats_scroll_ = std::clamp(stats_scroll_ + delta, 0, max_row);
  }
  dirty_frame_ = true;
}

void TuiApp::jump_active_view_to_end() {
  if (active_tab_ == TuiTab::transcript) {
    transcript_follow_ = true;
  } else if (active_tab_ == TuiTab::event_log) {
    event_follow_ = true;
  }
  dirty_frame_ = true;
}

void TuiApp::jump_active_view_to_top() {
  if (active_tab_ == TuiTab::transcript) {
    transcript_follow_ = false;
    transcript_scroll_ = 0;
  } else if (active_tab_ == TuiTab::event_log) {
    event_follow_ = false;
    event_scroll_ = 0;
  } else {
    stats_scroll_ = 0;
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

  if (!session_) {
    ready_to_exit_ = true;
    return;
  }
  const auto snap = session_->runner().snapshot();
  if (snap.state == core::RunState::finished) {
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

  if (session_) {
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
  } else if (quitting_) {
    ready_to_exit_ = true;
    dirty_frame_ = true;
  }

  result.redraw_needed = dirty_frame_;
  dirty_frame_ = false;
  return result;
}

bool TuiApp::is_settings_text_input_focused() const {
  if (focus_layer_ != 2 || active_tab_ != TuiTab::stats_settings) {
    return false;
  }
  const auto active_child = settings_container_->ActiveChild();
  return std::ranges::any_of(
      settings_text_inputs_,
      [&](const ftxui::Component &input) { return input == active_child; });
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

  if (focus_layer_ == 2 && active_tab_ == TuiTab::stats_settings) {
    if (event == ftxui::Event::Escape) {
      focus_layer_ = 0;
      dirty_frame_ = true;
      return true;
    }
    const bool in_text_input = is_settings_text_input_focused();
    if (in_text_input &&
        (event == ftxui::Event::ArrowDown || event == ftxui::Event::ArrowUp)) {
      const int max_index =
          static_cast<int>(settings_container_->ChildCount()) - 1;
      if (event == ftxui::Event::ArrowDown) {
        settings_selected_ = std::min(settings_selected_ + 1, max_index);
      } else {
        settings_selected_ = std::max(settings_selected_ - 1, 0);
      }
      dirty_frame_ = true;
      return true;
    }
    const bool handled = settings_container_->OnEvent(event);
    if (handled) {
      dirty_frame_ = true;
      return true;
    }
    // Never leak printable or hotkey characters when a text input is focused.
    if (in_text_input) {
      if (event.is_character() || event == ftxui::Event::Tab ||
          event == ftxui::Event::TabReverse || event == ftxui::Event::Return ||
          event == ftxui::Event::Backspace || event == ftxui::Event::Delete) {
        return true;
      }
      return false;
    }
    // On non-text settings controls (checkboxes, toggles, buttons), keep
    // Space/Return from triggering global episode controls.
    if (event == ftxui::Event::Character(' ') ||
        event == ftxui::Event::Return) {
      return true;
    }
  }

  // Allow clicking directly into settings controls while browsing Tab 3.
  if (event.is_mouse() && active_tab_ == TuiTab::stats_settings &&
      focus_layer_ == 0) {
    if (settings_container_->OnEvent(event)) {
      focus_layer_ = 2;
      dirty_frame_ = true;
      return true;
    }
  }

  // Global hotkeys (only reachable when no text input is focused).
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
  if (event == ftxui::Event::Character('r')) {
    static_cast<void>(reset_session(false));
    return true;
  }
  if (event == ftxui::Event::Character('n')) {
    reroll_seed();
    return true;
  }
  if (event == ftxui::Event::Character('g')) {
    open_guidance();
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
    select_tab(TuiTab::stats_settings);
    return true;
  }
  if (event == ftxui::Event::Tab) {
    cycle_tab(+1);
    return true;
  }
  if (event == ftxui::Event::TabReverse) {
    cycle_tab(-1);
    return true;
  }

  if (active_tab_ == TuiTab::stats_settings && focus_layer_ == 0 &&
      (event == ftxui::Event::Character('e') ||
       event == ftxui::Event::Return)) {
    focus_layer_ = 2;
    dirty_frame_ = true;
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
    jump_active_view_to_end();
    return true;
  }
  if (event == ftxui::Event::Home) {
    jump_active_view_to_top();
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

  const auto &world = session_ ? session_->world() : preview_world_;
  const std::string model_label =
      session_ ? session_->config().model
               : (trim_ascii(form_.model).empty()
                      ? "(no model)"
                      : std::string{trim_ascii(form_.model)});
  const std::uint32_t turns_used =
      session_ ? session_->runner().snapshot().turns_used : 0U;
  const std::uint32_t turn_budget =
      session_ ? session_->runner().snapshot().turn_budget
               : parse_uint_field<std::uint32_t>(form_.turn_budget, "", 1U,
                                                 core::turn_budget_limit)
                     .value_or(core::Config{}.turn_budget);
  const int score = world.score();

  std::string badge_text = "IDLE";
  Color badge_bg = Color::GrayDark;
  Color badge_fg = Color::White;

  if (quitting_) {
    badge_text = "STOPPING";
    badge_bg = Color::Yellow;
    badge_fg = Color::Black;
  } else if (session_) {
    const auto snap = session_->runner().snapshot();
    if (!session_->metrics_error().empty() ||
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
  }

  auto top_line = hbox({
      text(" pig-pen ") | bold | color(Color::CyanLight),
      text("│ ") | dim,
      text("model: ") | dim,
      text(model_label) | bold,
      text("  seed: ") | dim,
      text(std::to_string(world.seed())),
      text("  turn: ") | dim,
      text(std::to_string(turns_used) + "/" + std::to_string(turn_budget)),
      text("  score: ") | dim,
      text(format_signed_int(score)) | bold | color(score_color(score)),
      filler(),
      text(" " + badge_text + " ") | bold | bgcolor(badge_bg) | color(badge_fg),
  });

  Elements lines;
  lines.push_back(std::move(top_line));

  if (settings_dirty_) {
    lines.push_back(text(" Settings changed — press r to reset and apply.") |
                    bold | color(Color::YellowLight));
  }
  if (!inline_error_.empty()) {
    lines.push_back(text(" Error: " + inline_error_) | bold |
                    color(Color::RedLight));
  } else if (session_ && !session_->metrics_error().empty()) {
    lines.push_back(text(" Metrics error: " + session_->metrics_error()) |
                    bold | color(Color::RedLight));
  }

  return vbox(std::move(lines));
}

ftxui::Element TuiApp::render_world_pane() const {
  using namespace ftxui;

  const auto &world = session_ ? session_->world() : preview_world_;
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

  // X-axis labels aligned directly beneath each column (0..9).
  {
    Elements x_axis;
    x_axis.push_back(text("   "));
    for (int x = 0; x < world::World::width; ++x) {
      x_axis.push_back(text(" " + std::to_string(x)) | color(Color::GrayLight));
    }
    rows.push_back(hbox(std::move(x_axis)));
  }

  rows.push_back(separator());

  // Legend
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

  if (session_ && !session_->tool_activities().empty()) {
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
      tab_badge(TuiTab::transcript, "[1] Transcript"),
      text("│") | dim,
      tab_badge(TuiTab::event_log, "[2] Event Log"),
      text("│") | dim,
      tab_badge(TuiTab::stats_settings, "[3] Stats & Settings"),
      filler(),
  };

  if (active_tab_ == TuiTab::transcript) {
    header_items.push_back(
        text(transcript_follow_ ? "[LIVE] " : "[SCROLL] ") |
        color(transcript_follow_ ? Color::GreenLight : Color::YellowLight));
  } else if (active_tab_ == TuiTab::event_log) {
    header_items.push_back(
        text(event_follow_ ? "[LIVE] " : "[SCROLL] ") |
        color(event_follow_ ? Color::GreenLight : Color::YellowLight));
  } else if (focus_layer_ == 2) {
    header_items.push_back(text("[EDITING] ") | bold |
                           color(Color::YellowLight));
  }

  Element content;
  switch (active_tab_) {
  case TuiTab::transcript:
    content = render_transcript_tab();
    break;
  case TuiTab::event_log:
    content = render_event_log_tab();
    break;
  case TuiTab::stats_settings:
    content = render_stats_settings_tab();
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

  if (!session_) {
    return vbox({
               text(" No active session.") | bold,
               text(" Press 3 to open Stats & Settings, press e or Enter to "
                    "configure a model,") |
                   dim,
               text(" then press Esc and r to create a session (or Space to "
                    "play).") |
                   dim,
           }) |
           flex;
  }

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
    rows.push_back(text(" Ready. Press Space to start playing.") | dim);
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
          turn > 0U && (turn <= snap.turns_used &&
                        !(snap.turn_in_flight && turn == snap.turns_used + 1U));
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

  if (!session_ || session_->tool_activities().empty()) {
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

ftxui::Element TuiApp::render_stats_settings_tab() const {
  using namespace ftxui;

  // Live Stats section.
  Elements stats_rows;
  stats_rows.push_back(text(" Live Stats") | bold | color(Color::CyanLight));

  if (session_) {
    const auto &world = session_->world();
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

    const std::string finish_str =
        snap.finish_reason
            ? std::string{core::finish_reason_name(*snap.finish_reason)}
            : std::string{core::run_state_name(snap.state)};
    const std::string latency_str =
        snap.last_turn_latency.count() > 0
            ? (std::to_string(snap.last_turn_latency.count()) + " ms")
            : "--";

    stats_rows.push_back(hbox({
        text(" Score: ") | dim,
        text(format_signed_int(world.score())) | bold |
            color(score_color(world.score())),
        text("   Turns: " + std::to_string(snap.turns_used) + "/" +
             std::to_string(snap.turn_budget) + " "),
        gauge(std::clamp(progress, 0.0F, 1.0F)) | size(WIDTH, EQUAL, 16) |
            color(Color::CyanLight),
        text("   Latency: " + latency_str + "   Status: " + finish_str),
    }));
    stats_rows.push_back(text(
        " Eaten: berry=" +
        std::to_string(world.eaten_count(world::ItemType::berry)) +
        "  apple=" + std::to_string(world.eaten_count(world::ItemType::apple)) +
        "  truffle=" +
        std::to_string(world.eaten_count(world::ItemType::truffle)) +
        "  toadstool=" +
        std::to_string(world.eaten_count(world::ItemType::toadstool))));
    stats_rows.push_back(text(" Tools: look=" + std::to_string(look_count) +
                              "  move=" + std::to_string(move_count) +
                              "  eat=" + std::to_string(eat_count) +
                              " (ok=" + std::to_string(eat_ok) +
                              " fail=" + std::to_string(eat_fail) + ")"));
    stats_rows.push_back(text(" Log: " + session_->metrics_path().string()) |
                         dim);
    stats_rows.push_back(
        text(" Pump: cb=" +
             std::to_string(last_pump_stats_.callbacks_delivered) +
             " rem=" + std::to_string(last_pump_stats_.events_remaining) +
             "  Anim queue: " +
             std::to_string(animation_.queued_action_count()) + "  Speed: " +
             speed_entries_[static_cast<std::size_t>(
                 std::clamp(anim_speed_index_, 0,
                            static_cast<int>(speed_entries_.size()) - 1))]) |
        dim);
  } else {
    stats_rows.push_back(
        text(" No active session — configure settings below and press r.") |
        dim);
  }

  // Interactive Settings section.
  Elements form_rows;
  form_rows.push_back(hbox({
      text(" Settings ") | bold | color(Color::CyanLight),
      text(focus_layer_ == 2 ? "(Esc to leave, Tab/Arrows to navigate)"
                             : "(Press e or Enter to edit)") |
          dim,
  }));
  form_rows.push_back(labeled_row(" Base URL:", base_url_input_->Render()));
  form_rows.push_back(labeled_row(" Model:", model_input_->Render()));
  form_rows.push_back(labeled_row(" Seed:", seed_input_->Render()));
  form_rows.push_back(labeled_row(" Turn budget:", turns_input_->Render()));
  form_rows.push_back(
      labeled_row(" Max tool rounds:", max_tool_rounds_input_->Render()));
  form_rows.push_back(
      labeled_row(" Max output tokens:", max_output_tokens_input_->Render()));
  form_rows.push_back(
      labeled_row(" Temperature:", temperature_input_->Render()));
  form_rows.push_back(labeled_row(" Top-p:", top_p_input_->Render()));
  form_rows.push_back(
      labeled_row(" Reasoning mode:", reasoning_toggle_->Render()));
  form_rows.push_back(
      labeled_row(" Sampling seed:", sampling_seed_input_->Render()));
  form_rows.push_back(
      labeled_row(" Prompt file:", prompt_file_input_->Render()));
  form_rows.push_back(
      labeled_row(" Scenario preset:", scenario_toggle_->Render()));
  form_rows.push_back(hbox({text(" "), hidden_values_checkbox_->Render()}));
  form_rows.push_back(hbox({text(" "), no_reward_checkbox_->Render()}));
  form_rows.push_back(hbox({text(" "), opaque_look_checkbox_->Render()}));
  form_rows.push_back(
      labeled_row(" Anim speed (live):", anim_speed_toggle_->Render()));
  form_rows.push_back(hbox({text(" "), apply_reset_button_->Render()}));

  Elements all_rows;
  all_rows.reserve(stats_rows.size() + 1U + form_rows.size());
  for (auto &row : stats_rows) {
    all_rows.push_back(std::move(row));
  }
  all_rows.push_back(separator());
  for (auto &row : form_rows) {
    all_rows.push_back(std::move(row));
  }

  last_stats_row_count_ = static_cast<int>(all_rows.size());
  if (focus_layer_ != 2 && !all_rows.empty()) {
    const int last_index = static_cast<int>(all_rows.size()) - 1;
    const int clamped = std::clamp(stats_scroll_, 0, last_index);
    all_rows[static_cast<std::size_t>(clamped)] =
        std::move(all_rows[static_cast<std::size_t>(clamped)]) | focus;
  }

  return vbox(std::move(all_rows)) | vscroll_indicator | yframe | flex;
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

  std::size_t pending_guidance = 0U;
  if (session_) {
    for (const auto &entry : session_->runner().guidance()) {
      if (entry.status == core::GuidanceStatus::pending) {
        ++pending_guidance;
      }
    }
  }

  Elements items{
      text(" [Space] play/pause  [s] stop  [r] reset  [n] reroll  [g] guide  "
           "[1-3/Tab] view  [q] quit") |
          color(Color::GrayLight),
      filler(),
  };
  if (pending_guidance > 0U) {
    items.push_back(text("Queued: " + std::to_string(pending_guidance) + " ") |
                    bold | color(Color::YellowLight));
  }
  return hbox(std::move(items));
}

} // namespace pigpen::ui
