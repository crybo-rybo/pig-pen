/// @file tui_app_tests.cpp
/// @brief Headless FTXUI rendering and interaction tests for TuiApp.

#include "ui/tui_app.hpp"

#include "core/cli_options.hpp"
#include "core/events.hpp"
#include "world/world.hpp"

#include <catch2/catch_test_macros.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/dom/node.hpp>
#include <ftxui/screen/color.hpp>
#include <ftxui/screen/screen.hpp>

#include <chrono>
#include <filesystem>
#include <string>

namespace {

[[nodiscard]] std::filesystem::path tui_test_log_dir() {
  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         ("pigpen-tui-tests-" + std::to_string(stamp));
}

struct TempDirGuard {
  std::filesystem::path path{};
  ~TempDirGuard() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

[[nodiscard]] ftxui::Screen render_to_screen(ftxui::Element element,
                                             const int width = 120,
                                             const int height = 38) {
  auto screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(width),
                                      ftxui::Dimension::Fixed(height));
  ftxui::Render(screen, element);
  return screen;
}

[[nodiscard]] std::string screen_plain_text(const ftxui::Screen &screen) {
  std::string out;
  for (int y = 0; y < screen.dimy(); ++y) {
    for (int x = 0; x < screen.dimx(); ++x) {
      const auto &ch = screen.PixelAt(x, y).character;
      out += ch.empty() ? " " : ch;
    }
    out.push_back('\n');
  }
  return out;
}

void send_text(const ftxui::Component &component, const std::string_view text) {
  for (const char ch : text) {
    static_cast<void>(component->OnEvent(ftxui::Event::Character(ch)));
  }
}

} // namespace

TEST_CASE("TuiApp opens idle when --model is omitted") {
  TempDirGuard temp{tui_test_log_dir()};
  pigpen::core::CliOptions options;
  options.log_directory = temp.path;

  pigpen::ui::TuiApp app(options, true);
  CHECK(app.session() == nullptr);
  CHECK(app.active_tab() == pigpen::ui::TuiTab::transcript);
  CHECK_FALSE(app.ready_to_exit());

  const auto screen = render_to_screen(app.component()->Render());
  const auto output = screen_plain_text(screen);
  CHECK(output.find("pig-pen") != std::string::npos);
  CHECK(output.find("(no model)") != std::string::npos);
  CHECK(output.find("IDLE") != std::string::npos);
  CHECK(output.find("World (10x10)") != std::string::npos);
  CHECK(output.find("[1] Transcript") != std::string::npos);
  CHECK(output.find("[2] Event Log") != std::string::npos);
  CHECK(output.find("[3] Stats & Settings") != std::string::npos);
  CHECK(output.find("b:+1") != std::string::npos);
  CHECK(output.find("T:+10") != std::string::npos);
  CHECK(output.find("x:-5") != std::string::npos);

  static_cast<void>(app.component()->OnEvent(ftxui::Event::Character('q')));
  CHECK(app.ready_to_exit());
}

TEST_CASE(
    "world grid renders axes, blob, items, fog-of-war, and look/eat effects") {
  TempDirGuard temp{tui_test_log_dir()};
  pigpen::core::CliOptions options;
  options.config.model = "test-model";
  options.config.seed = 42;
  options.log_directory = temp.path;

  // Create app without auto-playing so no HTTP turn is started.
  pigpen::ui::TuiApp app(options, false);
  static_cast<void>(app.component()->OnEvent(ftxui::Event::Character('r')));
  REQUIRE(app.session() != nullptr);
  CHECK(app.session()->world().seed() == 42U);

  const auto pane = render_to_screen(app.render_world_pane(), 34, 22);
  const auto text = screen_plain_text(pane);

  // Axes 0..9, blob @, and legend symbols.
  CHECK(text.find("9 ") != std::string::npos);
  CHECK(text.find("0 ") != std::string::npos);
  CHECK(text.find("0 1 2 3 4 5 6 7 8 9") != std::string::npos);
  CHECK(text.find('@') != std::string::npos);
  CHECK(text.find("Pos: (5,5)") != std::string::npos);

  // Locate row y=9 (row index 2 after title & separator) and row y=5 (row 6).
  // Each cell is rendered at x_col = 3 + 2 * x + 1 (space then symbol).
  const int row_y9 = 2;
  const int row_y5 = row_y9 + (9 - 5);
  const int col_x5 = 3 + 2 * 5 + 1;
  const int col_x0 = 3 + 2 * 0 + 1;

  // Spawn cell (5,5) is observed and holds '@', never dimmed.
  const auto &spawn_pixel = pane.PixelAt(col_x5, row_y5);
  CHECK(spawn_pixel.character == "@");
  CHECK_FALSE(spawn_pixel.dim);

  // Corner (0,9) is unobserved at start and must be visibly dimmed.
  const auto &unobserved_pixel = pane.PixelAt(col_x0, row_y9);
  CHECK(unobserved_pixel.dim);

  // Trigger a live look-north animation effect from (5,5) and verify the ray
  // cells (x=5, y=6..9) get highlighted while south cells (x=5, y=0..4) do not.
  pigpen::core::ToolActivityFeed feed{
      {
          .tick = 1,
          .turn = 1,
          .kind = pigpen::core::ToolKind::look,
          .outcome = pigpen::core::ToolOutcome::succeeded,
          .before = {.x = 5, .y = 5},
          .after = {.x = 5, .y = 5},
          .direction = pigpen::world::Direction::north,
      },
  };
  app.animation().update(feed, {.x = 5, .y = 5}, 1.0);
  REQUIRE(app.animation().active_effect().has_value());

  const auto look_pane = render_to_screen(app.render_world_pane(), 34, 22);
  for (int y = 6; y <= 9; ++y) {
    const int row = row_y9 + (9 - y);
    CHECK(look_pane.PixelAt(col_x5, row).background_color ==
          ftxui::Color::Blue);
  }
  const int row_y4 = row_y9 + (9 - 4);
  CHECK(look_pane.PixelAt(col_x5, row_y4).background_color !=
        ftxui::Color::Blue);

  // Advance past look into an eat effect at (5,5) and verify transient eat
  // highlight on the blob's cell.
  feed.push_back({
      .tick = 2,
      .turn = 1,
      .kind = pigpen::core::ToolKind::eat,
      .outcome = pigpen::core::ToolOutcome::succeeded,
      .before = {.x = 5, .y = 5},
      .after = {.x = 5, .y = 5},
  });
  app.animation().update(feed, {.x = 5, .y = 5}, 1.30);
  REQUIRE(app.animation().active_effect().has_value());
  CHECK(app.animation().active_effect()->kind == pigpen::core::ToolKind::eat);

  const auto eat_pane = render_to_screen(app.render_world_pane(), 34, 22);
  CHECK(eat_pane.PixelAt(col_x5, row_y5).background_color ==
        ftxui::Color::Yellow);
}

TEST_CASE("tab switching cycles Transcript, Event Log, and Stats & Settings") {
  TempDirGuard temp{tui_test_log_dir()};
  pigpen::core::CliOptions options;
  options.log_directory = temp.path;

  pigpen::ui::TuiApp app(options, false);
  const auto root = app.component();

  CHECK(app.active_tab() == pigpen::ui::TuiTab::transcript);

  static_cast<void>(root->OnEvent(ftxui::Event::Character('2')));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::event_log);
  CHECK(screen_plain_text(render_to_screen(root->Render()))
            .find("No decoded tool events") != std::string::npos);

  static_cast<void>(root->OnEvent(ftxui::Event::Character('3')));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::stats_settings);
  const auto settings_output =
      screen_plain_text(render_to_screen(root->Render()));
  CHECK(settings_output.find("Live Stats") != std::string::npos);
  CHECK(settings_output.find("Base URL:") != std::string::npos);
  CHECK(settings_output.find("Scenario preset:") != std::string::npos);

  static_cast<void>(root->OnEvent(ftxui::Event::Character('1')));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::transcript);

  static_cast<void>(root->OnEvent(ftxui::Event::Tab));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::event_log);
  static_cast<void>(root->OnEvent(ftxui::Event::Tab));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::stats_settings);
  static_cast<void>(root->OnEvent(ftxui::Event::Tab));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::transcript);
}

TEST_CASE(
    "guidance input isolates global hotkeys and queues guidance on Enter") {
  TempDirGuard temp{tui_test_log_dir()};
  pigpen::core::CliOptions options;
  options.config.model = "test-model";
  options.log_directory = temp.path;

  pigpen::ui::TuiApp app(options, false);
  const auto root = app.component();
  static_cast<void>(root->OnEvent(ftxui::Event::Character('r')));
  REQUIRE(app.session() != nullptr);

  // Open guidance bar.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('g')));
  REQUIRE(app.guidance_open());

  // Type characters that are normally global hotkeys (q, r, s, n, 2, 3, space).
  send_text(root, "qrsn23 ");
  CHECK_FALSE(app.ready_to_exit());
  CHECK(app.active_tab() == pigpen::ui::TuiTab::transcript);
  CHECK(app.guidance_draft() == "qrsn23 ");

  // Esc cancels without queueing.
  static_cast<void>(root->OnEvent(ftxui::Event::Escape));
  CHECK_FALSE(app.guidance_open());
  CHECK(app.session()->runner().guidance().empty());

  // Open again, type guidance, and submit with Enter.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('g')));
  send_text(root, "check north for truffle");
  static_cast<void>(root->OnEvent(ftxui::Event::Return));
  CHECK_FALSE(app.guidance_open());
  REQUIRE(app.session()->runner().guidance().size() == 1U);
  CHECK(app.session()->runner().guidance().front().text ==
        "check north for truffle");
}

TEST_CASE(
    "settings edits show pending-reset banner, respect focus safety, preserve "
    "session on error, and apply on reset") {
  TempDirGuard temp{tui_test_log_dir()};
  pigpen::core::CliOptions options;
  options.config.model = "initial-model";
  options.config.seed = 1;
  options.log_directory = temp.path;

  pigpen::ui::TuiApp app(options, false);
  const auto root = app.component();
  static_cast<void>(root->OnEvent(ftxui::Event::Character('r')));
  REQUIRE(app.session() != nullptr);
  const auto initial_session = app.session();
  CHECK(initial_session->config().model == "initial-model");
  CHECK(initial_session->world().seed() == 1U);

  // Switch to Tab 3 and enter settings form.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('3')));
  static_cast<void>(root->OnEvent(ftxui::Event::Character('e')));
  REQUIRE(app.settings_focused());

  // Move from Base URL (index 0) -> Model (index 1).
  static_cast<void>(root->OnEvent(ftxui::Event::ArrowDown));
  // Clear "initial-model" and type a new model containing global hotkey chars.
  static_cast<void>(root->OnEvent(ftxui::Event::End));
  for (int i = 0; i < 20; ++i) {
    static_cast<void>(root->OnEvent(ftxui::Event::Backspace));
  }
  send_text(root, "qrs-new-model");
  CHECK_FALSE(app.ready_to_exit());
  CHECK(app.settings_dirty());
  // Active session must not be mutated in place.
  CHECK(app.session() == initial_session);
  CHECK(app.session()->config().model == "initial-model");

  // Move to Seed (index 2), replace "1" with "77".
  static_cast<void>(root->OnEvent(ftxui::Event::ArrowDown));
  static_cast<void>(root->OnEvent(ftxui::Event::End));
  static_cast<void>(root->OnEvent(ftxui::Event::Backspace));
  send_text(root, "77");

  // Blur settings with Esc and verify pending-reset banner appears.
  static_cast<void>(root->OnEvent(ftxui::Event::Escape));
  CHECK_FALSE(app.settings_focused());
  CHECK(app.settings_dirty());
  CHECK(screen_plain_text(render_to_screen(root->Render()))
            .find("Settings changed — press r to reset and apply.") !=
        std::string::npos);

  // Introduce an invalid Turn budget (index 3) and confirm Reset reports an
  // inline error WITHOUT discarding the active session.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('e')));
  static_cast<void>(root->OnEvent(ftxui::Event::ArrowDown));
  static_cast<void>(root->OnEvent(ftxui::Event::End));
  for (int i = 0; i < 5; ++i) {
    static_cast<void>(root->OnEvent(ftxui::Event::Backspace));
  }
  send_text(root, "99999");
  static_cast<void>(root->OnEvent(ftxui::Event::Escape));
  static_cast<void>(root->OnEvent(ftxui::Event::Character('r')));

  CHECK_FALSE(app.inline_error().empty());
  CHECK(app.session() == initial_session);
  CHECK(screen_plain_text(render_to_screen(root->Render())).find("Error:") !=
        std::string::npos);

  // Restore valid turn budget "15", exit settings, and press r to apply.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('e')));
  static_cast<void>(root->OnEvent(ftxui::Event::End));
  for (int i = 0; i < 10; ++i) {
    static_cast<void>(root->OnEvent(ftxui::Event::Backspace));
  }
  send_text(root, "15");
  static_cast<void>(root->OnEvent(ftxui::Event::Escape));
  static_cast<void>(root->OnEvent(ftxui::Event::Character('r')));

  CHECK(app.inline_error().empty());
  CHECK_FALSE(app.settings_dirty());
  REQUIRE(app.session() != nullptr);
  CHECK(app.session() != initial_session);
  CHECK(app.session()->config().model == "qrs-new-model");
  CHECK(app.session()->world().seed() == 77U);
  CHECK(app.session()->config().turn_budget == 15U);

  // Reroll (n) advances seed and creates a fresh session.
  const auto before_reroll = app.session();
  static_cast<void>(root->OnEvent(ftxui::Event::Character('n')));
  REQUIRE(app.session() != nullptr);
  CHECK(app.session() != before_reroll);
  CHECK(app.session()->world().seed() == 78U);

  // Ctrl+C quits even while guidance input is open.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('g')));
  REQUIRE(app.guidance_open());
  static_cast<void>(root->OnEvent(ftxui::Event::CtrlC));
  CHECK(app.ready_to_exit());
}
