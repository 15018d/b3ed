// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/main_layout.hpp"

#include <algorithm>
#include <cmath>

namespace b3ed::app {

MainLayout::MainLayout(ui::FontMeasurer& measurer, ui::FontMeasurer& ui_measurer,
                       render::GlyphCache& glyphs, ui::Clipboard& clipboard)
    : measurer_(&measurer),
      menu_bar_(add_child(std::make_unique<ui::MenuBar>(ui_measurer))),
#if B3ED_WITH_TOOLS
      sidebar_(add_child(std::make_unique<ui::TreeView>(ui_measurer))),
      splitter_(add_child(std::make_unique<ui::Splitter>())),
#endif
      split_(add_child(std::make_unique<ui::SplitLayout>(ui_measurer))),
      status_(add_child(std::make_unique<ui::StatusBar>(ui_measurer))),
      find_(add_child(std::make_unique<ui::FindPanel>(measurer, glyphs, clipboard))),
#if B3ED_WITH_TOOLS
      terminal_(add_child(std::make_unique<ui::TerminalView>(measurer, clipboard))),
#endif
      dock_splitter_(add_child(std::make_unique<ui::Splitter>())),
      output_(add_child(std::make_unique<ui::OutputPanel>(measurer, glyphs, clipboard))),
      document_splitter_(add_child(std::make_unique<ui::Splitter>())),
      document_(add_child(std::make_unique<ui::OutputPanel>(measurer, glyphs, clipboard))) {
#if B3ED_WITH_TOOLS
    splitter_->on_drag = [this](float x, float /*y*/) { set_sidebar_width(x - bounds().x); };
    terminal_->set_visible(false); dock_splitter_->set_visible(false);
#endif
    dock_splitter_->on_drag = [this](float /*x*/, float y) {
        if (output_->visible()) {
            output_height_ = output_->bounds().bottom() - y;
            layout();
#if B3ED_WITH_TOOLS
        } else {
            set_terminal_height(terminal_->bounds().bottom() - y);
#endif
        }
    };
    dock_splitter_->set_visible(false);
    document_splitter_->set_direction(ui::Splitter::Direction::Columns);
    document_splitter_->set_visible(false);
    document_splitter_->on_drag = [this](float x, float /*y*/) {
        document_width_cells_ = (document_->bounds().right() - x) / measurer_->cell_width();
        layout();
    };
#if B3ED_WITH_TOOLS
    sidebar_->set_visible(false);
    splitter_->set_visible(false);
#endif
}

void MainLayout::set_menu_bar_visible(bool visible) {
    if (visible == menu_bar_->visible()) return;
    menu_bar_->set_visible(visible);
    layout();
}

#if B3ED_WITH_TOOLS
void MainLayout::set_sidebar_visible(bool visible) {
    if (visible == sidebar_->visible()) return;
    sidebar_->set_visible(visible);
    splitter_->set_visible(visible);
    layout();
}

#endif
void MainLayout::set_find_panel_visible(bool visible) {
    find_->set_visible(visible);
    layout();
}

#if B3ED_WITH_TOOLS
void MainLayout::set_sidebar_width(float px) {
    sidebar_width_ = px;
    layout();
}

void MainLayout::set_terminal_visible(bool visible) {
    if (visible) output_->set_visible(false);
    terminal_->set_visible(visible); dock_splitter_->set_visible(visible || output_->visible()); layout();
}
void MainLayout::set_terminal_height(float height) { terminal_height_ = height; layout(); }
#endif
void MainLayout::set_output_panel_visible(bool visible) {
#if B3ED_WITH_TOOLS
    if (visible) terminal_->set_visible(false);
#endif
    output_->set_visible(visible); dock_splitter_->set_visible(visible); layout();
}
void MainLayout::set_document_panel_visible(bool visible) {
    document_->set_visible(visible);
    document_splitter_->set_visible(visible);
    layout();
}

void MainLayout::layout() {
    const render::Rect& b = bounds();
    const float cell = measurer_->cell_width();
    float top = b.y;
    if (menu_bar_->visible()) {
        const float mh = menu_bar_->preferred_height();
        menu_bar_->set_bounds({b.x, top, b.w, mh});
        top += mh;
    }
    const float sh = status_->preferred_height();
    const float fh = find_->visible() ? find_->preferred_height(b.w) : 0;
    const float middle_h = std::max(0.0F, b.bottom() - sh - fh - top);
    status_->set_bounds({b.x, b.bottom() - sh, b.w, sh});
    if (find_->visible()) find_->set_bounds({b.x, b.bottom() - sh - fh, b.w, fh});
#if B3ED_WITH_TOOLS
    float left = b.x;
    if (sidebar_->visible()) {
        // Ширина: не уже 10 ячеек и не шире, чем оставляет редактору 20 ячеек.
        const float minimum_content = cell * (document_->visible() ? 44.0F : 20.0F);
        sidebar_width_ = std::round(
            std::clamp(sidebar_width_, cell * 10, std::max(cell * 10, b.w - minimum_content)));
        const float split = std::max(2.0F, std::round(cell * 0.35F));
        sidebar_->set_bounds({left, top, sidebar_width_, middle_h});
        splitter_->set_bounds({left + sidebar_width_, top, split, middle_h});
        left += sidebar_width_ + split;
    }
#else
    const float left = b.x;
#endif
    float editor_height = middle_h;
    float width = std::max(0.0F, b.right() - left);
#if B3ED_WITH_TOOLS
    const bool show_terminal = terminal_->visible() && !output_->visible();
    ui::Widget* const dock = show_terminal ? static_cast<ui::Widget*>(terminal_) : output_;
    const float dock_height = show_terminal ? terminal_height_ : output_height_;
#else
    ui::Widget* const dock = output_;
    const float dock_height = output_height_;
#endif
    if (dock->visible()) {
        const float separator = std::max(3.0F, std::round(measurer_->line_height() * 0.25F));
        const float maximum = std::max(0.0F, middle_h - (measurer_->line_height() * 3) - separator);
        const float minimum = std::min(maximum, output_->visible() && output_->form() ? output_->preferred_height() : measurer_->line_height() * 5);
        const float height = std::clamp(dock_height, minimum, maximum);
        editor_height = std::max(0.0F, middle_h - height - separator);
        dock_splitter_->set_direction(ui::Splitter::Direction::Rows);
        dock_splitter_->set_bounds({left, top + editor_height, width, separator});
        dock->set_bounds({left, top + editor_height + separator, width, height});
    }
    if (document_->visible()) {
        const float separator = std::max(3.0F, std::round(cell * 0.35F));
        const float maximum = std::max(0.0F, width - (cell * 20) - separator);
        const float preview =
            std::clamp(document_width_cells_ * cell, std::min(maximum, cell * 24), maximum);
        width = std::max(0.0F, width - preview - separator);
        document_splitter_->set_bounds({left + width, top, separator, editor_height});
        document_->set_bounds({left + width + separator, top, preview, editor_height});
    }
    split_->set_bounds({left, top, width, editor_height});
}

}  // namespace b3ed::app
