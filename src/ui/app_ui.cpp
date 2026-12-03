/// @file app_ui.cpp
/// @brief Panel drawing and widget state for the Dear ImGui front end.
#include "ui/app_ui.hpp"

#include "agent/prompt_file.hpp"
#include "core/episode_runner.hpp"
#include "ui/tool_format.hpp"
#include "world/world.hpp"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>

namespace pigpen::ui {
namespace {

struct ScenarioPreset final {
  const char *name;
  const char *variant;
  bool known_item_values;
  bool reward_feedback;
  bool opaque_look;
};

constexpr std::array scenario_presets{
    ScenarioPreset{"Default", "default", true, true, false},
    ScenarioPreset{"Hidden values", "hidden-values", false, true, false},
    ScenarioPreset{"No reward feedback", "no-reward-feedback", true, false,
                   false},
    ScenarioPreset{"Opaque look", "opaque-look", true, true, true},
    ScenarioPreset{"Blind learning", "blind-learning", false, false, true},
};

[[nodiscard]] std::string_view trim(const std::string_view value) {
  constexpr std::string_view whitespace{" \t\n\v\f\r"};
  const auto first = value.find_first_not_of(whitespace);
  if (first == std::string_view::npos) {
    return {};
  }
  return value.substr(first, value.find_last_not_of(whitespace) - first + 1);
}

[[nodiscard]] std::string lowercase(std::string value) {
  std::ranges::transform(value, value.begin(), [](const char character) {
    return static_cast<char>(
        std::tolower(static_cast<unsigned char>(character)));
  });
  return value;
}

/// @brief Case-insensitive activity-log filter over tick, turn, tool name,
/// outcome, and the exact argument/result JSON text.
/// @param lowercase_filter Already trimmed and lowercased.
[[nodiscard]] bool matches_filter(const core::ToolActivity &activity,
                                  const std::string_view lowercase_filter) {
  if (lowercase_filter.empty()) {
    return true;
  }
  auto searchable = std::to_string(activity.tick) + " " +
                    std::to_string(activity.turn) + " " +
                    std::string{core::tool_kind_name(activity.kind)} + " " +
                    std::string{core::tool_outcome_name(activity.outcome)} +
                    " " + activity.arguments_json + " " + activity.result_json;
  return lowercase(std::move(searchable)).find(lowercase_filter) !=
         std::string::npos;
}

/// @brief Truncates canonical JSON text with an ellipsis for compact cells.
[[nodiscard]] std::string compact(const std::string_view value,
                                  const std::size_t maximum = 140U) {
  auto text = std::string{value};
  if (text.size() > maximum) {
    text.resize(maximum - 3U);
    text += "...";
  }
  return text;
}

/// @brief Returns the embedded monospace font loaded by main(), or nullptr.
[[nodiscard]] ImFont *mono_font() noexcept {
  const auto &fonts = ImGui::GetIO().Fonts->Fonts;
  return fonts.Size > 1 ? fonts[1] : nullptr;
}

[[nodiscard]] ImU32 item_color(const world::ItemType item) noexcept {
  switch (item) {
  case world::ItemType::berry:
    return IM_COL32(182, 108, 255, 255);
  case world::ItemType::apple:
    return IM_COL32(246, 84, 102, 255);
  case world::ItemType::truffle:
    return IM_COL32(245, 194, 76, 255);
  case world::ItemType::toadstool:
    return IM_COL32(238, 104, 72, 255);
  }
  return IM_COL32(220, 220, 220, 255);
}

/// @brief Draws one item glyph, scaled to the current cell size.
void draw_item(ImDrawList &draw_list, const world::ItemType item,
               const ImVec2 center, const float cell_size) {
  const auto radius = std::max(2.5F, cell_size * 0.13F);
  const auto color = item_color(item);
  switch (item) {
  case world::ItemType::berry:
    draw_list.AddCircleFilled({center.x - radius * 0.55F, center.y},
                              radius * 0.7F, color, 12);
    draw_list.AddCircleFilled({center.x + radius * 0.55F, center.y},
                              radius * 0.7F, color, 12);
    draw_list.AddCircleFilled({center.x, center.y - radius * 0.65F},
                              radius * 0.7F, color, 12);
    break;
  case world::ItemType::apple:
    draw_list.AddCircleFilled(center, radius, color, 18);
    draw_list.AddLine({center.x, center.y - radius},
                      {center.x + radius * 0.25F, center.y - radius * 1.65F},
                      IM_COL32(126, 90, 56, 255),
                      std::max(1.5F, radius * 0.28F));
    draw_list.AddCircleFilled(
        {center.x + radius * 0.55F, center.y - radius * 1.4F}, radius * 0.35F,
        IM_COL32(98, 208, 114, 255), 10);
    break;
  case world::ItemType::truffle:
    draw_list.AddQuadFilled({center.x, center.y - radius * 1.2F},
                            {center.x + radius * 1.15F, center.y},
                            {center.x, center.y + radius * 1.2F},
                            {center.x - radius * 1.15F, center.y}, color);
    draw_list.AddCircle(center, radius * 0.45F, IM_COL32(103, 68, 32, 255), 12,
                        std::max(1.2F, radius * 0.22F));
    break;
  case world::ItemType::toadstool:
    draw_list.AddRectFilled(
        {center.x - radius * 0.25F, center.y},
        {center.x + radius * 0.25F, center.y + radius * 1.2F},
        IM_COL32(232, 222, 192, 255), radius * 0.12F);
    draw_list.AddTriangleFilled(
        {center.x - radius * 1.25F, center.y + radius * 0.1F},
        {center.x + radius * 1.25F, center.y + radius * 0.1F},
        {center.x, center.y - radius * 1.0F}, color);
    break;
  }
}

[[nodiscard]] const char *role_name(const core::TranscriptRole role) noexcept {
  switch (role) {
  case core::TranscriptRole::automatic:
    return "Turn prompt";
  case core::TranscriptRole::guidance:
    return "Human guidance";
  case core::TranscriptRole::assistant:
    return "Model";
  case core::TranscriptRole::error:
    return "Error";
  }
  return "Unknown";
}

[[nodiscard]] ImVec4 role_color(const core::TranscriptRole role) noexcept {
  switch (role) {
  case core::TranscriptRole::automatic:
    return {0.54F, 0.67F, 0.85F, 1.0F};
  case core::TranscriptRole::guidance:
    return {0.78F, 0.64F, 1.0F, 1.0F};
  case core::TranscriptRole::assistant:
    return {0.38F, 0.88F, 0.74F, 1.0F};
  case core::TranscriptRole::error:
    return {1.0F, 0.44F, 0.44F, 1.0F};
  }
  return {1.0F, 1.0F, 1.0F, 1.0F};
}

struct PillColors final {
  ImU32 fill;
  ImU32 border;
  ImVec4 text;
};

[[nodiscard]] PillColors tool_pill_colors(const core::ToolActivity &activity) {
  if (!activity.succeeded()) {
    return {
        .fill = IM_COL32(115, 38, 38, 185),
        .border = IM_COL32(235, 98, 86, 210),
        .text = {1.0F, 0.70F, 0.64F, 1.0F},
    };
  }
  switch (activity.kind) {
  case core::ToolKind::look:
    return {
        .fill = IM_COL32(22, 74, 92, 190),
        .border = IM_COL32(72, 196, 224, 180),
        .text = {0.58F, 0.92F, 1.0F, 1.0F},
    };
  case core::ToolKind::move:
    return {
        .fill = IM_COL32(30, 62, 108, 190),
        .border = IM_COL32(94, 152, 238, 180),
        .text = {0.68F, 0.84F, 1.0F, 1.0F},
    };
  case core::ToolKind::eat:
    if (activity.eaten && world::item_reward(*activity.eaten) < 0) {
      return {
          .fill = IM_COL32(110, 44, 34, 190),
          .border = IM_COL32(238, 104, 72, 200),
          .text = {1.0F, 0.68F, 0.56F, 1.0F},
      };
    }
    return {
        .fill = IM_COL32(34, 82, 58, 190),
        .border = IM_COL32(84, 212, 146, 185),
        .text = {0.58F, 0.96F, 0.74F, 1.0F},
    };
  }
  return {
      .fill = IM_COL32(46, 56, 74, 190),
      .border = IM_COL32(110, 128, 156, 180),
      .text = {0.88F, 0.92F, 0.98F, 1.0F},
  };
}

/// @brief Draws a compact rounded pill with text, returning its pixel width.
float draw_badge(const char *label, const PillColors &colors,
                 const bool pulsing_dot = false,
                 const float pad_y_scale = 0.65F) {
  const auto &style = ImGui::GetStyle();
  const auto text_size = ImGui::CalcTextSize(label);
  const float pad_x = style.FramePadding.x * 0.95F;
  const float pad_y = style.FramePadding.y * pad_y_scale;
  const float dot_space = pulsing_dot ? ImGui::GetFontSize() * 0.75F : 0.0F;
  const ImVec2 size{text_size.x + pad_x * 2.0F + dot_space,
                    text_size.y + pad_y * 2.0F};
  const auto pos = ImGui::GetCursorScreenPos();
  ImGui::Dummy(size);

  auto *draw_list = ImGui::GetWindowDrawList();
  const ImVec2 max{pos.x + size.x, pos.y + size.y};
  const float rounding = size.y * 0.45F;
  draw_list->AddRectFilled(pos, max, colors.fill, rounding);
  draw_list->AddRect(pos, max, colors.border, rounding, 0, 1.0F);

  float text_x = pos.x + pad_x;
  if (pulsing_dot) {
    const float phase =
        0.5F + 0.5F * std::sin(static_cast<float>(ImGui::GetTime()) * 5.0F);
    const auto dot_alpha = static_cast<int>(120.0F + phase * 135.0F);
    const ImVec2 dot_center{pos.x + pad_x + dot_space * 0.35F,
                            pos.y + size.y * 0.5F};
    draw_list->AddCircleFilled(dot_center,
                               std::max(2.5F, ImGui::GetFontSize() * 0.2F),
                               IM_COL32(73, 232, 192, dot_alpha), 12);
    text_x += dot_space;
  }
  draw_list->AddText({text_x, pos.y + pad_y},
                     ImGui::ColorConvertFloat4ToU32(colors.text), label);
  return size.x;
}

[[nodiscard]] float badge_width(const char *label,
                                const bool pulsing_dot = false) {
  const auto &style = ImGui::GetStyle();
  const auto text_size = ImGui::CalcTextSize(label);
  const float pad_x = style.FramePadding.x * 0.95F;
  const float dot_space = pulsing_dot ? ImGui::GetFontSize() * 0.75F : 0.0F;
  return text_size.x + pad_x * 2.0F + dot_space;
}

/// @brief Renders one decoded tool activity as a compact pill + summary with a
/// full raw-JSON tooltip on hover.
void draw_tool_call_row(const core::ToolActivity &activity) {
  const auto summary = summarize_tool_activity(activity);
  const auto colors = tool_pill_colors(activity);
  const auto em = ImGui::GetFontSize();
  const float pad_y = ImGui::GetStyle().FramePadding.y * 0.65F;

  ImGui::BeginGroup();
  const float row_y = ImGui::GetCursorPosY();
  ImGui::Dummy({em * 0.25F, 0.0F});
  ImGui::SameLine(0.0F, 0.0F);
  draw_badge(summary.action.c_str(), colors);
  ImGui::SameLine(0.0F, em * 0.45F);
  ImGui::SetCursorPosY(row_y + pad_y);
  ImGui::TextDisabled("->");
  ImGui::SameLine(0.0F, em * 0.45F);
  ImGui::SetCursorPosY(row_y + pad_y);
  if (!summary.ok) {
    ImGui::TextColored({1.0F, 0.60F, 0.52F, 1.0F}, "%s",
                       summary.detail.c_str());
  } else if (activity.kind == core::ToolKind::eat && activity.eaten) {
    ImGui::TextColored(
        ImGui::ColorConvertU32ToFloat4(item_color(*activity.eaten)), "%s",
        summary.detail.c_str());
  } else {
    ImGui::TextUnformatted(summary.detail.c_str());
  }
  ImGui::EndGroup();

  if (ImGui::IsItemHovered()) {
    ImGui::BeginTooltip();
    ImGui::Text("Tick %llu  |  Score after: %d",
                static_cast<unsigned long long>(activity.tick),
                activity.score_after);
    ImGui::Separator();
    ImGui::PushTextWrapPos(em * 34.0F);
    auto *mono = mono_font();
    if (mono != nullptr) {
      ImGui::PushFont(mono, 13.5F);
    }
    ImGui::TextDisabled("args:");
    ImGui::SameLine();
    ImGui::TextUnformatted(activity.arguments_json.c_str());
    ImGui::TextDisabled("result:");
    ImGui::SameLine();
    ImGui::TextUnformatted(activity.result_json.c_str());
    if (mono != nullptr) {
      ImGui::PopFont();
    }
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }
}

void draw_state_badge(const std::shared_ptr<agent::Session> &session,
                      const core::EpisodeSnapshot &snapshot) {
  if (!session) {
    draw_badge("IDLE",
               {
                   .fill = IM_COL32(36, 44, 60, 220),
                   .border = IM_COL32(84, 98, 122, 180),
                   .text = {0.68F, 0.75F, 0.85F, 1.0F},
               },
               false, 1.0F);
    return;
  }

  switch (snapshot.state) {
  case core::RunState::idle:
    draw_badge("IDLE",
               {
                   .fill = IM_COL32(36, 44, 60, 220),
                   .border = IM_COL32(84, 98, 122, 180),
                   .text = {0.72F, 0.78F, 0.88F, 1.0F},
               },
               false, 1.0F);
    break;
  case core::RunState::playing:
    draw_badge(snapshot.turn_in_flight ? "THINKING" : "PLAYING",
               {
                   .fill = IM_COL32(18, 72, 64, 220),
                   .border = IM_COL32(68, 212, 178, 210),
                   .text = {0.42F, 0.96F, 0.82F, 1.0F},
               },
               snapshot.turn_in_flight, 1.0F);
    break;
  case core::RunState::paused:
    draw_badge("PAUSED",
               {
                   .fill = IM_COL32(86, 64, 22, 220),
                   .border = IM_COL32(232, 178, 66, 200),
                   .text = {1.0F, 0.84F, 0.44F, 1.0F},
               },
               false, 1.0F);
    break;
  case core::RunState::finished: {
    const bool is_error = snapshot.finish_reason == core::FinishReason::error;
    const bool is_win =
        snapshot.finish_reason == core::FinishReason::objective_complete;
    if (is_error) {
      draw_badge("ERROR",
                 {
                     .fill = IM_COL32(105, 34, 34, 225),
                     .border = IM_COL32(236, 92, 86, 215),
                     .text = {1.0F, 0.62F, 0.58F, 1.0F},
                 },
                 false, 1.0F);
    } else if (is_win) {
      draw_badge("CLEARED",
                 {
                     .fill = IM_COL32(28, 86, 54, 225),
                     .border = IM_COL32(86, 218, 138, 215),
                     .text = {0.56F, 0.98F, 0.72F, 1.0F},
                 },
                 false, 1.0F);
    } else {
      draw_badge("FINISHED",
                 {
                     .fill = IM_COL32(38, 56, 86, 220),
                     .border = IM_COL32(102, 146, 214, 195),
                     .text = {0.72F, 0.86F, 1.0F, 1.0F},
                 },
                 false, 1.0F);
    }
    break;
  }
  }
}

[[nodiscard]] const char *
state_badge_label(const std::shared_ptr<agent::Session> &session,
                  const core::EpisodeSnapshot &snapshot) noexcept {
  if (!session) {
    return "IDLE";
  }
  switch (snapshot.state) {
  case core::RunState::idle:
    return "IDLE";
  case core::RunState::playing:
    return snapshot.turn_in_flight ? "THINKING" : "PLAYING";
  case core::RunState::paused:
    return "PAUSED";
  case core::RunState::finished:
    if (snapshot.finish_reason == core::FinishReason::error) {
      return "ERROR";
    }
    if (snapshot.finish_reason == core::FinishReason::objective_complete) {
      return "CLEARED";
    }
    return "FINISHED";
  }
  return "IDLE";
}

} // namespace

AppUi::AppUi(const core::Config &initial_config,
             std::string initial_prompt_file)
    : controls_{initial_config},
      turn_budget_{static_cast<int>(initial_config.turn_budget)},
      max_tool_rounds_{static_cast<int>(initial_config.max_tool_rounds)},
      max_output_tokens_{static_cast<int>(initial_config.max_output_tokens)},
      use_top_p_{initial_config.top_p.has_value()},
      top_p_{initial_config.top_p.value_or(1.0)},
      use_sampling_seed_{initial_config.sampling_seed.has_value()},
      sampling_seed_{initial_config.sampling_seed.value_or(0U)},
      prompt_file_{std::move(initial_prompt_file)} {
  if (!initial_config.model.empty()) {
    recreate_session(true);
  }
}

void AppUi::pump(const double now_seconds) {
  if (!session_) {
    return;
  }
  pump_stats_ = session_->pump();
  animation_.update(session_->tool_activities(), session_->world().position(),
                    now_seconds);
  if (!session_->metrics_error().empty()) {
    visible_error_ = "Metrics error: " + session_->metrics_error();
  }
}

void AppUi::draw() {
  const auto *viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->WorkPos);
  ImGui::SetNextWindowSize(viewport->WorkSize);
  ImGui::SetNextWindowViewport(viewport->ID);

  constexpr auto host_flags =
      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
      ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
      ImGuiWindowFlags_NoDocking;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0F);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0F, 0.0F});
  ImGui::Begin("##pig-pen-host", nullptr, host_flags);
  ImGui::PopStyleVar(3);

  draw_top_bar();
  draw_status_banner();

  const auto dockspace = ImGui::GetID("PigPenWorkspaceV2");
  ImGui::DockSpace(dockspace, {0.0F, 0.0F}, ImGuiDockNodeFlags_AutoHideTabBar);
  // Only lay out a fresh dockspace; a split one was restored from imgui.ini.
  if (!dock_layout_checked_) {
    dock_layout_checked_ = true;
    if (const auto *node = ImGui::DockBuilderGetNode(dockspace);
        node == nullptr || node->IsLeafNode()) {
      build_default_dock_layout(dockspace);
      focus_default_tab_ = true;
    }
  }
  ImGui::End();

  draw_world_panel();
  draw_transcript_panel();
  draw_event_log_panel();
  draw_settings_panel();
  draw_stats_panel();

  if (focus_default_tab_) {
    focus_default_tab_ = false;
    ImGui::SetWindowFocus("Transcript");
  }
}

core::Config AppUi::config_from_controls() const {
  auto config = controls_;
  config.base_url = trim(controls_.base_url);
  config.model = trim(controls_.model);
  config.turn_budget = static_cast<decltype(config.turn_budget)>(turn_budget_);
  config.max_tool_rounds = static_cast<std::uint32_t>(max_tool_rounds_);
  config.max_output_tokens = static_cast<std::uint32_t>(max_output_tokens_);
  config.top_p = use_top_p_ ? std::optional{top_p_} : std::nullopt;
  config.sampling_seed =
      use_sampling_seed_ ? std::optional{sampling_seed_} : std::nullopt;
  return config;
}

bool AppUi::has_pending_settings() const {
  if (!session_) {
    return false;
  }
  auto pending = config_from_controls();
  pending.prompts = session_->config().prompts;
  return pending != session_->config() ||
         trim(prompt_file_) != session_prompt_file_;
}

void AppUi::recreate_session(const bool auto_play) {
  auto config = config_from_controls();
  agent::SessionLabels labels{
      .prompt_variant = preset_ ? scenario_presets[*preset_].variant : "custom",
  };
  // Read on every create, so editing the file and pressing Reset applies it.
  const std::string prompt_file{trim(prompt_file_)};
  if (!prompt_file.empty()) {
    auto prompts = agent::load_prompt_file(prompt_file);
    if (!prompts) {
      visible_error_ = "Could not load prompts: " + prompts.error();
      return;
    }
    config.prompts = std::move(*prompts);
    labels.prompt_file = prompt_file;
  }
  auto created =
      agent::Session::create(std::move(config), "logs", std::move(labels));
  if (!created) {
    visible_error_ = "Could not create session: " + created.error();
    return;
  }

  // Destroying the old session writes its footer ("abandoned" if unfinished).
  session_ = std::move(*created);
  animation_.reset(session_->world());
  pump_stats_ = {};
  session_prompt_file_ = prompt_file;
  visible_error_.clear();
  if (auto_play && !session_->play()) {
    visible_error_ = "Session was created but could not start playing.";
  }
}

void AppUi::reroll_and_reset() {
  std::random_device entropy;
  controls_.seed = (std::uint64_t{entropy()} << 32U) | entropy();
  recreate_session(true);
}

void AppUi::build_default_dock_layout(const std::uint32_t dockspace_id) {
  ImGui::DockBuilderRemoveNode(dockspace_id);
  ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dockspace_id,
                                ImGui::GetMainViewport()->WorkSize);

  ImGuiID right{};
  ImGuiID world{};
  ImGui::DockBuilderSplitNode(dockspace_id, ImGuiDir_Right, 0.46F, &right,
                              &world);

  ImGui::DockBuilderDockWindow("World", world);
  ImGui::DockBuilderDockWindow("Transcript", right);
  ImGui::DockBuilderDockWindow("Event Log", right);
  ImGui::DockBuilderDockWindow("Settings", right);
  ImGui::DockBuilderDockWindow("Stats", right);
  ImGui::DockBuilderFinish(dockspace_id);
}

void AppUi::draw_top_bar() {
  const auto &style = ImGui::GetStyle();
  const auto em = ImGui::GetFontSize();
  const float bar_height =
      ImGui::GetFrameHeight() + style.WindowPadding.y * 1.4F;

  ImGui::PushStyleColor(ImGuiCol_ChildBg, {0.060F, 0.076F, 0.108F, 1.0F});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                      {style.WindowPadding.x, style.WindowPadding.y * 0.7F});
  ImGui::BeginChild(
      "##top-bar", {0.0F, bar_height}, ImGuiChildFlags_AlwaysUseWindowPadding,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

  const auto snapshot =
      session_ ? session_->runner().snapshot() : core::EpisodeSnapshot{};

  // Model input
  ImGui::AlignTextToFramePadding();
  ImGui::TextDisabled("Model");
  ImGui::SameLine(0.0F, em * 0.4F);
  ImGui::SetNextItemWidth(std::clamp(ImGui::GetContentRegionAvail().x * 0.22F,
                                     em * 9.0F, em * 15.0F));
  if (ImGui::InputTextWithHint("##topbar-model", "e.g. qwen3:8b",
                               &controls_.model,
                               ImGuiInputTextFlags_EnterReturnsTrue)) {
    recreate_session(true);
  }

  ImGui::SameLine(0.0F, em * 0.65F);

  // Episode transport buttons
  const auto can_play = !session_ || snapshot.state == core::RunState::idle ||
                        snapshot.state == core::RunState::paused;
  ImGui::BeginDisabled(!can_play);
  ImGui::PushStyleColor(ImGuiCol_Button, {0.13F, 0.44F, 0.37F, 1.0F});
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, {0.17F, 0.56F, 0.47F, 1.0F});
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, {0.11F, 0.36F, 0.30F, 1.0F});
  if (ImGui::Button(snapshot.state == core::RunState::paused ? "Resume"
                                                             : "Play")) {
    if (session_) {
      static_cast<void>(session_->play());
    } else {
      recreate_session(true);
    }
  }
  ImGui::PopStyleColor(3);
  ImGui::EndDisabled();

  ImGui::SameLine(0.0F, em * 0.35F);
  ImGui::BeginDisabled(!session_ || snapshot.state != core::RunState::playing);
  if (ImGui::Button("Pause")) {
    static_cast<void>(session_->pause());
  }
  ImGui::EndDisabled();

  ImGui::SameLine(0.0F, em * 0.35F);
  ImGui::BeginDisabled(!session_ || snapshot.state == core::RunState::finished);
  if (ImGui::Button("Stop")) {
    static_cast<void>(session_->stop());
  }
  ImGui::EndDisabled();

  ImGui::SameLine(0.0F, em * 0.35F);
  if (ImGui::Button("Reset")) {
    recreate_session(true);
  }

  // Seed + Reroll
  ImGui::SameLine(0.0F, em * 0.85F);
  ImGui::TextDisabled("Seed");
  ImGui::SameLine(0.0F, em * 0.4F);
  ImGui::SetNextItemWidth(em * 6.5F);
  ImGui::InputScalar("##topbar-seed", ImGuiDataType_U64, &controls_.seed);
  if (ImGui::IsItemDeactivatedAfterEdit() &&
      (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
       ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))) {
    recreate_session(true);
  }
  ImGui::SameLine(0.0F, em * 0.35F);
  if (ImGui::Button("Reroll")) {
    reroll_and_reset();
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(
        "Pick a new random world seed and start a fresh episode.");
  }

  // Right-aligned live telemetry: Score, Turn counter, State badge
  const int score = session_ ? session_->world().score() : 0;
  const std::string score_label =
      "Score " + std::string{score > 0 ? "+" : ""} + std::to_string(score);
  const std::string turn_label =
      session_ ? ("Turn " + std::to_string(snapshot.turns_used) + "/" +
                  std::to_string(snapshot.turn_budget))
               : ("Turn 0/" + std::to_string(turn_budget_));
  const bool pulsing = session_ && snapshot.state == core::RunState::playing &&
                       snapshot.turn_in_flight;
  const auto *state_text = state_badge_label(session_, snapshot);

  const float gap = em * 0.45F;
  const float right_width = badge_width(score_label.c_str()) + gap +
                            badge_width(turn_label.c_str()) + gap +
                            badge_width(state_text, pulsing);
  const float min_x =
      ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + em * 0.8F;
  const float target_x = ImGui::GetWindowContentRegionMax().x - right_width;
  ImGui::SameLine();
  ImGui::SetCursorPosX(std::max(min_x, target_x));

  const PillColors score_colors =
      score > 0   ? PillColors{IM_COL32(26, 72, 52, 200),
                               IM_COL32(76, 204, 134, 185),
                               {0.52F, 0.96F, 0.70F, 1.0F}}
      : score < 0 ? PillColors{IM_COL32(98, 36, 36, 200),
                               IM_COL32(232, 92, 84, 195),
                               {1.0F, 0.60F, 0.56F, 1.0F}}
                  : PillColors{IM_COL32(30, 38, 52, 200),
                               IM_COL32(76, 92, 118, 175),
                               {0.84F, 0.89F, 0.95F, 1.0F}};
  draw_badge(score_label.c_str(), score_colors, false, 1.0F);
  ImGui::SameLine(0.0F, gap);
  draw_badge(turn_label.c_str(),
             {
                 .fill = IM_COL32(30, 38, 52, 200),
                 .border = IM_COL32(76, 92, 118, 175),
                 .text = {0.84F, 0.89F, 0.95F, 1.0F},
             },
             false, 1.0F);
  ImGui::SameLine(0.0F, gap);
  draw_state_badge(session_, snapshot);

  // Subtle bottom divider line across the full viewport width.
  const auto win_pos = ImGui::GetWindowPos();
  const auto win_size = ImGui::GetWindowSize();
  ImGui::GetWindowDrawList()->AddLine(
      {win_pos.x, win_pos.y + win_size.y - 1.0F},
      {win_pos.x + win_size.x, win_pos.y + win_size.y - 1.0F},
      IM_COL32(45, 58, 78, 220), 1.0F);

  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
}

void AppUi::draw_status_banner() {
  const auto snapshot =
      session_ ? session_->runner().snapshot() : core::EpisodeSnapshot{};
  const bool has_error =
      !visible_error_.empty() || (session_ && !snapshot.error.empty());
  const bool pending = has_pending_settings();
  if (!has_error && !pending) {
    return;
  }

  const auto &style = ImGui::GetStyle();
  const float banner_height =
      ImGui::GetFrameHeight() + style.WindowPadding.y * 0.7F;
  const ImVec4 bg = has_error ? ImVec4{0.26F, 0.10F, 0.11F, 1.0F}
                              : ImVec4{0.22F, 0.17F, 0.08F, 1.0F};
  const ImVec4 fg = has_error ? ImVec4{1.0F, 0.66F, 0.62F, 1.0F}
                              : ImVec4{1.0F, 0.84F, 0.44F, 1.0F};

  ImGui::PushStyleColor(ImGuiCol_ChildBg, bg);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                      {style.WindowPadding.x, style.WindowPadding.y * 0.35F});
  ImGui::BeginChild("##status-banner", {0.0F, banner_height},
                    ImGuiChildFlags_AlwaysUseWindowPadding,
                    ImGuiWindowFlags_NoScrollbar |
                        ImGuiWindowFlags_NoScrollWithMouse);

  ImGui::AlignTextToFramePadding();
  if (has_error) {
    const std::string &message =
        !visible_error_.empty() ? visible_error_ : snapshot.error;
    ImGui::TextColored(fg, "%s", message.c_str());
    if (!visible_error_.empty()) {
      ImGui::SameLine();
      if (ImGui::SmallButton("Dismiss")) {
        visible_error_.clear();
      }
    }
  } else {
    ImGui::TextColored(fg, "Settings changed — press Reset to apply.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Reset now")) {
      recreate_session(true);
    }
  }

  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
}

void AppUi::draw_world_panel() {
  if (!ImGui::Begin("World")) {
    ImGui::End();
    return;
  }
  if (!session_) {
    const auto avail = ImGui::GetContentRegionAvail();
    const auto em = ImGui::GetFontSize();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() +
                         std::max(0.0F, avail.y * 0.36F));
    const char *title = "Ready to drop a model into the pen";
    const char *hint =
        "Type a model name in the top bar and click Play (or tweak Settings).";
    ImGui::SetCursorPosX(
        std::max(0.0F, (avail.x - ImGui::CalcTextSize(title).x) * 0.5F));
    ImGui::TextUnformatted(title);
    ImGui::Dummy({0.0F, em * 0.25F});
    ImGui::SetCursorPosX(
        std::max(0.0F, (avail.x - ImGui::CalcTextSize(hint).x) * 0.5F));
    ImGui::TextDisabled("%s", hint);
    ImGui::End();
    return;
  }

  const auto &simulation = animation_.visual_world()
                               ? *animation_.visual_world()
                               : session_->world();
  const auto available = ImGui::GetContentRegionAvail();
  const auto em = ImGui::GetFontSize();
  const auto line_h = ImGui::GetTextLineHeightWithSpacing();

  const float left_gutter = em * 1.45F;
  const float bottom_gutter = em * 1.35F;
  const float legend_and_footer_height = line_h * 3.45F + em * 0.55F;

  const auto grid_size = std::max(
      140.0F, std::min(available.x - left_gutter - 8.0F,
                       available.y - bottom_gutter - legend_and_footer_height));
  const auto cell_size = grid_size / static_cast<float>(world::World::width);
  const auto cursor = ImGui::GetCursorScreenPos();
  const float total_block_w = left_gutter + grid_size;
  const float block_x =
      cursor.x + std::max(0.0F, (available.x - total_block_w) * 0.5F);
  const ImVec2 grid_min{block_x + left_gutter, cursor.y + 2.0F};
  const ImVec2 grid_max{grid_min.x + grid_size, grid_min.y + grid_size};

  ImGui::SetCursorScreenPos(grid_min);
  ImGui::InvisibleButton("world-grid", {grid_size, grid_size});
  auto *draw_list = ImGui::GetWindowDrawList();

  const auto cell_center = [grid_min, cell_size](const float x, const float y) {
    return ImVec2{
        grid_min.x + (x + 0.5F) * cell_size,
        grid_min.y +
            (static_cast<float>(world::World::height) - y - 0.5F) * cell_size,
    };
  };

  for (int y = 0; y < world::World::height; ++y) {
    for (int x = 0; x < world::World::width; ++x) {
      const world::Position position{.x = x, .y = y};
      const ImVec2 top_left{
          grid_min.x + static_cast<float>(x) * cell_size,
          grid_min.y +
              static_cast<float>(world::World::height - 1 - y) * cell_size,
      };
      const ImVec2 bottom_right{top_left.x + cell_size, top_left.y + cell_size};
      const auto checker = ((x + y) % 2) == 0;
      draw_list->AddRectFilled(top_left, bottom_right,
                               checker ? IM_COL32(39, 47, 62, 255)
                                       : IM_COL32(34, 41, 55, 255));
      if (!simulation.is_observed(position)) {
        draw_list->AddRectFilled(top_left, bottom_right,
                                 IM_COL32(7, 10, 17, 155));
      } else {
        draw_list->AddRectFilled(top_left, bottom_right,
                                 IM_COL32(46, 158, 142, 26));
        draw_list->AddRect(top_left, bottom_right, IM_COL32(66, 184, 166, 95),
                           0.0F, 0, 1.25F);
      }
      if (const auto item = simulation.item_at(position)) {
        draw_item(
            *draw_list, *item,
            {top_left.x + cell_size * 0.5F, top_left.y + cell_size * 0.5F},
            cell_size);
      }
      draw_list->AddRect(top_left, bottom_right, IM_COL32(76, 89, 110, 145));
    }
  }

  // Crisp outer wall border around the 10x10 pen.
  draw_list->AddRect(grid_min, grid_max, IM_COL32(112, 130, 158, 220), 2.0F, 0,
                     1.5F);

  // Subtle 0..9 coordinate axis labels along the left (Y) and bottom (X) edges.
  constexpr ImU32 axis_color = IM_COL32(130, 146, 172, 210);
  const float axis_font_size = std::max(10.0F, em * 0.78F);
  for (int y = 0; y < world::World::height; ++y) {
    const auto label = std::to_string(y);
    const auto text_size = ImGui::GetFont()->CalcTextSizeA(
        axis_font_size, FLT_MAX, 0.0F, label.c_str());
    const float row_center_y =
        grid_min.y +
        (static_cast<float>(world::World::height - 1 - y) + 0.5F) * cell_size;
    draw_list->AddText(ImGui::GetFont(), axis_font_size,
                       {grid_min.x - text_size.x - em * 0.45F,
                        row_center_y - text_size.y * 0.5F},
                       axis_color, label.c_str());
  }
  for (int x = 0; x < world::World::width; ++x) {
    const auto label = std::to_string(x);
    const auto text_size = ImGui::GetFont()->CalcTextSizeA(
        axis_font_size, FLT_MAX, 0.0F, label.c_str());
    const float col_center_x =
        grid_min.x + (static_cast<float>(x) + 0.5F) * cell_size;
    draw_list->AddText(
        ImGui::GetFont(), axis_font_size,
        {col_center_x - text_size.x * 0.5F, grid_max.y + em * 0.28F},
        axis_color, label.c_str());
  }

  if (const auto effect = animation_.active_effect()) {
    const auto pulse = std::sin(effect->progress * std::numbers::pi_v<float>);
    const auto alpha = static_cast<int>(80.0F + pulse * 175.0F);
    const auto origin = cell_center(static_cast<float>(effect->origin.x),
                                    static_cast<float>(effect->origin.y));
    if (effect->kind == core::ToolKind::look && effect->direction) {
      auto endpoint = origin;
      switch (*effect->direction) {
      case world::Direction::north:
        endpoint.y = grid_min.y;
        break;
      case world::Direction::south:
        endpoint.y = grid_max.y;
        break;
      case world::Direction::east:
        endpoint.x = grid_max.x;
        break;
      case world::Direction::west:
        endpoint.x = grid_min.x;
        break;
      }
      draw_list->AddLine(origin, endpoint, IM_COL32(94, 225, 255, alpha),
                         std::max(2.0F, cell_size * 0.08F));
      draw_list->AddCircle(origin, cell_size * (0.25F + 0.12F * pulse),
                           IM_COL32(94, 225, 255, alpha), 24, 2.0F);
    } else if (effect->kind == core::ToolKind::eat) {
      draw_list->AddCircle(
          origin, cell_size * (0.2F + effect->progress * 0.48F),
          IM_COL32(255, 215, 92, alpha), 32, std::max(2.0F, cell_size * 0.07F));
    }
  }

  const auto animated = animation_.blob_position();
  const auto blob_center = cell_center(animated.x, animated.y);
  const auto blob_radius = std::max(5.0F, cell_size * 0.22F);
  draw_list->AddCircleFilled(blob_center, blob_radius,
                             IM_COL32(73, 223, 185, 255), 32);
  draw_list->AddCircle(blob_center, blob_radius, IM_COL32(236, 255, 250, 255),
                       32, 2.0F);
  draw_list->AddCircleFilled({blob_center.x - blob_radius * 0.32F,
                              blob_center.y - blob_radius * 0.15F},
                             std::max(1.0F, blob_radius * 0.10F),
                             IM_COL32(18, 48, 49, 255), 10);
  draw_list->AddCircleFilled({blob_center.x + blob_radius * 0.32F,
                              blob_center.y - blob_radius * 0.15F},
                             std::max(1.0F, blob_radius * 0.10F),
                             IM_COL32(18, 48, 49, 255), 10);

  if (const auto item = simulation.item_at(simulation.position())) {
    const auto actual_center =
        cell_center(static_cast<float>(simulation.position().x),
                    static_cast<float>(simulation.position().y));
    draw_list->AddCircle(actual_center, blob_radius + 4.0F, item_color(*item),
                         32, 3.0F);
    draw_item(*draw_list, *item,
              {actual_center.x + blob_radius * 1.15F,
               actual_center.y - blob_radius * 1.15F},
              cell_size * 0.62F);
  }

  if (ImGui::IsItemHovered()) {
    const auto mouse = ImGui::GetMousePos();
    const auto grid_x = static_cast<int>((mouse.x - grid_min.x) / cell_size);
    const auto screen_y = static_cast<int>((mouse.y - grid_min.y) / cell_size);
    const auto grid_y = world::World::height - 1 - screen_y;
    const world::Position hovered{.x = grid_x, .y = grid_y};
    if (world::World::in_bounds(hovered)) {
      ImGui::BeginTooltip();
      ImGui::Text("Cell (%d, %d)", grid_x, grid_y);
      ImGui::Text("Observed: %s",
                  simulation.is_observed(hovered) ? "yes" : "no");
      if (const auto item = simulation.item_at(hovered)) {
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(item_color(*item)),
                           "Item: %s (%+d)", world::item_name(*item).data(),
                           world::item_reward(*item));
      } else {
        ImGui::TextDisabled("Empty cell");
      }
      ImGui::EndTooltip();
    }
  }

  // Compact item legend directly below the X-axis, wrapping if narrow.
  const float legend_y = grid_max.y + bottom_gutter + em * 0.25F;
  ImGui::SetCursorScreenPos({grid_min.x, legend_y});
  constexpr std::array legend_items{
      std::pair{world::ItemType::berry, "berry +1"},
      std::pair{world::ItemType::apple, "apple +3"},
      std::pair{world::ItemType::truffle, "truffle +10"},
      std::pair{world::ItemType::toadstool, "toadstool -5"},
  };
  const float icon_box = em * 1.05F;
  const float legend_gap = em * 0.80F;
  const float legend_right = grid_max.x + em * 0.5F;
  for (std::size_t index = 0; index < legend_items.size(); ++index) {
    const float entry_w = icon_box + em * 0.25F +
                          ImGui::CalcTextSize(legend_items[index].second).x;
    if (index > 0U) {
      if (ImGui::GetItemRectMax().x + legend_gap + entry_w <= legend_right) {
        ImGui::SameLine(0.0F, legend_gap);
      } else {
        ImGui::SetCursorScreenPos({grid_min.x, ImGui::GetCursorScreenPos().y});
      }
    }
    const auto icon_pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy({icon_box, em});
    draw_item(*draw_list, legend_items[index].first,
              {icon_pos.x + icon_box * 0.5F, icon_pos.y + em * 0.52F},
              em * 2.15F);
    ImGui::SameLine(0.0F, em * 0.25F);
    ImGui::TextDisabled("%s", legend_items[index].second);
  }
  {
    const float swatch_size = em * 0.72F;
    const float entry_w =
        swatch_size + em * 0.3F + ImGui::CalcTextSize("unseen").x;
    if (ImGui::GetItemRectMax().x + legend_gap + entry_w <= legend_right) {
      ImGui::SameLine(0.0F, legend_gap);
    } else {
      ImGui::SetCursorScreenPos({grid_min.x, ImGui::GetCursorScreenPos().y});
    }
    const auto swatch_pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy({swatch_size, em});
    const ImVec2 tl{swatch_pos.x, swatch_pos.y + (em - swatch_size) * 0.5F};
    const ImVec2 br{tl.x + swatch_size, tl.y + swatch_size};
    draw_list->AddRectFilled(tl, br, IM_COL32(18, 22, 32, 255), 2.0F);
    draw_list->AddRect(tl, br, IM_COL32(95, 112, 138, 220), 2.0F);
    ImGui::SameLine(0.0F, em * 0.3F);
    ImGui::TextDisabled("unseen");
  }

  // Friendlier two-line footer beneath the legend.
  ImGui::SetCursorScreenPos(
      {grid_min.x, ImGui::GetCursorScreenPos().y + em * 0.25F});
  ImGui::Text("Blob (%d, %d)", simulation.position().x,
              simulation.position().y);
  ImGui::SameLine();
  ImGui::TextDisabled("|");
  ImGui::SameLine();
  if (const auto item = simulation.item_at(simulation.position())) {
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(item_color(*item)),
                       "Standing on: %s (%+d)", world::item_name(*item).data(),
                       world::item_reward(*item));
  } else {
    ImGui::TextDisabled("Standing on: empty cell");
  }

  ImGui::SetCursorScreenPos({grid_min.x, ImGui::GetCursorScreenPos().y});
  if (session_->tool_activities().empty()) {
    ImGui::TextDisabled("Last action: none yet");
  } else {
    const auto &last = session_->tool_activities().back();
    const auto line = format_tool_summary_line(last);
    ImGui::TextDisabled("Last action:");
    ImGui::SameLine();
    ImGui::TextColored(last.succeeded() ? ImVec4{0.96F, 0.80F, 0.36F, 1.0F}
                                        : ImVec4{1.0F, 0.56F, 0.48F, 1.0F},
                       "%s", line.c_str());
  }

  ImGui::End();
}

void AppUi::draw_transcript_panel() {
  if (!ImGui::Begin("Transcript")) {
    ImGui::End();
    return;
  }

  ImGui::Checkbox("Auto-scroll", &transcript_auto_scroll_);
  ImGui::SameLine();
  ImGui::Checkbox("Show turn prompts", &transcript_show_prompts_);
  if (session_) {
    const auto snapshot = session_->runner().snapshot();
    const auto summary = std::to_string(snapshot.turns_used) + " turns  |  " +
                         std::to_string(session_->tool_activities().size()) +
                         " calls";
    const float target_x = ImGui::GetWindowContentRegionMax().x -
                           ImGui::CalcTextSize(summary.c_str()).x;
    ImGui::SameLine();
    if (target_x > ImGui::GetCursorPosX() + ImGui::GetFontSize()) {
      ImGui::SetCursorPosX(target_x);
    }
    ImGui::TextDisabled("%s", summary.c_str());
  }
  ImGui::Separator();

  if (!session_) {
    ImGui::TextDisabled("No transcript yet.");
    ImGui::End();
    return;
  }

  const auto &transcript = session_->runner().transcript();
  const auto &activities = session_->tool_activities();
  const auto snapshot = session_->runner().snapshot();
  const auto em = ImGui::GetFontSize();

  ImGui::BeginChild("transcript-scroll", {0.0F, 0.0F}, ImGuiChildFlags_Borders);
  if (transcript.empty()) {
    ImGui::TextDisabled("Waiting for the first turn...");
  }
  for (const auto &entry : transcript) {
    if (entry.role == core::TranscriptRole::automatic &&
        !transcript_show_prompts_) {
      continue;
    }

    if (entry.role == core::TranscriptRole::assistant) {
      // The activity feed is appended in turn order.
      const auto calls = std::ranges::equal_range(
          activities, std::size_t{entry.turn}, {}, &core::ToolActivity::turn);
      const bool in_flight_turn =
          snapshot.turn_in_flight && entry.turn == snapshot.turns_used + 1U;

      ImGui::TextColored(role_color(entry.role), "Turn %u", entry.turn);
      ImGui::SameLine();
      if (calls.empty()) {
        if (in_flight_turn) {
          ImGui::TextDisabled("  thinking...");
        } else {
          ImGui::TextColored({1.0F, 0.56F, 0.42F, 1.0F}, "  0 tool calls");
        }
      } else {
        const auto count = static_cast<std::size_t>(calls.size());
        ImGui::TextDisabled("  %zu %s", count, count == 1U ? "call" : "calls");
      }

      for (const auto &activity : calls) {
        draw_tool_call_row(activity);
      }

      if (!calls.empty()) {
        ImGui::Dummy({0.0F, em * 0.15F});
      }
      ImGui::PushTextWrapPos(0.0F);
      if (entry.text.empty()) {
        ImGui::TextDisabled(in_flight_turn ? "Waiting for model output..."
                                           : "(no narration)");
      } else {
        ImGui::TextUnformatted(entry.text.c_str());
      }
      ImGui::PopTextWrapPos();
    } else {
      ImGui::TextColored(role_color(entry.role), "Turn %u  |  %s", entry.turn,
                         role_name(entry.role));
      ImGui::PushTextWrapPos(0.0F);
      if (entry.role == core::TranscriptRole::automatic) {
        ImGui::TextDisabled("%s", entry.text.c_str());
      } else {
        ImGui::TextUnformatted(entry.text.c_str());
      }
      ImGui::PopTextWrapPos();
    }
    ImGui::Dummy({0.0F, em * 0.18F});
    ImGui::Separator();
    ImGui::Dummy({0.0F, em * 0.18F});
  }
  // Follow new output only while the view is already at the bottom, so
  // scrolling up to read history is not yanked back every frame.
  if (transcript_auto_scroll_ &&
      ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
    ImGui::SetScrollHereY(1.0F);
  }
  ImGui::EndChild();
  ImGui::End();
}

void AppUi::draw_event_log_panel() {
  if (!ImGui::Begin("Event Log")) {
    ImGui::End();
    return;
  }
  const auto em = ImGui::GetFontSize();
  const auto count_label =
      std::to_string(session_ ? session_->tool_activities().size() : 0U) +
      " calls";
  const float count_w = ImGui::CalcTextSize(count_label.c_str()).x + em;
  ImGui::SetNextItemWidth(
      std::max(em * 8.0F, ImGui::GetContentRegionAvail().x - count_w));
  ImGui::InputTextWithHint("##event-filter", "Filter tool, args, result...",
                           &event_filter_);
  ImGui::SameLine();
  ImGui::TextDisabled("%s", count_label.c_str());

  if (!session_) {
    ImGui::TextDisabled("No tool events yet.");
    ImGui::End();
    return;
  }

  constexpr auto flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                         ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
                         ImGuiTableFlags_SizingStretchProp;
  if (ImGui::BeginTable("events", 5, flags, {0.0F, 0.0F})) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Tick", ImGuiTableColumnFlags_WidthFixed,
                            em * 2.8F);
    ImGui::TableSetupColumn("Turn", ImGuiTableColumnFlags_WidthFixed,
                            em * 2.8F);
    ImGui::TableSetupColumn("Tool", ImGuiTableColumnFlags_WidthFixed,
                            em * 3.8F);
    ImGui::TableSetupColumn("Arguments");
    ImGui::TableSetupColumn("Result");
    ImGui::TableHeadersRow();
    const auto filter = lowercase(std::string{trim(event_filter_)});
    auto *mono = mono_font();
    for (const auto &activity : session_->tool_activities()) {
      if (!matches_filter(activity, filter)) {
        continue;
      }
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::Text("%llu", static_cast<unsigned long long>(activity.tick));
      ImGui::TableSetColumnIndex(1);
      ImGui::Text("%zu", activity.turn);
      ImGui::TableSetColumnIndex(2);
      ImGui::TextColored(tool_pill_colors(activity).text, "%s",
                         core::tool_kind_name(activity.kind).data());

      const auto arguments_short = compact(activity.arguments_json);
      const auto result_short = compact(activity.result_json);
      if (mono != nullptr) {
        ImGui::PushFont(mono, 13.5F);
      }
      ImGui::TableSetColumnIndex(3);
      ImGui::TextUnformatted(arguments_short.c_str());
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", activity.arguments_json.c_str());
      }
      ImGui::TableSetColumnIndex(4);
      if (!activity.succeeded()) {
        ImGui::TextColored({1.0F, 0.58F, 0.42F, 1.0F}, "%s",
                           result_short.c_str());
      } else {
        ImGui::TextUnformatted(result_short.c_str());
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", activity.result_json.c_str());
      }
      if (mono != nullptr) {
        ImGui::PopFont();
      }
    }
    ImGui::EndTable();
  }
  ImGui::End();
}

void AppUi::draw_settings_panel() {
  if (!ImGui::Begin("Settings")) {
    ImGui::End();
    return;
  }

  ImGui::SeparatorText("Connection");
  ImGui::InputText("Base URL", &controls_.base_url);
  ImGui::InputText("Model (required)", &controls_.model);

  ImGui::SeparatorText("Scenario");
  if (ImGui::BeginCombo("Preset",
                        preset_ ? scenario_presets[*preset_].name : "Custom")) {
    for (std::size_t index = 0; index < scenario_presets.size(); ++index) {
      const auto &preset = scenario_presets[index];
      if (ImGui::Selectable(preset.name, preset_ == index)) {
        preset_ = index;
        controls_.known_item_values = preset.known_item_values;
        controls_.reward_feedback = preset.reward_feedback;
        controls_.opaque_look = preset.opaque_look;
      }
    }
    ImGui::EndCombo();
  }
  if (ImGui::Checkbox("Known item values", &controls_.known_item_values)) {
    preset_.reset();
  }
  if (ImGui::Checkbox("Reward feedback", &controls_.reward_feedback)) {
    preset_.reset();
  }
  if (ImGui::Checkbox("Opaque look", &controls_.opaque_look)) {
    preset_.reset();
  }
  ImGui::InputTextWithHint("Prompt file", "built-in", &prompt_file_);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("JSON prompt templates (docs/prompts.md); empty uses the "
                      "built-in text. Read again on every Reset.");
  }

  ImGui::SeparatorText("Session & Sampling");
  ImGui::InputScalar("Seed", ImGuiDataType_U64, &controls_.seed);
  ImGui::SameLine();
  if (ImGui::Button("Reroll + Reset")) {
    reroll_and_reset();
  }
  // Clamp to the ranges Session::create accepts as soon as they are edited.
  ImGui::InputInt("Turn budget", &turn_budget_);
  turn_budget_ =
      std::clamp(turn_budget_, 1, static_cast<int>(core::turn_budget_limit));
  ImGui::InputInt("Tool rounds / turn", &max_tool_rounds_);
  max_tool_rounds_ = std::clamp(max_tool_rounds_, 1,
                                static_cast<int>(core::tool_rounds_limit));
  ImGui::InputInt("Max output tokens", &max_output_tokens_, 256, 1024);
  max_output_tokens_ = std::clamp(
      max_output_tokens_, 1, static_cast<int>(core::max_output_tokens_limit));
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Output token limit per request; applies on Reset.");
  }
  ImGui::InputDouble("Temperature", &controls_.temperature, 0.1, 0.5, "%.2f");
  controls_.temperature = std::clamp(controls_.temperature, 0.0, 2.0);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Sampling control from 0.0 to 2.0; applies on Reset.");
  }
  ImGui::Checkbox("##use_top_p", &use_top_p_);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Send nucleus sampling top_p; applies on Reset.");
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(!use_top_p_);
  ImGui::InputDouble("Top-p", &top_p_, 0.05, 0.1, "%.2f");
  top_p_ = std::clamp(top_p_, 0.0, 1.0);
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(
        "Nucleus sampling parameter from 0.0 to 1.0; applies on Reset.");
  }
  bool disable_reasoning =
      controls_.reasoning_mode == core::ReasoningMode::disabled;
  if (ImGui::Checkbox("Disable reasoning", &disable_reasoning)) {
    controls_.reasoning_mode = disable_reasoning
                                   ? core::ReasoningMode::disabled
                                   : core::ReasoningMode::provider_default;
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(
        "Send reasoning_effort=none on OpenAI-compatible servers; uncheck to "
        "use the server default. Applies on Reset.");
  }
  ImGui::Checkbox("##use_sampling_seed", &use_sampling_seed_);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Send a provider sampling seed; applies on Reset.");
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(!use_sampling_seed_);
  ImGui::InputScalar("Sampling seed", ImGuiDataType_U32, &sampling_seed_);
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Best-effort repeatability on OpenAI-compatible servers; "
                      "independent of the world seed. Applies on Reset.");
  }

  ImGui::SeparatorText("Playback");
  if (ImGui::SliderFloat("Animation speed", &animation_speed_, 0.25F, 4.0F,
                         "%.2fx")) {
    animation_.set_speed(animation_speed_);
  }

  if (session_) {
    ImGui::SeparatorText("Active Session");
    ImGui::TextDisabled("Metrics log:");
    auto *mono = mono_font();
    if (mono != nullptr) {
      ImGui::PushFont(mono, 13.5F);
    }
    ImGui::TextWrapped("%s", session_->metrics_path().string().c_str());
    if (mono != nullptr) {
      ImGui::PopFont();
    }
  }

  if (ImGui::CollapsingHeader("System prompt")) {
    if (session_) {
      const auto &system_prompt = session_->system_prompt();
      ImGui::PushTextWrapPos(0.0F);
      ImGui::TextUnformatted(system_prompt.data(),
                             system_prompt.data() + system_prompt.size());
      ImGui::PopTextWrapPos();
    } else {
      ImGui::TextDisabled("Start a session to inspect its system prompt.");
    }
  }
  ImGui::End();
}

void AppUi::draw_stats_panel() {
  if (!ImGui::Begin("Stats")) {
    ImGui::End();
    return;
  }
  if (!session_) {
    ImGui::TextDisabled("No active session.");
    ImGui::End();
    return;
  }

  const auto snapshot = session_->runner().snapshot();
  const auto &simulation = animation_.visual_world()
                               ? *animation_.visual_world()
                               : session_->world();
  const auto em = ImGui::GetFontSize();

  ImGui::Text("Score");
  ImGui::SameLine();
  const auto score_text =
      (simulation.score() > 0 ? "+" : "") + std::to_string(simulation.score());
  ImGui::TextColored(simulation.score() > 0 ? ImVec4{0.46F, 0.92F, 0.62F, 1.0F}
                     : simulation.score() < 0
                         ? ImVec4{1.0F, 0.44F, 0.44F, 1.0F}
                         : ImVec4{0.86F, 0.90F, 0.96F, 1.0F},
                     "%s", score_text.c_str());
  ImGui::SameLine();
  ImGui::TextDisabled(
      "|  Last turn %lld ms",
      static_cast<long long>(snapshot.last_turn_latency.count()));

  const float progress = snapshot.turn_budget > 0U
                             ? static_cast<float>(snapshot.turns_used) /
                                   static_cast<float>(snapshot.turn_budget)
                             : 0.0F;
  const auto progress_overlay = "Turn " + std::to_string(snapshot.turns_used) +
                                " / " + std::to_string(snapshot.turn_budget);
  ImGui::ProgressBar(progress, {-1.0F, em * 1.3F}, progress_overlay.c_str());

  if (snapshot.finish_reason) {
    ImGui::Text("Finished: %s",
                core::finish_reason_name(*snapshot.finish_reason).data());
  } else {
    ImGui::Text("State: %s%s", core::run_state_name(snapshot.state).data(),
                snapshot.turn_in_flight ? " (model turn active)" : "");
  }

  ImGui::Dummy({0.0F, em * 0.25F});
  const auto &activities = session_->tool_activities();
  const auto calls_to = [&activities](const core::ToolKind kind) {
    return static_cast<std::size_t>(
        std::ranges::count(activities, kind, &core::ToolActivity::kind));
  };
  const auto eat_attempts = calls_to(core::ToolKind::eat);
  const auto successful_eats = static_cast<std::size_t>(
      std::ranges::count_if(activities, [](const auto &activity) {
        return activity.eaten.has_value();
      }));

  if (ImGui::BeginTable("stats-table", 4,
                        ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
    ImGui::TableSetupColumn("Item");
    ImGui::TableSetupColumn("Eaten", ImGuiTableColumnFlags_WidthFixed,
                            em * 3.8F);
    ImGui::TableSetupColumn("Tool");
    ImGui::TableSetupColumn("Calls", ImGuiTableColumnFlags_WidthFixed,
                            em * 3.8F);
    ImGui::TableHeadersRow();
    constexpr std::array item_types{
        world::ItemType::berry,
        world::ItemType::apple,
        world::ItemType::truffle,
        world::ItemType::toadstool,
    };
    const std::array<std::pair<const char *, std::size_t>, 4> tools{
        std::pair{"move", calls_to(core::ToolKind::move)},
        std::pair{"look", calls_to(core::ToolKind::look)},
        std::pair{"eat", eat_attempts},
        std::pair{"total", activities.size()},
    };
    for (std::size_t index = 0; index < item_types.size(); ++index) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextColored(
          ImGui::ColorConvertU32ToFloat4(item_color(item_types[index])), "%s",
          world::item_name(item_types[index]).data());
      ImGui::TableSetColumnIndex(1);
      ImGui::Text("%zu", simulation.eaten_count(item_types[index]));
      ImGui::TableSetColumnIndex(2);
      ImGui::TextUnformatted(tools[index].first);
      ImGui::TableSetColumnIndex(3);
      ImGui::Text("%zu", tools[index].second);
    }
    ImGui::EndTable();
  }

  ImGui::Dummy({0.0F, em * 0.2F});
  ImGui::TextColored({0.46F, 0.92F, 0.62F, 1.0F}, "Successful eats: %zu",
                     successful_eats);
  ImGui::SameLine();
  ImGui::TextColored({1.0F, 0.54F, 0.38F, 1.0F}, "|  Failed: %zu",
                     eat_attempts - successful_eats);

  ImGui::Dummy({0.0F, em * 0.35F});
  ImGui::SeparatorText("Diagnostics");
  ImGui::TextDisabled("Callbacks delivered: %zu",
                      pump_stats_.callbacks_delivered);
  ImGui::TextDisabled("Transport events queued: %zu",
                      pump_stats_.events_remaining);
  ImGui::TextDisabled("Visual animation queue: %zu",
                      animation_.queued_action_count());
  ImGui::End();
}

} // namespace pigpen::ui
