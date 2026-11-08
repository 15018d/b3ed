// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Полоса вкладок: заголовки (с уточнением для одноимённых файлов), ● у изменённых,
// × при наведении, прокрутка колесом при переполнении (активная — всегда видна).
//
// Мышь: левая кнопка — выбрать, по × или средней кнопкой — закрыть, двойной щелчок
// по пустому месту — новый файл. Что это значит, решает владелец через колбэки.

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

    // Индекс вкладки под точкой окна (для тестов и контекстного меню).
    std::optional<std::size_t> tab_at(float x, float y) const;
    bool over_close_button(std::size_t tab, float x, float y) const;

    void layout() override;
    void paint(PaintContext& ctx) override;
    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    bool on_wheel(const platform::WheelEvent& e) override;
    void on_hover(const platform::MouseMoveEvent& e) override;
    void on_hover_leave() override;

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
};

}  // namespace b3ed::ui
