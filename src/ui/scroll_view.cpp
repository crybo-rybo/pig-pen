/// @file scroll_view.cpp
#include "ui/scroll_view.hpp"

#include <ftxui/dom/node.hpp>
#include <ftxui/screen/string.hpp>
#include <ftxui/util/autoreset.hpp>

#include <algorithm>
#include <memory>
#include <sstream>
#include <utility>

namespace pigpen::ui {

void ScrollView::scroll(const int lines) {
  // Keep consecutive pages overlapping even on short terminals.
  const int step = std::max(1, height_ - 1);
  top_ = std::clamp(top_ + std::clamp(lines, -step, step), 0, max_top_);
  follow_ = lines > 0 && top_ == max_top_;
}

void ScrollView::jump(const bool end) {
  follow_ = end;
  top_ = end ? max_top_ : 0;
}

// FTXUI's yframe centers a focused element. Here a single element may span
// several screens, so position the content by its measured terminal height.
class ScrollView::Viewport final : public ftxui::Node {
public:
  Viewport(ScrollView &view, Content content)
      : view_(view), content_(std::move(content)) {}

  void ComputeRequirement() override { requirement_ = {}; }

  void SetBox(ftxui::Box box) override {
    Node::SetBox(box);
    const int width = std::max(1, box.x_max - box.x_min);
    if (width != width_) {
      width_ = width;
      children_ = {ftxui::vscroll_indicator(content_(width))};
      children_.front()->ComputeRequirement();
    }

    const int height = children_.front()->requirement().min_y;
    view_.height_ = std::max(1, box.y_max - box.y_min + 1);
    view_.max_top_ = std::max(0, height - view_.height_);
    view_.top_ =
        view_.follow_ ? view_.max_top_ : std::min(view_.top_, view_.max_top_);
    box.y_min -= view_.top_;
    box.y_max = box.y_min + height - 1;
    children_.front()->SetBox(box);
  }

  void Render(ftxui::Screen &screen) override {
    const ftxui::AutoReset<ftxui::Box> clip(
        &screen.stencil, ftxui::Box::Intersection(screen.stencil, box_));
    Node::Render(screen);
  }

private:
  ScrollView &view_;
  Content content_;
  int width_{};
};

ftxui::Element ScrollView::render(Content content) {
  return std::make_shared<Viewport>(*this, std::move(content));
}

ftxui::Element wrapped_text(const std::string &value, const int width) {
  using namespace ftxui;
  if (!value.contains('\n') && string_width(value) <= width) {
    return text(value);
  }

  Elements rows;
  std::istringstream input(value);
  for (std::string line; std::getline(input, line);) {
    const auto cells = Utf8ToGlyphs(line);
    const auto columns = static_cast<std::size_t>(std::max(2, width));
    std::size_t start = 0;
    do {
      auto end = std::min(start + columns, cells.size());
      if (end < cells.size()) {
        // A wide glyph reserves its second cell with an empty string.
        if (cells[end].empty()) {
          --end;
        }
        for (auto i = end; i > start + 1; --i) {
          if (cells[i - 1] == " " && cells[i - 2] != " ") {
            end = i;
            break;
          }
        }
      }
      std::string row;
      for (; start < end; ++start) {
        row += cells[start];
      }
      rows.push_back(text(std::move(row)));
    } while (start < cells.size());
  }
  return vbox(std::move(rows));
}

} // namespace pigpen::ui
