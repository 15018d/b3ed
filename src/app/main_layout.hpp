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
//   │ панель поиска (когда открыта)        │
//   ├──────────────────────────────────────┤
//   │ строка состояния                     │
//   └──────────────────────────────────────┘
// Меню и боковую панель можно скрыть; ширина панели меняется перетаскиванием границы.

#include "ui/find_panel.hpp"
#if B3ED_WITH_TOOLS
#include "ui/terminal_view.hpp"
#endif
#include "ui/output_panel.hpp"
#include "ui/split_layout.hpp"
#include "ui/menu.hpp"
#include "ui/status_bar.hpp"
#if B3ED_WITH_TOOLS
#include "ui/tree_view.hpp"
#endif
#include "ui/widget.hpp"

namespace b3ed::app {

class MainLayout final : public ui::Widget {
public:
    MainLayout(ui::FontMeasurer& measurer, ui::FontMeasurer& ui_measurer,
               render::GlyphCache& glyphs, ui::Clipboard& clipboard);

    ui::MenuBar& menu_bar() noexcept { return *menu_bar_; }
#if B3ED_WITH_TOOLS
    ui::TreeView& sidebar() noexcept { return *sidebar_; }
#endif
    ui::SplitLayout& split() noexcept { return *split_; }
    ui::StatusBar& status_bar() noexcept { return *status_; }
    ui::FindPanel& find_panel() noexcept { return *find_; }
    void set_find_panel_visible(bool visible);
#if B3ED_WITH_TOOLS
    ui::TerminalView& terminal() noexcept { return *terminal_; }
    void set_terminal_visible(bool visible);
    void set_terminal_height(float height);
#endif
    ui::OutputPanel& output_panel() noexcept { return *output_; }
    void set_output_panel_visible(bool visible);
    ui::OutputPanel& document_panel() noexcept { return *document_; }
    void set_document_panel_visible(bool visible);

    void set_menu_bar_visible(bool visible);
#if B3ED_WITH_TOOLS
    void set_sidebar_visible(bool visible);
    bool sidebar_visible() const noexcept { return sidebar_->visible(); }
    void set_sidebar_width(float px);  // ограничивается так, чтобы редактору осталось место
    float sidebar_width() const noexcept { return sidebar_width_; }

#endif
    void layout() override;

private:
    ui::FontMeasurer* measurer_;
    ui::MenuBar* menu_bar_;
#if B3ED_WITH_TOOLS
    ui::TreeView* sidebar_;
    ui::Splitter* splitter_;
#endif
    ui::SplitLayout* split_;
    ui::StatusBar* status_;
    ui::FindPanel* find_ = nullptr;
#if B3ED_WITH_TOOLS
    float sidebar_width_ = 260;
    ui::TerminalView* terminal_;
    float terminal_height_ = 260;
#endif
    ui::Splitter* dock_splitter_;
    ui::OutputPanel* output_;
    float output_height_ = 260;
    ui::Splitter* document_splitter_;
    ui::OutputPanel* document_;
    float document_width_cells_ = 58;
};

}  // namespace b3ed::app
