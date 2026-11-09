// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/main_layout.hpp"

#include <algorithm>
#include <cmath>

namespace b3ed::app {

MainLayout::MainLayout(ui::FontMeasurer& measurer, render::GlyphCache& glyphs, ui::Clipboard& clipboard)
    : measurer_(&measurer),
      menu_bar_(add_child(std::make_unique<ui::MenuBar>(measurer))),
      sidebar_(add_child(std::make_unique<ui::TreeView>(measurer))),
      splitter_(add_child(std::make_unique<ui::Splitter>())),
      split_(add_child(std::make_unique<ui::SplitLayout>(measurer))),
      status_(add_child(std::make_unique<ui::StatusBar>())),
      find_(add_child(std::make_unique<ui::FindPanel>(measurer, glyphs, clipboard))) {
    splitter_->on_drag = [this](float x, float /*y*/) { set_sidebar_width(x - bounds().x); };
    sidebar_->set_visible(false);
    splitter_->set_visible(false);
}

void MainLayout::set_menu_bar_visible(bool visible) {
    if (visible == menu_bar_->visible()) return;
    menu_bar_->set_visible(visible);
    layout();
}

void MainLayout::set_sidebar_visible(bool visible) {
    if (visible == sidebar_->visible()) return;
    sidebar_->set_visible(visible);
    splitter_->set_visible(visible);
    layout();
}

void MainLayout::set_find_panel_visible(bool visible) {
    find_->set_visible(visible);
    layout();
}

void MainLayout::set_sidebar_width(float px) {
    sidebar_width_ = px;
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
    const float sh = std::round(measurer_->line_height() * 1.25F);
    const float fh = find_->visible() ? find_->preferred_height() : 0;
    const float middle_h = std::max(0.0F, b.bottom() - sh - fh - top);
    status_->set_bounds({b.x, b.bottom() - sh, b.w, sh});
    if (find_->visible()) find_->set_bounds({b.x, b.bottom() - sh - fh, b.w, fh});
    float left = b.x;
    if (sidebar_->visible()) {
        // Ширина: не уже 10 ячеек и не шире, чем оставляет редактору 20 ячеек.
        sidebar_width_ = std::round(std::clamp(sidebar_width_, cell * 10, std::max(cell * 10, b.w - (cell * 20))));
        const float split = std::max(2.0F, std::round(cell * 0.35F));
        sidebar_->set_bounds({left, top, sidebar_width_, middle_h});
        splitter_->set_bounds({left + sidebar_width_, top, split, middle_h});
        left += sidebar_width_ + split;
    }
    split_->set_bounds({left, top, std::max(0.0F, b.right() - left), middle_h});
}

}  // namespace b3ed::app
