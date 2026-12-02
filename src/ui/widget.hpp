// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Каркас виджетов (retained mode).
//
// Widget — прямоугольник с дочерними виджетами, отрисовкой и событиями. Координаты —
// пиксели окна (как у событий платформы и рендера).
//
// WidgetHost — корень: раскладка, фокус клавиатуры, захват мыши (виджет, на котором
// нажали кнопку, получает протягивание до отпускания), всплывающие окна (автодополнение,
// подсказки: поверх, без фокуса, их может быть несколько), оверлей (палитра, диалоги —
// поверх всего, клик мимо закрывает), таймеры виджетов и признак перерисовки.
//
// Перерисовка: каждый виджет сообщает content_revision() (например, ревизию контроллера
// редактора); хост суммирует их — кадр рисуется только при реальных изменениях.

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "platform/window/window.hpp"
#include "render/renderer.hpp"
#include "render/text/glyph_cache.hpp"
#include "ui/font_measurer.hpp"
#include "ui/theme.hpp"

namespace b3ed::ui {

class WidgetHost;

// Ссылки намеренно: контекст живёт только на время отрисовки кадра.
// NOLINTBEGIN(cppcoreguidelines-avoid-const-or-ref-data-members)
struct PaintContext {
    render::Renderer& renderer;
    render::GlyphCache& glyphs;
    FontMeasurer& measurer;
    const EditorTheme& theme;
    std::chrono::steady_clock::time_point now;
};
// NOLINTEND(cppcoreguidelines-avoid-const-or-ref-data-members)

class Widget {
public:
    using Clock = std::chrono::steady_clock;

    Widget() = default;
    Widget(const Widget&) = delete;
    Widget& operator=(const Widget&) = delete;
    Widget(Widget&&) = delete;
    Widget& operator=(Widget&&) = delete;
    virtual ~Widget() = default;

    const render::Rect& bounds() const noexcept { return bounds_; }
    void set_bounds(const render::Rect& r);
    bool visible() const noexcept { return visible_; }
    void set_visible(bool v);
    bool contains(float x, float y) const noexcept;

    Widget* parent() const noexcept { return parent_; }
    WidgetHost* host() const noexcept { return host_; }
    template <class T>
    T* add_child(std::unique_ptr<T> child) {
        return static_cast<T*>(attach(std::move(child)));
    }
    // Убрать ребёнка из дерева (фокус, захват мыши и наведение внутри него сбрасываются).
    std::unique_ptr<Widget> remove_child(Widget& child);
    const std::vector<std::unique_ptr<Widget>>& children() const noexcept { return children_; }
    // Виджет — потомок ancestor (или он сам).
    bool is_within(const Widget& ancestor) const noexcept;

    // Самый глубокий видимый виджет под точкой (или nullptr).
    Widget* hit_test(float x, float y);

    // ---- переопределяемое
    virtual void layout() {}                       // расставить детей внутри bounds()
    virtual void paint(PaintContext& ctx);         // по умолчанию — дети
    virtual bool focusable() const { return false; }
    virtual platform::MouseCursor mouse_cursor() const { return platform::MouseCursor::Arrow; }
    virtual std::uint64_t content_revision() const { return 0; }
    // Ближайший момент, когда виджету нужен tick() (мигание, анимация, автопрокрутка).
    virtual std::optional<Clock::time_point> next_tick() const { return std::nullopt; }
    virtual void tick(Clock::time_point /*now*/) {}

    virtual bool on_mouse_down(const platform::MouseButtonEvent& /*e*/) { return false; }
    virtual void on_mouse_drag(const platform::MouseMoveEvent& /*e*/) {}
    virtual void on_mouse_up(const platform::MouseButtonEvent& /*e*/) {}
    // Прервать захват без отпускания: остановить жест, не выполнять drop/активацию.
    virtual void on_mouse_cancel() {}
    // Наведение (кнопки не нажаты): движение над виджетом и уход с него.
    virtual void on_hover(const platform::MouseMoveEvent& /*e*/) {}
    virtual void on_hover_leave() {}
    virtual std::string_view tooltip() const { return {}; }
    virtual bool on_wheel(const platform::WheelEvent& /*e*/) { return false; }
    virtual bool on_text(std::string_view /*text*/) { return false; }
    virtual bool on_text_editing(const platform::TextEditingEvent& /*e*/) { return false; }
    virtual void on_focus_changed(bool /*focused*/) {}
    virtual void on_activity() {}  // ввод с клавиатуры/мыши (например, сброс мигания каретки)

    bool focused() const noexcept;

protected:
    void paint_children(PaintContext& ctx);
    void request_redraw() const;

private:
    friend class WidgetHost;
    Widget* attach(std::unique_ptr<Widget> child);
    void set_host(WidgetHost* host);

    render::Rect bounds_;
    bool visible_ = true;
    Widget* parent_ = nullptr;
    WidgetHost* host_ = nullptr;
    std::vector<std::unique_ptr<Widget>> children_;
};

class WidgetHost {
public:
    explicit WidgetHost(std::unique_ptr<Widget> root);
    WidgetHost(const WidgetHost&) = delete;
    WidgetHost& operator=(const WidgetHost&) = delete;
    WidgetHost(WidgetHost&&) = delete;
    WidgetHost& operator=(WidgetHost&&) = delete;
    ~WidgetHost() = default;

    Widget& root() noexcept { return *root_; }
    void set_bounds(const render::Rect& r) { root_->set_bounds(r); }

    // ---- оверлей (палитра, меню, диалог): рисуется поверх и получает события первым;
    // клик мимо вызывает on_outside_click (обычно — закрыть). Вернёт true — клик поглощён,
    // false — после закрытия он достаётся виджету под мышью (щелчок по другому меню).
    using OutsideClick = std::function<bool(const platform::MouseButtonEvent&)>;
    void show_overlay(Widget& overlay, OutsideClick on_outside_click);
    void hide_overlay();
    Widget* overlay() const noexcept { return overlay_; }

    // ---- всплывающие окна (автодополнение, подсказки): рисуются над деревом виджетов
    // (под оверлеем), мышь — им первыми (где они есть), фокус не забирают. Закрывает владелец.
    void add_popup(Widget& popup);
    void remove_popup(Widget& popup);
    bool has_popup(const Widget& popup) const;

    // ---- фокус
    void set_focus(Widget* w);
    Widget* focus() const noexcept { return focus_; }

    // ---- события (true — обработано)
    bool mouse_button(const platform::MouseButtonEvent& e);
    // Например, при потере фокуса окна. Получатель извещается после снятия захвата.
    void cancel_mouse();
    // Отменить только захват внутри указанного поддерева (перед скрытием/отсоединением).
    void cancel_mouse(const Widget& subtree);
    // Захват имеет приоритет; без него заново проверяем точку после смены раскладки/оверлея.
    platform::MouseCursor mouse_cursor() const;
    bool mouse_move(const platform::MouseMoveEvent& e);
    void mouse_leave();  // мышь ушла из окна
    bool wheel(const platform::WheelEvent& e);
    bool text(std::string_view text);
    bool text_editing(const platform::TextEditingEvent& e);
    void activity();  // ввод пользователя — для мигания каретки и т. п.

    void paint(PaintContext& ctx);

    // ---- перерисовка и таймеры
    void request_redraw() noexcept { ++revision_; }
    // Виджет уходит из дерева: забыть ссылки на него и его потомков.
    void forget(const Widget& subtree);
    std::uint64_t revision() const;  // меняется при любом видимом изменении
    std::optional<Widget::Clock::time_point> next_tick() const;
    void tick(Widget::Clock::time_point now);

private:
    std::unique_ptr<Widget> root_;
    Widget* overlay_ = nullptr;
    std::vector<Widget*> popups_;  // последний — верхний
    // Виджет под точкой: оверлей, затем всплывающие окна (сверху вниз), затем дерево.
    Widget* hit(float x, float y) const;
    bool can_capture(const Widget& widget) const;
    OutsideClick on_outside_click_;
    Widget* focus_ = nullptr;
    Widget* captured_ = nullptr;  // получает протягивание до отпускания своей кнопки
    platform::MouseButton captured_button_ = platform::MouseButton::Left;
    struct PointerPosition {
        float x;
        float y;
    };
    std::optional<PointerPosition> pointer_;
    Widget* hovered_ = nullptr;   // под мышью (для on_hover_leave)
    std::uint64_t revision_ = 1;
};

}  // namespace b3ed::ui
