/// @file scroll_view.hpp
/// @brief Vertical scrolling in terminal rows, independent of message
/// boundaries.
#pragma once

#include <ftxui/dom/elements.hpp>

#include <functional>
#include <string>

namespace pigpen::ui {

/// One scroll position per tab. A live view follows new output until scrolled.
class ScrollView {
public:
  explicit ScrollView(bool follow) : follow_(follow) {}

  [[nodiscard]] bool following() const noexcept { return follow_; }
  void scroll(int lines);
  void jump(bool end);

  /// Build the content at the width assigned by FTXUI, excluding the scrollbar.
  using Content = std::function<ftxui::Element(int)>;
  [[nodiscard]] ftxui::Element render(Content content);

private:
  class Viewport;
  bool follow_;
  int top_{};
  int max_top_{};
  int height_{};
};

/// Wrap even compact JSON and long words, preserving explicit line breaks.
[[nodiscard]] ftxui::Element wrapped_text(const std::string &value, int width);

} // namespace pigpen::ui
