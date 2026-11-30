// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Группа редакторов: полоса вкладок + редакторы (виден активный). Основа сплитов:
// окно — сетка групп, у каждой свои вкладки.
//
// Группа не знает о файлах: заголовки вкладок даёт владелец (tab_provider), закрытие
// по × лишь запрашивается (on_close_requested) — владелец спросит про несохранённое.
// После закрытия активируется последняя использованная вкладка (как в VS Code).

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ui/editor_widget.hpp"
#include "ui/tab_bar.hpp"
#include "ui/widget.hpp"

namespace b3ed::ui {

class EditorGroup final : public Widget {
public:
    explicit EditorGroup(FontMeasurer& measurer);

    // Добавить редактор вкладкой (по умолчанию — справа от активной).
    // activate_now=false сохраняет текущую вкладку и фокус.
    EditorWidget& add(std::unique_ptr<EditorWidget> editor,
                      std::optional<std::size_t> index = std::nullopt, bool activate_now = true);
    // Переставить вкладку на место index (0..size(), в координатах до перестановки).
    void move(EditorWidget& editor, std::size_t index);
    // Убрать вкладку; активной становится последняя использованная.
    std::unique_ptr<EditorWidget> remove(EditorWidget& editor);
    // Сделать активным и передать ему фокус клавиатуры.
    void activate(EditorWidget& editor);
    void activate_index(std::size_t index);
    void cycle(int delta);  // соседняя вкладка по кругу

    EditorWidget* active() const noexcept { return mru_.empty() ? nullptr : mru_.front(); }
    const std::vector<EditorWidget*>& editors() const noexcept { return order_; }
    std::optional<std::size_t> index_of(const EditorWidget& editor) const;
    bool empty() const noexcept { return order_.empty(); }
    TabBar& tab_bar() noexcept { return *tabs_; }

    // Заголовки вкладок; refresh_tabs() перечитывает их (после правок, сохранений).
    void set_tab_provider(std::function<TabInfo(const EditorWidget&)> provider) { provider_ = std::move(provider); }
    void refresh_tabs();
    // Подсказка в пустой группе (строки, обычно — сочетания клавиш из кеймапа).
    void set_empty_hint(std::vector<std::string> lines);

    std::function<void(EditorWidget&)> on_close_requested;
    std::function<void()> on_new_requested;
    std::function<void()> on_clicked;  // щелчок по пустой группе — сделать её активной
    // Перетаскивание вкладки (координаты окна): куда её бросить, решает владелец.
    std::function<void(EditorWidget&, float x, float y)> on_tab_drag;
    std::function<void(EditorWidget&, float x, float y)> on_tab_drop;

    bool on_mouse_down(const platform::MouseButtonEvent& /*e*/) override {
        if (on_clicked) on_clicked();
        return false;
    }

    void layout() override;
    void paint(PaintContext& ctx) override;

private:
    void show_active();

    FontMeasurer* measurer_;
    TabBar* tabs_;
    std::vector<EditorWidget*> order_;  // порядок вкладок
    std::vector<EditorWidget*> mru_;    // недавно использованные: активный — первый
    std::function<TabInfo(const EditorWidget&)> provider_;
    std::vector<std::string> empty_hint_;
};

}  // namespace b3ed::ui
