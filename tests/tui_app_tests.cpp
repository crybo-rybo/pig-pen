/// @file tui_app_tests.cpp
/// @brief Headless FTXUI rendering and interaction tests for TuiApp.

#include "ui/tui_app.hpp"

#include "agent/session.hpp"
#include "core/config.hpp"
#include "core/events.hpp"
#include "ui/scroll_view.hpp"
#include "world/world.hpp"

#include <catch2/catch_test_macros.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/dom/node.hpp>
#include <ftxui/screen/color.hpp>
#include <ftxui/screen/screen.hpp>

#include <chrono>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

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

[[nodiscard]] std::shared_ptr<pigpen::agent::Session>
make_test_session(const std::filesystem::path &log_dir,
                  const std::uint64_t seed = 42) {
  pigpen::core::Config config;
  config.model = "test-model";
  config.seed = seed;
  auto created = pigpen::agent::Session::create(config, log_dir);
  REQUIRE(created.has_value());
  return std::move(*created);
}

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

TEST_CASE(
    "world grid renders axes, blob, items, fog-of-war, and look/eat effects") {
  TempDirGuard temp{tui_test_log_dir()};
  pigpen::ui::TuiApp app(make_test_session(temp.path, 42));

  const auto pane = render_to_screen(app.render_world_pane(), 34, 22);
  const auto text = screen_plain_text(pane);

  CHECK(text.find("9 ") != std::string::npos);
  CHECK(text.find("0 ") != std::string::npos);
  CHECK(text.find("0 1 2 3 4 5 6 7 8 9") != std::string::npos);
  CHECK(text.find('@') != std::string::npos);
  CHECK(text.find("Pos: (5,5)") != std::string::npos);
  CHECK(text.find("b:+1") != std::string::npos);
  CHECK(text.find("T:+10") != std::string::npos);
  CHECK(text.find("x:-5") != std::string::npos);

  const int row_y9 = 2;
  const int row_y5 = row_y9 + (9 - 5);
  const int col_x5 = 3 + 2 * 5 + 1;
  const int col_x0 = 3 + 2 * 0 + 1;

  // Spawn cell (5,5) is observed and holds '@', never dimmed.
  const auto &spawn_pixel = pane.PixelAt(col_x5, row_y5);
  CHECK(spawn_pixel.character == "@");
  CHECK_FALSE(spawn_pixel.dim);

  // Corner (0,9) is unobserved at start and must be visibly dimmed.
  CHECK(pane.PixelAt(col_x0, row_y9).dim);

  // Trigger a live look-north animation effect from (5,5) and verify the ray
  // cells (x=5, y=6..9) get highlighted while south cells do not.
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

  // Advance into an eat effect at (5,5) and verify transient eat highlight.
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

TEST_CASE("tab switching cycles Transcript, Event Log, and Stats") {
  TempDirGuard temp{tui_test_log_dir()};
  pigpen::ui::TuiApp app(make_test_session(temp.path, 7));
  const auto root = app.component();

  CHECK(app.active_tab() == pigpen::ui::TuiTab::transcript);

  static_cast<void>(root->OnEvent(ftxui::Event::Character('2')));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::event_log);
  CHECK(screen_plain_text(render_to_screen(root->Render()))
            .find("No decoded tool events") != std::string::npos);

  static_cast<void>(root->OnEvent(ftxui::Event::Character('3')));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::stats);
  const auto stats_output = screen_plain_text(render_to_screen(root->Render()));
  CHECK(stats_output.find("Run Stats") != std::string::npos);
  CHECK(stats_output.find("Run Config (CLI)") != std::string::npos);
  CHECK(stats_output.find("test-model") != std::string::npos);
  CHECK(stats_output.find(app.session()->metrics_path().filename().string()) !=
        std::string::npos);

  static_cast<void>(root->OnEvent(ftxui::Event::Character('1')));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::transcript);

  static_cast<void>(root->OnEvent(ftxui::Event::Tab));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::event_log);
  static_cast<void>(root->OnEvent(ftxui::Event::Tab));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::stats);
  static_cast<void>(root->OnEvent(ftxui::Event::Tab));
  CHECK(app.active_tab() == pigpen::ui::TuiTab::transcript);
}

TEST_CASE(
    "guidance input isolates global hotkeys and queues guidance on Enter") {
  TempDirGuard temp{tui_test_log_dir()};
  pigpen::ui::TuiApp app(make_test_session(temp.path));
  const auto root = app.component();

  static_cast<void>(root->OnEvent(ftxui::Event::Character('g')));
  REQUIRE(app.guidance_open());

  send_text(root, "qs23 +-");
  CHECK_FALSE(app.ready_to_exit());
  CHECK(app.active_tab() == pigpen::ui::TuiTab::transcript);
  CHECK(app.guidance_draft() == "qs23 +-");

  static_cast<void>(root->OnEvent(ftxui::Event::Escape));
  CHECK_FALSE(app.guidance_open());
  CHECK(app.session()->runner().guidance().empty());

  static_cast<void>(root->OnEvent(ftxui::Event::Character('g')));
  send_text(root, "check north for truffle");
  static_cast<void>(root->OnEvent(ftxui::Event::Return));
  CHECK_FALSE(app.guidance_open());
  REQUIRE(app.session()->runner().guidance().size() == 1U);
  CHECK(app.session()->runner().guidance().front().text ==
        "check north for truffle");

  // Ctrl+C quits even while guidance input is open.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('g')));
  REQUIRE(app.guidance_open());
  static_cast<void>(root->OnEvent(ftxui::Event::CtrlC));
  CHECK(app.ready_to_exit());
}

TEST_CASE("TuiApp stays open after the run finishes until the user quits") {
  TempDirGuard temp{tui_test_log_dir()};
  auto session = make_test_session(temp.path, 9);
  pigpen::ui::TuiApp app(session);
  const auto root = app.component();

  // Stopping transitions the idle session straight to finished.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('s')));
  static_cast<void>(app.tick(0.1));
  REQUIRE(session->runner().snapshot().state ==
          pigpen::core::RunState::finished);

  // The TUI must stay open so the user can inspect final score and log path.
  CHECK_FALSE(app.ready_to_exit());

  const auto finished_output =
      screen_plain_text(render_to_screen(root->Render()));
  CHECK(finished_output.find("FINISHED") != std::string::npos);
  CHECK(finished_output.find("Run finished") != std::string::npos);
  CHECK(finished_output.find("final score:") != std::string::npos);
  CHECK(finished_output.find("press q to quit") != std::string::npos);

  // Guidance cannot be opened once the episode has finished.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('g')));
  CHECK_FALSE(app.guidance_open());

  // Animation speed can still be adjusted and tabs inspected while paused.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('+')));
  CHECK(screen_plain_text(render_to_screen(root->Render())).find("2.0x") !=
        std::string::npos);

  // Pressing r without a restart factory is a no-op.
  CHECK(finished_output.find("[r] restart") == std::string::npos);
  static_cast<void>(root->OnEvent(ftxui::Event::Character('r')));
  CHECK(app.session() == session);

  // Pressing q exits immediately once finished.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('q')));
  CHECK(app.ready_to_exit());
}

TEST_CASE("pressing r after a finished run restarts with a fresh Session") {
  TempDirGuard temp{tui_test_log_dir()};
  auto first_session = make_test_session(temp.path, 11);
  const auto first_log_path = first_session->metrics_path();

  int factory_calls = 0;
  bool fail_next_restart = true;
  pigpen::ui::TuiApp app(
      first_session,
      [&]() -> std::expected<std::shared_ptr<pigpen::agent::Session>,
                             std::string> {
        ++factory_calls;
        if (fail_next_restart) {
          fail_next_restart = false;
          return std::unexpected("could not open metrics log");
        }
        return make_test_session(temp.path, 11);
      });
  const auto root = app.component();

  // Pressing r before the episode finishes does nothing.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('r')));
  CHECK(factory_calls == 0);
  CHECK(app.session() == first_session);

  // Change tab and speed, and finish the run.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('2')));
  static_cast<void>(root->OnEvent(ftxui::Event::Character('+')));
  static_cast<void>(root->OnEvent(ftxui::Event::Character('s')));
  static_cast<void>(app.tick(0.1));
  REQUIRE(first_session->runner().snapshot().state ==
          pigpen::core::RunState::finished);

  const auto finished_output =
      screen_plain_text(render_to_screen(root->Render()));
  CHECK(finished_output.find("press r to restart or q to quit") !=
        std::string::npos);
  CHECK(finished_output.find("[r] restart") != std::string::npos);

  // A failed restart keeps the finished session intact and surfaces the error.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('r')));
  CHECK(factory_calls == 1);
  CHECK(app.session() == first_session);
  CHECK(app.restart_error() == "could not open metrics log");
  CHECK(screen_plain_text(render_to_screen(root->Render()))
            .find("Restart error: could not open metrics log") !=
        std::string::npos);

  // A subsequent successful restart swaps in a fresh Session, clears the
  // error, and preserves the active tab and animation speed.
  static_cast<void>(root->OnEvent(ftxui::Event::Character('r')));
  CHECK(factory_calls == 2);
  CHECK(app.session() != first_session);
  CHECK(app.session()->metrics_path() != first_log_path);
  CHECK(app.session()->runner().snapshot().state ==
        pigpen::core::RunState::idle);
  CHECK(app.restart_error().empty());
  CHECK(app.active_tab() == pigpen::ui::TuiTab::event_log);
  CHECK(app.tick(0.2).redraw_needed);

  const auto restarted_output =
      screen_plain_text(render_to_screen(root->Render()));
  CHECK(restarted_output.find("Restart error:") == std::string::npos);
  CHECK(restarted_output.find("Run finished") == std::string::npos);
  CHECK(restarted_output.find("2.0x") != std::string::npos);
}

TEST_CASE("closed guidance ignores typing and Enter") {
  TempDirGuard temp{tui_test_log_dir()};
  pigpen::ui::TuiApp app(make_test_session(temp.path));
  const auto root = app.component();

  send_text(root, "xyz");
  static_cast<void>(root->OnEvent(ftxui::Event::Return));
  CHECK(app.session()->runner().guidance().empty());

  send_text(root, "xyzg");
  REQUIRE(app.guidance_open());
  CHECK(app.guidance_draft().empty());
  send_text(root, "look north");
  static_cast<void>(root->OnEvent(ftxui::Event::Return));
  REQUIRE(app.session()->runner().guidance().size() == 1U);
  CHECK(app.session()->runner().guidance().front().text == "look north");
}

TEST_CASE("scrolling tracks wrapped terminal rows across resize and new text") {
  pigpen::ui::ScrollView view(true);
  std::string message = "  abcdefghijklmnopqrstuv";
  const auto render = [&](int width) {
    return screen_plain_text(render_to_screen(view.render([&](int columns) {
      return pigpen::ui::wrapped_text(message, columns);
    }),
                                              width, 2));
  };

  // Six text columns plus one for the scrollbar.
  CHECK(render(7).contains("mnop"));
  view.jump(false);
  CHECK(render(7).contains("  abcd"));
  view.scroll(1);
  CHECK(render(7).starts_with("efghij"));
  message += "wxyz12";
  CHECK(render(7).starts_with("efghij"));
  view.jump(true);
  CHECK(render(7).contains("wxyz12"));
  CHECK(render(13).contains("klmnopqrstuv"));
}

TEST_CASE("wrapping keeps both cells of a wide character on the same row") {
  const auto screen =
      render_to_screen(pigpen::ui::wrapped_text("abc界d", 4), 4, 2);
  CHECK(screen_plain_text(screen).starts_with("abc "));
  CHECK(screen.PixelAt(0, 1).character == "界");
  CHECK(screen.PixelAt(2, 1).character == "d");
}
