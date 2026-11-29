/// @file main.cpp
/// @brief GUI entry point: SDL3/OpenGL/ImGui setup, theme, fonts, and loop.
///
/// Nothing application-specific lives here — panels, controls, and session
/// ownership belong to ui::AppUi, which this loop pumps and draws once per
/// frame.
#include "ui/app_ui.hpp"
#include "ui/embedded_fonts.hpp"
#include "ui/gui_options.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>

#include <algorithm>
#include <cstring>
#include <iostream>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace {

/// @brief Runs a cleanup callable at scope exit, in reverse declaration order.
template <typename Cleanup> class Defer final {
public:
  explicit Defer(Cleanup cleanup) : cleanup_(std::move(cleanup)) {}
  ~Defer() { cleanup_(); }
  Defer(const Defer &) = delete;
  Defer &operator=(const Defer &) = delete;

private:
  Cleanup cleanup_;
};

[[nodiscard]] double current_time_seconds() {
  constexpr auto nanoseconds_per_second = 1'000'000'000.0;
  return static_cast<double>(SDL_GetTicksNS()) / nanoseconds_per_second;
}

void print_usage(std::ostream &output, const std::string_view program) {
  output << "Usage: " << program << R"( [--model NAME] [options]

Open the pig-pen GUI, optionally creating and starting a session immediately.

Options:
  --model NAME    Populate the model field and auto-start
  --base-url URL  Populate the model endpoint field
                  (default: http://127.0.0.1:11434/v1)
  --prompts FILE  Populate the prompt file field. Every new session,
                  such as one from Reset, reads the file again
                  (default: the built-in text)
  --help          Show this help and exit

Values may also use --option=value. Without --model, the GUI opens idle
until you enter a model identifier in the top bar or Settings.
)";
}

/// @brief Reports an SDL failure on stderr and yields the error exit code.
[[nodiscard]] int sdl_failure(const std::string_view what) {
  std::cerr << what << ": " << SDL_GetError() << '\n';
  return 1;
}

/// @brief Loads an embedded TrueType font into @p atlas; falls back cleanly to
/// nullptr if allocation fails.
ImFont *add_embedded_font(ImFontAtlas &atlas,
                          const std::span<const unsigned char> ttf,
                          const float size_pixels) {
  auto *copy = IM_ALLOC(ttf.size());
  if (copy == nullptr) {
    return nullptr;
  }
  std::memcpy(copy, ttf.data(), ttf.size());
  ImFontConfig config{};
  config.FontDataOwnedByAtlas = true;
  return atlas.AddFontFromMemoryTTF(copy, static_cast<int>(ttf.size()),
                                    size_pixels, &config);
}

/// @brief Applies Pig Pen's slate dark theme and DPI scaling.
void apply_theme(ImGuiStyle &style, const float display_scale) {
  ImGui::StyleColorsDark(&style);

  style.WindowPadding = {12.0F, 10.0F};
  style.FramePadding = {8.0F, 5.0F};
  style.CellPadding = {6.0F, 5.0F};
  style.ItemSpacing = {8.0F, 6.0F};
  style.ItemInnerSpacing = {6.0F, 4.0F};
  style.ScrollbarSize = 11.0F;
  style.GrabMinSize = 10.0F;

  style.WindowBorderSize = 1.0F;
  style.ChildBorderSize = 1.0F;
  style.PopupBorderSize = 1.0F;
  style.FrameBorderSize = 1.0F;
  style.TabBorderSize = 0.0F;
  style.TabBarBorderSize = 1.0F;
  style.TabBarOverlineSize = 2.0F;
  style.WindowMenuButtonPosition = ImGuiDir_None;

  style.WindowRounding = 6.0F;
  style.ChildRounding = 6.0F;
  style.FrameRounding = 5.0F;
  style.PopupRounding = 6.0F;
  style.ScrollbarRounding = 6.0F;
  style.GrabRounding = 4.0F;
  style.TabRounding = 5.0F;

  auto *colors = style.Colors;
  colors[ImGuiCol_Text] = {0.91F, 0.94F, 0.97F, 1.00F};
  colors[ImGuiCol_TextDisabled] = {0.54F, 0.61F, 0.71F, 1.00F};
  colors[ImGuiCol_WindowBg] = {0.075F, 0.094F, 0.130F, 1.00F};
  colors[ImGuiCol_ChildBg] = {0.063F, 0.078F, 0.110F, 1.00F};
  colors[ImGuiCol_PopupBg] = {0.090F, 0.114F, 0.157F, 0.98F};
  colors[ImGuiCol_Border] = {0.175F, 0.220F, 0.295F, 0.85F};
  colors[ImGuiCol_BorderShadow] = {0.00F, 0.00F, 0.00F, 0.00F};

  colors[ImGuiCol_FrameBg] = {0.106F, 0.135F, 0.188F, 1.00F};
  colors[ImGuiCol_FrameBgHovered] = {0.145F, 0.184F, 0.251F, 1.00F};
  colors[ImGuiCol_FrameBgActive] = {0.165F, 0.215F, 0.295F, 1.00F};

  colors[ImGuiCol_TitleBg] = {0.063F, 0.078F, 0.110F, 1.00F};
  colors[ImGuiCol_TitleBgActive] = {0.075F, 0.094F, 0.130F, 1.00F};
  colors[ImGuiCol_TitleBgCollapsed] = {0.063F, 0.078F, 0.110F, 0.75F};
  colors[ImGuiCol_MenuBarBg] = {0.063F, 0.078F, 0.110F, 1.00F};

  colors[ImGuiCol_ScrollbarBg] = {0.063F, 0.078F, 0.110F, 0.60F};
  colors[ImGuiCol_ScrollbarGrab] = {0.210F, 0.265F, 0.355F, 1.00F};
  colors[ImGuiCol_ScrollbarGrabHovered] = {0.275F, 0.345F, 0.455F, 1.00F};
  colors[ImGuiCol_ScrollbarGrabActive] = {0.255F, 0.710F, 0.605F, 1.00F};

  colors[ImGuiCol_CheckMark] = {0.286F, 0.875F, 0.725F, 1.00F};
  colors[ImGuiCol_SliderGrab] = {0.255F, 0.745F, 0.630F, 1.00F};
  colors[ImGuiCol_SliderGrabActive] = {0.330F, 0.890F, 0.760F, 1.00F};

  colors[ImGuiCol_Button] = {0.137F, 0.176F, 0.243F, 1.00F};
  colors[ImGuiCol_ButtonHovered] = {0.192F, 0.247F, 0.337F, 1.00F};
  colors[ImGuiCol_ButtonActive] = {0.155F, 0.525F, 0.455F, 1.00F};

  colors[ImGuiCol_Header] = {0.137F, 0.176F, 0.243F, 1.00F};
  colors[ImGuiCol_HeaderHovered] = {0.192F, 0.247F, 0.337F, 1.00F};
  colors[ImGuiCol_HeaderActive] = {0.165F, 0.440F, 0.385F, 1.00F};

  colors[ImGuiCol_Separator] = {0.180F, 0.227F, 0.306F, 0.90F};
  colors[ImGuiCol_SeparatorHovered] = {0.286F, 0.875F, 0.725F, 0.78F};
  colors[ImGuiCol_SeparatorActive] = {0.286F, 0.875F, 0.725F, 1.00F};

  colors[ImGuiCol_ResizeGrip] = {0.255F, 0.745F, 0.630F, 0.20F};
  colors[ImGuiCol_ResizeGripHovered] = {0.286F, 0.875F, 0.725F, 0.65F};
  colors[ImGuiCol_ResizeGripActive] = {0.286F, 0.875F, 0.725F, 0.95F};

  colors[ImGuiCol_Tab] = {0.075F, 0.094F, 0.130F, 1.00F};
  colors[ImGuiCol_TabHovered] = {0.155F, 0.200F, 0.275F, 1.00F};
  colors[ImGuiCol_TabSelected] = {0.125F, 0.160F, 0.225F, 1.00F};
  colors[ImGuiCol_TabSelectedOverline] = {0.286F, 0.875F, 0.725F, 1.00F};
  colors[ImGuiCol_TabDimmed] = {0.068F, 0.086F, 0.120F, 1.00F};
  colors[ImGuiCol_TabDimmedSelected] = {0.106F, 0.135F, 0.188F, 1.00F};
  colors[ImGuiCol_TabDimmedSelectedOverline] = {0.220F, 0.560F, 0.480F, 0.75F};

  colors[ImGuiCol_DockingPreview] = {0.286F, 0.875F, 0.725F, 0.45F};
  colors[ImGuiCol_DockingEmptyBg] = {0.063F, 0.078F, 0.110F, 1.00F};

  colors[ImGuiCol_TableHeaderBg] = {0.106F, 0.135F, 0.188F, 1.00F};
  colors[ImGuiCol_TableBorderStrong] = {0.190F, 0.238F, 0.318F, 1.00F};
  colors[ImGuiCol_TableBorderLight] = {0.145F, 0.184F, 0.251F, 0.75F};
  colors[ImGuiCol_TableRowBg] = {0.00F, 0.00F, 0.00F, 0.00F};
  colors[ImGuiCol_TableRowBgAlt] = {0.115F, 0.145F, 0.200F, 0.35F};

  colors[ImGuiCol_TextSelectedBg] = {0.255F, 0.745F, 0.630F, 0.32F};
  colors[ImGuiCol_PlotHistogram] = {0.286F, 0.875F, 0.725F, 1.00F};

  style.ScaleAllSizes(display_scale);
  style.FontScaleDpi = display_scale;
}

} // namespace

int main(const int argc, char **argv) {
  const std::string_view program = argc > 0 ? argv[0] : "pig-pen";
  const std::vector<std::string_view> arguments(argv + (argc > 0 ? 1 : 0),
                                                argv + argc);
  const auto options = pigpen::ui::parse_gui_options(arguments);
  if (!options) {
    std::cerr << "option error: " << options.error() << "\n\n";
    print_usage(std::cerr, program);
    return 2;
  }
  if (options->help) {
    print_usage(std::cout, program);
    return 0;
  }

  if (!SDL_Init(SDL_INIT_VIDEO)) {
    return sdl_failure("Could not initialize SDL3");
  }
  const Defer quit_sdl{[] { SDL_Quit(); }};

#if defined(__APPLE__)
  constexpr auto glsl_version = "#version 150";
  constexpr auto context_flags = SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG;
  constexpr auto context_minor_version = 2;
#else
  constexpr auto glsl_version = "#version 330";
  constexpr auto context_flags = 0;
  constexpr auto context_minor_version = 3;
#endif
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, context_flags);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, context_minor_version);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

  const float display_scale =
      std::max(1.0F, SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()));
  constexpr float default_width = 1140.0F;
  constexpr float default_height = 690.0F;
  constexpr auto window_flags =
      SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
  auto *window = SDL_CreateWindow(
      "pig-pen", static_cast<int>(default_width * display_scale),
      static_cast<int>(default_height * display_scale), window_flags);
  if (window == nullptr) {
    return sdl_failure("Could not create the pig-pen window");
  }
  const Defer destroy_window{[window] { SDL_DestroyWindow(window); }};
  SDL_SetWindowMinimumSize(window, static_cast<int>(860.0F * display_scale),
                           static_cast<int>(540.0F * display_scale));
  SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);

  const auto gl_context = SDL_GL_CreateContext(window);
  if (gl_context == nullptr) {
    return sdl_failure("Could not create the OpenGL context");
  }
  const Defer destroy_gl_context{
      [gl_context] { SDL_GL_DestroyContext(gl_context); }};
  if (!SDL_GL_MakeCurrent(window, gl_context)) {
    return sdl_failure("Could not activate the OpenGL context");
  }
  if (!SDL_GL_SetSwapInterval(1)) {
    std::cerr << "Warning: could not enable vertical sync: " << SDL_GetError()
              << '\n';
  }

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  const Defer destroy_imgui{[] { ImGui::DestroyContext(); }};
  auto &io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  io.ConfigDpiScaleFonts = true;

  auto &style = ImGui::GetStyle();
  apply_theme(style, display_scale);

  // Load crisp proportional UI font first (becomes default), then monospace
  // for raw JSON payloads in the Event Log.
  if (add_embedded_font(*io.Fonts, pigpen::ui::ui_font_ttf(), 15.5F) ==
      nullptr) {
    io.Fonts->AddFontDefault();
  }
  static_cast<void>(
      add_embedded_font(*io.Fonts, pigpen::ui::mono_font_ttf(), 13.5F));

  if (!ImGui_ImplSDL3_InitForOpenGL(window, gl_context)) {
    std::cerr << "Could not initialize the ImGui SDL3 backend\n";
    return 1;
  }
  const Defer shutdown_sdl_backend{[] { ImGui_ImplSDL3_Shutdown(); }};
  if (!ImGui_ImplOpenGL3_Init(glsl_version)) {
    std::cerr << "Could not initialize the ImGui OpenGL backend\n";
    return 1;
  }
  const Defer shutdown_gl_backend{[] { ImGui_ImplOpenGL3_Shutdown(); }};

  // Declared after every guard so the session, and its log footer, is torn
  // down before the ImGui context it draws into.
  pigpen::ui::AppUi application{options->config, options->prompt_file};
  for (;;) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      ImGui_ImplSDL3_ProcessEvent(&event);
      if (event.type == SDL_EVENT_QUIT ||
          (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
           event.window.windowID == SDL_GetWindowID(window))) {
        return 0;
      }
    }
    if ((SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0U) {
      SDL_Delay(10);
      continue;
    }

    application.pump(current_time_seconds());

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    application.draw();

    ImGui::Render();
    int framebuffer_width{};
    int framebuffer_height{};
    if (!SDL_GetWindowSizeInPixels(window, &framebuffer_width,
                                   &framebuffer_height)) {
      return sdl_failure("Could not query the window size");
    }
    glViewport(0, 0, framebuffer_width, framebuffer_height);
    glClearColor(0.063F, 0.078F, 0.110F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    if (!SDL_GL_SwapWindow(window)) {
      return sdl_failure("Could not present the OpenGL frame");
    }
  }
}
