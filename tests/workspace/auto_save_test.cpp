// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include "workspace/auto_save.hpp"

using namespace b3ed;
using namespace std::chrono_literals;
using Mode = AutoSave::Mode;

namespace {
AutoSave::Clock::time_point at(std::chrono::milliseconds ms) { return AutoSave::Clock::time_point{} + ms; }
}  // namespace

TEST_CASE("auto_save: modes parse") {
    CHECK(AutoSave::parse_mode("after_delay") == Mode::kAfterDelay);
    CHECK(AutoSave::parse_mode("on_focus_change") == Mode::kOnFocusChange);
    CHECK_FALSE(AutoSave::parse_mode("sometimes"));
    CHECK(AutoSave::to_string(Mode::kOnWindowChange) == "on_window_change");
}

TEST_CASE("auto_save: off never saves") {
    AutoSave a;
    a.on_edit(at(0ms));
    a.on_window_blur(at(10ms));
    CHECK_FALSE(a.due(at(1h)));
    CHECK_FALSE(a.enabled());
}

TEST_CASE("auto_save: after_delay restarts the timer on every edit") {
    AutoSave a;
    a.configure(Mode::kAfterDelay, 1000ms);
    a.on_edit(at(0ms));
    CHECK_FALSE(a.due(at(999ms)));
    a.on_edit(at(800ms));  // продолжаем печатать — сохранение откладывается
    CHECK_FALSE(a.due(at(1500ms)));
    CHECK(a.due(at(1800ms)));
    a.on_saved();
    CHECK_FALSE(a.due(at(10s)));  // сохранено — больше нечего
}

TEST_CASE("auto_save: focus and window changes") {
    AutoSave a;
    a.configure(Mode::kOnFocusChange, 1000ms);
    a.on_edit(at(0ms));
    CHECK_FALSE(a.due(at(10s)));  // время само по себе не триггер
    a.on_editor_blur(at(10s));
    CHECK(a.due(at(10s)));
    a.on_saved();
    a.on_editor_blur(at(11s));  // нечего сохранять
    CHECK_FALSE(a.due(at(11s)));

    AutoSave w;
    w.configure(Mode::kOnWindowChange, 1000ms);
    w.on_edit(at(0ms));
    w.on_editor_blur(at(1s));  // смена редактора в окне — не повод
    CHECK_FALSE(w.due(at(1s)));
    w.on_window_blur(at(2s));
    CHECK(w.due(at(2s)));
}

TEST_CASE("auto_save: failures pause until the next edit, no error storm") {
    AutoSave a;
    a.configure(Mode::kAfterDelay, 500ms);
    a.on_edit(at(0ms));
    REQUIRE(a.due(at(500ms)));
    a.on_save_failed();
    CHECK(a.paused());
    CHECK_FALSE(a.due(at(1h)));  // не долбим диск каждую секунду
    a.on_edit(at(2h));           // новая правка — новая попытка
    CHECK_FALSE(a.paused());
    CHECK(a.due(at(2h + 500ms)));
}

TEST_CASE("auto_save: disk conflict waits for an explicit save") {
    AutoSave a;
    a.configure(Mode::kAfterDelay, 500ms);
    a.on_edit(at(0ms));
    a.on_disk_conflict();
    CHECK(a.conflict());
    a.on_edit(at(1s));  // даже новые правки не перезапишут чужие изменения на диске
    CHECK_FALSE(a.due(at(1h)));
    a.on_saved();       // пользователь сохранил явно — конфликт разрешён
    CHECK_FALSE(a.conflict());
    a.on_edit(at(2h));
    CHECK(a.due(at(2h + 500ms)));
}

TEST_CASE("auto_save: postpone (IME composition) and late enabling") {
    AutoSave a;
    a.configure(Mode::kAfterDelay, 500ms);
    a.on_edit(at(0ms));
    a.postpone(at(500ms));
    CHECK_FALSE(a.due(at(900ms)));
    CHECK(a.due(at(1000ms)));

    AutoSave b;
    b.on_edit(at(0ms));                    // правили при выключенном автосохранении
    b.configure(Mode::kAfterDelay, 0ms);   // включили — изменения сохранятся
    CHECK(b.due(AutoSave::Clock::now()));
}
