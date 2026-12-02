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
    struct StartAction {
        std::string command;
        std::string title;
        std::string shortcut;
        friend bool operator==(const StartAction&, const StartAction&) = default;
    };
    void set_start_actions(std::vector<StartAction> actions);
    void move_start_selection(int direction);
    void accept_start_action();
    bool focusable() const override { return empty(); }
    enum class DiskNotice { None, Changed, Deleted };
    void set_disk_notice(DiskNotice notice);

    std::function<void(EditorWidget&)> on_close_requested;
    std::function<void()> on_new_requested;
    std::function<void()> on_clicked;
    std::function<void(std::string_view)> on_start_action;
    std::function<void(EditorWidget&)> on_compare;
    // Перетаскивание вкладки (координаты окна): куда её бросить, решает владелец.
    std::function<void(EditorWidget&, float x, float y)> on_tab_drag;
    std::function<void(EditorWidget&, float x, float y)> on_tab_drop;

    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    void on_mouse_up(const platform::MouseButtonEvent& e) override;
    void on_mouse_cancel() override { pressed_.reset(); }
    void on_hover(const platform::MouseMoveEvent& e) override;
    void on_hover_leave() override;

    void layout() override;
    void paint(PaintContext& ctx) override;

private:
    void show_active();
    std::optional<std::size_t> action_at(float x, float y) const;

    FontMeasurer* measurer_;
    TabBar* tabs_;
    std::vector<EditorWidget*> order_;  // порядок вкладок
    std::vector<EditorWidget*> mru_;    // недавно использованные: активный — первый
    std::function<TabInfo(const EditorWidget&)> provider_;
    std::vector<StartAction> start_actions_;
    std::vector<render::Rect> start_bounds_;
    DiskNotice disk_notice_ = DiskNotice::None;
    render::Rect notice_bounds_;
    render::Rect compare_bounds_;
    std::optional<std::size_t> pressed_;
    std::optional<std::size_t> hovered_;
    std::optional<std::size_t> start_selection_;
};

}  // namespace b3ed::ui
