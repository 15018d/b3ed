// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

#include "ui/widget.hpp"

using namespace b3ed;
using namespace b3ed::ui;

namespace {

// Виджет-зонд: записывает события в общий журнал.
class Probe final : public Widget {
public:
    Probe(std::string name, std::vector<std::string>& log, bool focusable = false, bool captures = false)
        : name_(std::move(name)), log_(&log), focusable_(focusable), captures_(captures) {}

    bool focusable() const override { return focusable_; }
    platform::MouseCursor mouse_cursor() const override { return cursor; }
    std::uint64_t content_revision() const override { return revision; }
    std::optional<Clock::time_point> next_tick() const override { return tick_at; }
    void tick(Clock::time_point /*now*/) override {
        log_->push_back(name_ + ":tick");
        tick_at.reset();
    }
    bool on_mouse_down(const platform::MouseButtonEvent& /*e*/) override {
        log_->push_back(name_ + ":down");
        if (on_down) on_down();
        return captures_;
    }
    void on_mouse_drag(const platform::MouseMoveEvent& e) override {
        log_->push_back(name_ + ":drag@" + std::to_string(static_cast<int>(e.x)));
    }
    void on_mouse_up(const platform::MouseButtonEvent& /*e*/) override { log_->push_back(name_ + ":up"); }
    void on_mouse_cancel() override { log_->push_back(name_ + ":cancel"); }
    bool on_text(std::string_view text) override {
        log_->push_back(name_ + ":text:" + std::string(text));
        return true;
    }
    void on_focus_changed(bool focused) override { log_->push_back(name_ + (focused ? ":focus" : ":blur")); }
    void on_hover(const platform::MouseMoveEvent& /*e*/) override { ++hovers; }
    void on_hover_leave() override { log_->push_back(name_ + ":leave"); }

    std::function<void()> on_down;
    platform::MouseCursor cursor = platform::MouseCursor::Arrow;
    int hovers = 0;

    std::uint64_t revision = 0;
    std::optional<Clock::time_point> tick_at;

private:
    std::string name_;
    std::vector<std::string>* log_;
    bool focusable_;
    bool captures_;
};

platform::MouseButtonEvent press(float x, float y, bool down = true) {
    return {.x = x, .y = y, .button = platform::MouseButton::Left, .clicks = 1, .mods = platform::kModNone, .down = down};
}

// Корень 100×100: слева поле (focusable, захватывает мышь) с вложенной «кнопкой»,
// справа — нефокусируемая панель.
struct Fixture {
    std::vector<std::string> log;
    Probe* field = nullptr;
    Probe* inner = nullptr;
    Probe* panel = nullptr;
    std::unique_ptr<WidgetHost> host;

    Fixture() {
        auto root = std::make_unique<Probe>("root", log);
        field = root->add_child(std::make_unique<Probe>("field", log, true, true));
        inner = field->add_child(std::make_unique<Probe>("inner", log));
        panel = root->add_child(std::make_unique<Probe>("panel", log));
        host = std::make_unique<WidgetHost>(std::move(root));
        host->set_bounds({0, 0, 100, 100});
        field->set_bounds({0, 0, 50, 100});
        inner->set_bounds({10, 10, 10, 10});
        panel->set_bounds({50, 0, 50, 100});
    }
};

}  // namespace

TEST_CASE("widgets: hit testing picks the deepest visible widget") {
    Fixture f;
    CHECK(f.host->root().hit_test(15, 15) == f.inner);
    CHECK(f.host->root().hit_test(30, 50) == f.field);
    CHECK(f.host->root().hit_test(70, 50) == f.panel);
    CHECK(f.host->root().hit_test(150, 50) == nullptr);
    f.inner->set_visible(false);
    CHECK(f.host->root().hit_test(15, 15) == f.field);
}

TEST_CASE("widgets: click focuses the nearest focusable ancestor, events bubble, capture") {
    Fixture f;
    CHECK(f.host->mouse_button(press(15, 15)));  // в «кнопку» внутри поля
    CHECK(f.host->focus() == f.field);
    CHECK(f.log == std::vector<std::string>{"field:focus", "inner:down", "field:down"});  // всплытие до захватившего
    f.log.clear();

    // Протягивание — захватившему, даже за пределами его прямоугольника.
    CHECK(f.host->mouse_move({.x = 90, .y = 50, .mods = platform::kModNone, .left_down = true}));
    CHECK(f.host->mouse_button(press(90, 50, false)));
    CHECK(f.log == std::vector<std::string>{"field:drag@90", "field:up"});
    f.log.clear();
    // Без кнопки — это уже наведение, а не протягивание.
    CHECK(f.host->mouse_move({.x = 90, .y = 50, .mods = platform::kModNone, .left_down = false}));
    CHECK(f.panel->hovers == 1);
    CHECK(f.log.empty());

    // Нефокусируемая панель фокус не забирает, текст идёт в фокус.
    CHECK_FALSE(f.host->mouse_button(press(70, 50)));
    CHECK(f.host->focus() == f.field);
    CHECK(f.host->text("x"));
    CHECK(f.log == std::vector<std::string>{"panel:down", "root:down", "field:text:x"});

    f.log.clear();
    f.host->set_focus(nullptr);
    CHECK(f.log == std::vector<std::string>{"field:blur"});
    CHECK_FALSE(f.host->text("y"));
}

TEST_CASE("widgets: overlay gets events first, an outside click closes it and is swallowed") {
    Fixture f;
    Probe overlay("overlay", f.log, true, true);
    overlay.set_bounds({20, 20, 20, 20});
    int outside = 0;
    f.host->show_overlay(overlay, [&](const platform::MouseButtonEvent&) {
        ++outside;
        f.host->hide_overlay();
        return true;
    });
    CHECK(f.host->overlay() == &overlay);

    CHECK(f.host->mouse_button(press(25, 25)));
    CHECK(f.host->focus() == &overlay);
    CHECK(f.log == std::vector<std::string>{"overlay:focus", "overlay:down"});
    CHECK(f.host->mouse_button(press(25, 25, false)));
    f.log.clear();

    CHECK(f.host->mouse_button(press(70, 70)));  // мимо: панель клик не получает
    CHECK(outside == 1);
    CHECK(f.log == std::vector<std::string>{"overlay:blur"});  // фокус ушёл вместе с оверлеем
    CHECK(f.host->focus() == nullptr);
    CHECK(f.host->overlay() == nullptr);
    CHECK_FALSE(overlay.visible());
}

TEST_CASE("widgets: an outside click may pass through to the widget below") {
    Fixture f;
    Probe overlay("overlay", f.log, false, true);
    overlay.set_bounds({20, 20, 20, 20});
    f.host->show_overlay(overlay, [&](const platform::MouseButtonEvent&) {
        f.host->hide_overlay();
        return false;  // не поглощать: щелчок достаётся панели
    });
    CHECK_FALSE(f.host->mouse_button(press(70, 70)));
    CHECK(f.log == std::vector<std::string>{"panel:down", "root:down"});
    CHECK(f.host->overlay() == nullptr);
}

TEST_CASE("widgets: redraw revision and timers") {
    Fixture f;
    const std::uint64_t r0 = f.host->revision();
    f.panel->revision = 5;  // содержимое изменилось
    const std::uint64_t r1 = f.host->revision();
    CHECK(r1 != r0);
    f.host->request_redraw();
    CHECK(f.host->revision() != r1);

    CHECK_FALSE(f.host->next_tick());  // никому не нужен таймер — цикл спит
    const auto t0 = Widget::Clock::now();
    f.field->tick_at = t0 + std::chrono::milliseconds(50);
    f.panel->tick_at = t0 + std::chrono::milliseconds(10);
    CHECK(f.host->next_tick() == f.panel->tick_at);
    f.panel->set_visible(false);  // скрытые виджеты таймеры не задают
    CHECK(f.host->next_tick() == f.field->tick_at);
    f.panel->set_visible(true);

    f.host->tick(t0 + std::chrono::milliseconds(20));  // только тот, чей срок наступил
    CHECK(f.log == std::vector<std::string>{"panel:tick"});
}

TEST_CASE("widgets: hover enter/leave and removing a child forgets focus and capture") {
    Fixture f;
    const auto move = [&](float x, float y) {
        return f.host->mouse_move({.x = x, .y = y, .mods = platform::kModNone, .left_down = false});
    };
    CHECK(move(70, 50));
    CHECK(move(71, 50));
    CHECK(f.panel->hovers == 2);
    CHECK(move(30, 50));  // ушли с панели на поле
    CHECK(f.log == std::vector<std::string>{"panel:leave"});
    f.log.clear();
    f.host->mouse_leave();  // мышь покинула окно
    CHECK(f.log == std::vector<std::string>{"field:leave"});
    f.log.clear();

    // Удаление поля в момент, когда у него фокус и захват мыши.
    CHECK(f.host->mouse_button(press(30, 50)));
    REQUIRE(f.host->focus() == f.field);
    f.log.clear();
    auto removed = f.host->root().remove_child(*f.field);
    REQUIRE(removed);
    CHECK(removed->parent() == nullptr);
    CHECK(removed->host() == nullptr);
    CHECK(f.host->focus() == nullptr);
    CHECK_FALSE(f.host->mouse_button(press(30, 50, false)));  // захват забыт: отпускание никому
    CHECK(f.host->root().hit_test(15, 15) == &f.host->root());
    CHECK(f.log == std::vector<std::string>{"field:cancel"});
    Probe stranger("stranger", f.log);
    CHECK_FALSE(f.host->root().remove_child(stranger));
}

TEST_CASE("widgets: popups get the mouse where they are, keep focus, can be removed while captured") {
    Fixture f;
    f.host->set_focus(f.field);
    f.log.clear();
    Probe popup("popup", f.log, false, true);
    popup.set_bounds({20, 20, 20, 20});
    f.host->add_popup(popup);
    CHECK(f.host->has_popup(popup));
    CHECK(popup.visible());

    CHECK(f.host->mouse_button(press(25, 25)));  // в окно над полем
    CHECK(f.host->focus() == f.field);           // фокус — у редактора
    CHECK(f.log == std::vector<std::string>{"popup:down"});
    f.host->remove_popup(popup);  // закрыли во время захвата мыши — отпускание никуда не уходит
    CHECK_FALSE(f.host->mouse_button(press(25, 25, false)));
    CHECK_FALSE(popup.visible());

    f.log.clear();
    CHECK(f.host->mouse_button(press(25, 25)));  // окна нет — щелчок в поле
    CHECK(f.log == std::vector<std::string>{"field:down"});
    CHECK(f.host->mouse_button(press(25, 25, false)));
}

TEST_CASE("widgets: releasing another button cannot finish the captured gesture") {
    Fixture f;
    REQUIRE(f.host->mouse_button(press(30, 50)));
    f.log.clear();
    for (const auto other : {platform::MouseButton::Middle, platform::MouseButton::Right,
                             platform::MouseButton::X1, platform::MouseButton::X2}) {
        auto release = press(90, 50, false);
        release.button = other;
        CHECK(f.host->mouse_button(release));
        CHECK(f.log.empty());
    }
    CHECK(f.host->mouse_move({.x = 90, .y = 50, .mods = 0, .left_down = true}));
    CHECK(f.log == std::vector<std::string>{"field:drag@90"});
    CHECK(f.host->mouse_button(press(90, 50, false)));
    CHECK(f.log == std::vector<std::string>{"field:drag@90", "field:up"});
}

TEST_CASE("widgets: secondary clicks cannot change focus or open an overlay during capture") {
    Fixture f;
    Probe overlay("overlay", f.log, true, true);
    overlay.set_bounds({20, 20, 20, 20});
    int outside = 0;
    f.host->show_overlay(overlay, [&](const platform::MouseButtonEvent&) {
        ++outside;
        f.host->hide_overlay();
        return true;
    });
    REQUIRE(f.host->mouse_button(press(25, 25)));
    f.log.clear();
    for (const auto button : {platform::MouseButton::Middle, platform::MouseButton::Right}) {
        auto other = press(70, 50);
        other.button = button;
        CHECK(f.host->mouse_button(other));
        other.down = false;
        CHECK(f.host->mouse_button(other));
    }
    CHECK(outside == 0);
    CHECK(f.host->overlay() == &overlay);
    CHECK(f.host->focus() == &overlay);
    CHECK(f.log.empty());
    CHECK(f.host->mouse_button(press(70, 50, false)));
    CHECK(f.log == std::vector<std::string>{"overlay:up"});
    f.host->hide_overlay();
    f.log.clear();
    CHECK_FALSE(f.host->mouse_button(press(70, 50)));
    CHECK(f.log == std::vector<std::string>{"panel:down", "root:down"});
}

TEST_CASE("widgets: a non-left capture is released only by its own button and does not drag") {
    Fixture f;
    auto event = press(30, 50);
    event.button = platform::MouseButton::Right;
    REQUIRE(f.host->mouse_button(event));
    f.log.clear();
    CHECK(f.host->mouse_move({.x = 90, .y = 50, .mods = 0, .left_down = true}));
    CHECK(f.log.empty());
    auto other = press(90, 50, false);
    CHECK(f.host->mouse_button(other));
    CHECK(f.log.empty());
    event.down = false;
    CHECK(f.host->mouse_button(event));
    CHECK(f.log == std::vector<std::string>{"field:up"});
}

TEST_CASE("widgets: cancelling capture stops the gesture without releasing or activating it") {
    Fixture f;
    REQUIRE(f.host->mouse_button(press(30, 50)));
    f.log.clear();
    f.host->cancel_mouse();
    CHECK(f.log == std::vector<std::string>{"field:cancel"});
    f.host->cancel_mouse();
    CHECK(f.log == std::vector<std::string>{"field:cancel"});
    CHECK_FALSE(f.host->mouse_button(press(90, 50, false)));
    CHECK(f.host->mouse_move({.x = 90, .y = 50, .mods = 0, .left_down = true}));
    CHECK(f.log == std::vector<std::string>{"field:cancel"});
    f.log.clear();
    auto right = press(30, 50);
    right.button = platform::MouseButton::Right;
    CHECK(f.host->mouse_button(right));
    right.down = false;
    CHECK(f.host->mouse_button(right));
    CHECK(f.log == std::vector<std::string>{"field:down", "field:up"});
}

TEST_CASE("widgets: cursor follows the pointer and stays with the captured widget") {
    Fixture f;
    using Cursor = platform::MouseCursor;
    f.field->cursor = Cursor::ResizeHorizontal;
    f.panel->cursor = Cursor::ResizeVertical;
    CHECK(f.host->mouse_cursor() == Cursor::Arrow);
    f.host->mouse_move({.x = 30, .y = 50});
    CHECK(f.host->mouse_cursor() == Cursor::ResizeHorizontal);
    f.host->mouse_button(press(30, 50));
    f.host->mouse_move({.x = 90, .y = 50, .left_down = true});
    CHECK(f.host->mouse_cursor() == Cursor::ResizeHorizontal);
    SUBCASE("release") {
        f.host->mouse_leave();
        CHECK(f.host->mouse_cursor() == Cursor::ResizeHorizontal);
        f.host->mouse_button(press(90, 50, false));
    }
    SUBCASE("cancel") {
        f.host->cancel_mouse();
    }
    CHECK(f.host->mouse_cursor() == Cursor::ResizeVertical);
    f.host->mouse_leave();
    CHECK(f.host->mouse_cursor() == Cursor::Arrow);
}

TEST_CASE("widgets: overlays and popups update the cursor without pointer movement") {
    Fixture f;
    using Cursor = platform::MouseCursor;
    f.field->cursor = Cursor::ResizeHorizontal;
    f.host->mouse_move({.x = 30, .y = 50});
    Probe overlay("overlay", f.log);
    overlay.cursor = Cursor::ResizeVertical;
    overlay.set_bounds({20, 20, 20, 20});
    f.host->show_overlay(overlay, {});
    CHECK(f.host->mouse_cursor() == Cursor::Arrow);  // за модальным оверлеем граница недоступна
    overlay.set_bounds({20, 20, 20, 60});
    CHECK(f.host->mouse_cursor() == Cursor::ResizeVertical);
    f.host->hide_overlay();
    CHECK(f.host->mouse_cursor() == Cursor::ResizeHorizontal);
    Probe popup("popup", f.log);
    popup.set_bounds({20, 20, 20, 60});
    f.host->add_popup(popup);
    CHECK(f.host->mouse_cursor() == Cursor::Arrow);
    f.host->remove_popup(popup);
    CHECK(f.host->mouse_cursor() == Cursor::ResizeHorizontal);
}

TEST_CASE("widgets: cursor is recomputed after layout, visibility and widget removal") {
    Fixture f;
    using Cursor = platform::MouseCursor;
    f.field->cursor = Cursor::ResizeHorizontal;
    f.host->mouse_move({.x = 30, .y = 50});
    f.field->set_bounds({0, 0, 50, 20});
    CHECK(f.host->mouse_cursor() == Cursor::Arrow);
    f.field->set_bounds({0, 0, 50, 100});
    CHECK(f.host->mouse_cursor() == Cursor::ResizeHorizontal);
    f.field->set_visible(false);
    CHECK(f.host->mouse_cursor() == Cursor::Arrow);
    f.field->set_visible(true);
    CHECK(f.host->mouse_cursor() == Cursor::ResizeHorizontal);
    auto removed = f.host->root().remove_child(*f.field);
    REQUIRE(removed);
    CHECK(f.host->mouse_cursor() == Cursor::Arrow);
}

TEST_CASE("widgets: opening an overlay cancels a background gesture before taking input") {
    Fixture f;
    REQUIRE(f.host->mouse_button(press(30, 50)));
    f.log.clear();
    Probe overlay("overlay", f.log, false, true);
    overlay.set_bounds({20, 20, 20, 20});
    f.host->show_overlay(overlay, {});
    CHECK(f.log == std::vector<std::string>{"field:cancel"});
    f.host->mouse_move({.x = 90, .y = 50, .left_down = true});
    CHECK_FALSE(f.host->mouse_button(press(90, 50, false)));
    CHECK(f.log == std::vector<std::string>{"field:cancel"});
    CHECK(f.host->mouse_button(press(25, 25)));
    CHECK(f.host->mouse_button(press(25, 25, false)));
    CHECK(f.log == std::vector<std::string>{"field:cancel", "overlay:down", "overlay:up"});
    f.host->hide_overlay();
}

TEST_CASE("widgets: hiding an ancestor cancels capture but hiding another subtree does not") {
    Fixture f;
    REQUIRE(f.host->mouse_button(press(30, 50)));
    f.log.clear();
    SUBCASE("hide the captured widget's ancestor") {
        f.host->root().set_visible(false);
        CHECK(f.log == std::vector<std::string>{"field:cancel"});
        CHECK_FALSE(f.host->mouse_button(press(90, 50, false)));
        f.host->root().set_visible(true);
        f.log.clear();
        CHECK(f.host->mouse_button(press(30, 50)));
        CHECK(f.host->mouse_button(press(30, 50, false)));
        CHECK(f.log == std::vector<std::string>{"field:down", "field:up"});
    }
    SUBCASE("hide a different subtree") {
        f.panel->set_visible(false);
        CHECK(f.log.empty());
        CHECK(f.host->mouse_button(press(90, 50, false)));
        CHECK(f.log == std::vector<std::string>{"field:up"});
    }
}

TEST_CASE("widgets: detaching a captured subtree cancels its pending action") {
    Fixture f;
    REQUIRE(f.host->mouse_button(press(30, 50)));
    f.log.clear();
    auto removed = f.host->root().remove_child(*f.field);
    REQUIRE(removed);
    CHECK(f.log == std::vector<std::string>{"field:cancel"});
    CHECK_FALSE(f.host->mouse_button(press(90, 50, false)));
    CHECK(f.log == std::vector<std::string>{"field:cancel"});
}

TEST_CASE("widgets: dismissing a captured overlay or popup sends cancel without mouse up") {
    Fixture f;
    Probe floating("floating", f.log, false, true);
    floating.set_bounds({20, 20, 20, 20});
    bool overlay = false;
    SUBCASE("overlay") {
        overlay = true;
    }
    SUBCASE("popup") {}
    if (overlay)
        f.host->show_overlay(floating, {});
    else
        f.host->add_popup(floating);
    REQUIRE(f.host->mouse_button(press(25, 25)));
    f.log.clear();
    if (overlay)
        f.host->hide_overlay();
    else
        f.host->remove_popup(floating);
    CHECK(f.log == std::vector<std::string>{"floating:cancel"});
    CHECK_FALSE(f.host->mouse_button(press(25, 25, false)));
    CHECK(f.log == std::vector<std::string>{"floating:cancel"});
    CHECK_FALSE(floating.visible());
}

TEST_CASE("widgets: a mouse down handler cannot capture a widget it made unavailable") {
    Fixture f;
    Probe overlay("overlay", f.log, false, true);
    overlay.set_bounds({20, 20, 20, 20});
    std::unique_ptr<Widget> detached;
    SUBCASE("opens an overlay") {
        f.field->on_down = [&] { f.host->show_overlay(overlay, {}); };
    }
    SUBCASE("hides its ancestor") {
        f.field->on_down = [&] { f.host->root().set_visible(false); };
    }
    SUBCASE("detaches itself but remains alive through the callback") {
        f.field->on_down = [&] { detached = f.host->root().remove_child(*f.field); };
    }
    CHECK(f.host->mouse_button(press(30, 50)));
    CHECK(f.log == std::vector<std::string>{"field:focus", "field:down", "field:cancel"});
    CHECK_FALSE(f.host->mouse_button(press(90, 50, false)));
    CHECK(f.log == std::vector<std::string>{"field:focus", "field:down", "field:cancel"});
    if (f.host->overlay()) f.host->hide_overlay();
}
