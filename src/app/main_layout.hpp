// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Корень окна:
//   ┌──────────────────────────────────────┐
//   │ меню                                 │
//   ├──────────┬┬──────────────────────────┤
//   │ дерево   ││ группы вкладок (сплиты)  │
//   │ проекта  ││                          │
//   ├──────────┴┴──────────────────────────┤
//   │ строка состояния                     │
//   └──────────────────────────────────────┘
// Меню и боковую панель можно скрыть; ширина панели меняется перетаскиванием границы.

#include "ui/split_layout.hpp"
#include "ui/menu.hpp"
#include "ui/status_bar.hpp"
#include "ui/tree_view.hpp"
#include "ui/widget.hpp"

namespace b3ed::app {

class MainLayout final : public ui::Widget {
public:
    explicit MainLayout(ui::FontMeasurer& measurer);

    ui::MenuBar& menu_bar() noexcept { return *menu_bar_; }
    ui::TreeView& sidebar() noexcept { return *sidebar_; }
    ui::SplitLayout& split() noexcept { return *split_; }
    ui::StatusBar& status_bar() noexcept { return *status_; }

    void set_menu_bar_visible(bool visible);
    void set_sidebar_visible(bool visible);
    bool sidebar_visible() const noexcept { return sidebar_->visible(); }
    void set_sidebar_width(float px);  // ограничивается так, чтобы редактору осталось место
    float sidebar_width() const noexcept { return sidebar_width_; }

    void layout() override;

private:
    ui::FontMeasurer* measurer_;
    ui::MenuBar* menu_bar_;
    ui::TreeView* sidebar_;
    ui::Splitter* splitter_;
    ui::SplitLayout* split_;
    ui::StatusBar* status_;
    float sidebar_width_ = 260;
};

}  // namespace b3ed::app
