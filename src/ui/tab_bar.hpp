// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Полоса вкладок: заголовки (с уточнением для одноимённых файлов), ● у изменённых,
// × при наведении, прокрутка колесом при переполнении (активная — всегда видна).
//
// Мышь: левая кнопка — выбрать, по × или средней кнопкой — закрыть, двойной щелчок
// по пустому месту — новый файл. Протянуть вкладку — перетаскивание: полоса сообщает
// положение мыши (в координатах окна), а куда её можно бросить, решает владелец.

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "ui/widget.hpp"

namespace b3ed::ui {

struct TabInfo {
    std::string title;
    std::string detail = {};  // NOLINT(readability-redundant-member-init): GCC -Wmissing-field-initializers
                              // приглушённое уточнение (каталог одноимённого файла)
    bool modified = false;
    std::string path = {};
    friend bool operator==(const TabInfo&, const TabInfo&) = default;
};

class TabBar final : public Widget {
public:
    explicit TabBar(FontMeasurer& measurer) : measurer_(&measurer) {}

    void set_tabs(std::vector<TabInfo> tabs, std::size_t active);
    // Подсветка активной вкладки акцентом (группа в фокусе).
    void set_focused_group(bool focused);
    float preferred_height() const;

    std::function<void(std::size_t)> on_select;
    std::function<void(std::size_t)> on_close;
    std::function<void()> on_new;
    // Перетаскивание вкладки: on_drag — при каждом движении (мышь сдвинулась дальше
    // порога), on_drop — при отпускании после перетаскивания.
    std::function<void(std::size_t tab, float x, float y)> on_drag;
    std::function<void(std::size_t tab, float x, float y)> on_drop;
    std::function<void()> on_drag_cancel;  // снять внешнюю подсветку цели, без drop
    bool dragging() const noexcept { return drag_ && drag_->active; }
    // Отменить жест, включая нажатие до порога. Отпускание после отмены не вызывает drop.
    bool cancel_drag();

    // Куда встанет вкладка, брошенная в точке x: индекс 0..size() (между вкладками).
    std::size_t insertion_index(float x) const;
    // Полоса-маркер места вставки (для подсветки при перетаскивании).
    render::Rect insertion_marker(std::size_t index) const;

    // Индекс вкладки под точкой окна (для тестов и контекстного меню).
    std::optional<std::size_t> tab_at(float x, float y) const;
    bool over_close_button(std::size_t tab, float x, float y) const;

    void layout() override;
    void paint(PaintContext& ctx) override;
    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    void on_mouse_drag(const platform::MouseMoveEvent& e) override;
    void on_mouse_up(const platform::MouseButtonEvent& e) override;
    void on_mouse_cancel() override { cancel_drag(); }
    bool on_wheel(const platform::WheelEvent& e) override;
    void on_hover(const platform::MouseMoveEvent& e) override;
    void on_hover_leave() override;
    std::optional<Clock::time_point> next_tick() const override { return tip_due_; }
    void tick(Clock::time_point now) override;
    std::string_view tooltip() const override;

private:
    struct Slot {
        float x = 0;  // от начала полосы, без учёта прокрутки
        float w = 0;
    };
    void measure();
    void ensure_active_visible();
    float close_size() const;
    render::Rect tab_rect(std::size_t i) const;
    render::Rect close_rect(std::size_t i) const;
    float content_width() const { return slots_.empty() ? 0 : slots_.back().x + slots_.back().w; }

    FontMeasurer* measurer_;
    std::vector<TabInfo> tabs_;
    std::vector<Slot> slots_;
    std::size_t active_ = 0;
    bool focused_group_ = true;
    float scroll_ = 0;
    std::optional<std::size_t> hover_;
    bool hover_close_ = false;
    std::optional<Clock::time_point> tip_due_;
    bool tip_visible_ = false;
    struct Drag {
        std::size_t tab = 0;
        float x = 0;  // где нажали
        float y = 0;
        bool active = false;  // мышь ушла дальше порога — это перетаскивание, а не щелчок
    };
    std::optional<Drag> drag_;
};

}  // namespace b3ed::ui
