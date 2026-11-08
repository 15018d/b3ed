// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Палитра команд (Ctrl+Shift+P): нечёткий поиск по всем командам реестра.
//
// Всё — команды, без особых случаев:
//  * поле ввода — обычный EditorWidget (движение по словам, выделение, буфер обмена, undo);
//  * навигация — команды palette.select_next/previous, palette.accept, palette.cancel,
//    привязанные в кеймапе с контекстом overlay_visible (пользователь может перепривязать);
//  * палитра — провайдер контекста: overlay_visible, overlay_name ("command_palette").
//
// Список: заголовок с подсветкой совпавших символов и сочетание клавиш из текущего
// кеймапа; при пустом запросе первыми — недавно выполненные команды.

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "commands/command_registry.hpp"
#include "core/fuzzy.hpp"
#include "core/signal.hpp"
#include "ui/editor_widget.hpp"
#include "ui/keymap.hpp"
#include "ui/widget.hpp"

namespace b3ed::ui {

class CommandPalette final : public Widget, public ContextProvider {
public:
    static constexpr std::size_t kMaxRecent = 20;

    CommandPalette(commands::CommandRegistry& registry, const Keymap& keymap, FontMeasurer& measurer,
                   render::GlyphCache& glyphs, Clipboard& clipboard);

    void open();
    void close();
    bool is_open() const noexcept { return open_; }

    // Разместить палитру в окне (сверху по центру) — её bounds становятся панелью.
    void place(const render::Rect& window);

    // ---- навигация (вызываются командами palette.*)
    void move_selection(int delta);
    void move_page(int direction);
    // Выбранная команда (и закрыть палитру); nullopt — список пуст.
    std::optional<std::string> accept();

    EditorWidget& input() noexcept { return *input_; }
    std::size_t item_count() const noexcept { return items_.size(); }
    std::size_t selected() const noexcept { return selected_; }
    const std::string& item_name(std::size_t i) const { return items_[i].name; }

    // Выбор мышью: палитра сообщает команду наружу (выполняет приложение).
    std::function<void(const std::string&)> on_mouse_accept;

    // ---- Widget
    void layout() override;
    void paint(PaintContext& ctx) override;
    std::uint64_t content_revision() const override { return revision_; }
    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    bool on_wheel(const platform::WheelEvent& e) override;

    // ---- ContextProvider
    std::optional<bool> evaluate(const ContextCondition& c) const override;
    std::vector<std::string> keys() const override;

private:
    struct Item {
        std::string name;
        std::string title;
        std::string shortcut;
        FuzzyMatch match;
    };

    void refilter();
    float row_height() const;
    std::size_t visible_rows() const;
    void ensure_selected_visible();
    void remember(const std::string& name);

    commands::CommandRegistry* registry_;
    const Keymap* keymap_;
    FontMeasurer* measurer_;
    std::shared_ptr<Document> input_doc_;
    EditorWidget* input_;  // ребёнок
    Connection input_changed_;
    std::vector<Item> items_;
    std::vector<std::string> recent_;  // недавние команды, последняя — первой
    std::size_t selected_ = 0;
    std::size_t scroll_ = 0;  // первый видимый элемент
    bool open_ = false;
    std::uint64_t revision_ = 1;
};

}  // namespace b3ed::ui
