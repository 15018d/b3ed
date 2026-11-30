// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Автосохранение (как files.autoSave в VS Code): КОГДА сохранять.
//
// Режимы:
//   off               — выключено;
//   after_delay       — через auto_save_delay мс после последней правки;
//   on_focus_change   — когда редактор теряет фокус (переход в палитру, другую вкладку, окно);
//   on_window_change  — когда окно теряет фокус.
//
// Класс решает только «пора ли»; что сохранять и можно ли — проверяет вызывающий
// (у документа есть путь, он изменён, идёт ли композиция IME, не изменён ли файл на
// диске другой программой). Чистая логика с подставляемым временем — тестируется
// без окна и файлов.
//
// Правила, ради которых всё затевалось:
//  * после неудачного сохранения (нет прав, нет места) — пауза до следующей правки:
//    одно сообщение, а не поток ошибок каждую секунду;
//  * файл изменён на диске другой программой — автосохранение не перезаписывает его
//    (пауза до явного сохранения пользователем).

#include <chrono>
#include <optional>
#include <string_view>

namespace b3ed {

class AutoSave {
public:
    using Clock = std::chrono::steady_clock;

    enum class Mode { kOff, kAfterDelay, kOnFocusChange, kOnWindowChange };
    static std::optional<Mode> parse_mode(std::string_view name) noexcept;
    static std::string_view to_string(Mode m) noexcept;

    void configure(Mode mode, std::chrono::milliseconds delay);
    Mode mode() const noexcept { return mode_; }
    bool enabled() const noexcept { return mode_ != Mode::kOff; }

    // ---- события
    void on_edit(Clock::time_point now);  // пользователь изменил документ
    void on_editor_blur(Clock::time_point now);
    void on_window_blur(Clock::time_point now);
    void on_saved();                       // успешное сохранение (любое: ручное или авто)
    void on_saved(bool still_dirty, Clock::time_point now);
    void on_save_failed();                 // ошибка — пауза до следующей правки
    void on_disk_conflict();               // файл изменён на диске — пауза до ручного сохранения
    // Отложить попытку (например, идёт композиция IME): повторить через delay.
    void postpone(Clock::time_point now);
    void wait_for_io() noexcept { deadline_.reset(); }

    // ---- решение
    bool due(Clock::time_point now) const noexcept { return deadline_ && now >= *deadline_; }
    std::optional<Clock::time_point> deadline() const noexcept { return deadline_; }
    bool paused() const noexcept { return failed_ || conflict_; }
    bool conflict() const noexcept { return conflict_; }

private:
    Mode mode_ = Mode::kOff;
    std::chrono::milliseconds delay_{1000};
    std::optional<Clock::time_point> deadline_;
    bool dirty_ = false;     // есть несохранённые правки (с точки зрения автосохранения)
    bool failed_ = false;    // последняя попытка не удалась — ждём новой правки
    bool conflict_ = false;  // файл изменён на диске — ждём ручного сохранения
};

}  // namespace b3ed
