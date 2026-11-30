// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/auto_save.hpp"

namespace b3ed {

std::optional<AutoSave::Mode> AutoSave::parse_mode(std::string_view name) noexcept {
    if (name == "off") return Mode::kOff;
    if (name == "after_delay") return Mode::kAfterDelay;
    if (name == "on_focus_change") return Mode::kOnFocusChange;
    if (name == "on_window_change") return Mode::kOnWindowChange;
    return std::nullopt;
}

std::string_view AutoSave::to_string(Mode m) noexcept {
    switch (m) {
        case Mode::kOff: return "off";
        case Mode::kAfterDelay: return "after_delay";
        case Mode::kOnFocusChange: return "on_focus_change";
        case Mode::kOnWindowChange: return "on_window_change";
    }
    return "off";
}

void AutoSave::configure(Mode mode, std::chrono::milliseconds delay) {
    mode_ = mode;
    delay_ = delay;
    deadline_.reset();
    // Включили after_delay при уже изменённом документе — сохраним после задержки.
    if (mode_ == Mode::kAfterDelay && dirty_ && !paused()) deadline_ = Clock::now() + delay_;
}

void AutoSave::on_edit(Clock::time_point now) {
    dirty_ = true;
    failed_ = false;  // новая правка — новая попытка
    if (mode_ == Mode::kAfterDelay && !conflict_) deadline_ = now + delay_;  // таймер перезапускается
}

void AutoSave::on_editor_blur(Clock::time_point now) {
    // Потеря фокуса окном — это и потеря фокуса редактором.
    if (mode_ == Mode::kOnFocusChange && dirty_ && !paused()) deadline_ = now;
}

void AutoSave::on_window_blur(Clock::time_point now) {
    if ((mode_ == Mode::kOnWindowChange || mode_ == Mode::kOnFocusChange) && dirty_ && !paused()) deadline_ = now;
}

void AutoSave::on_saved() {
    on_saved(false, Clock::now());
}

void AutoSave::on_saved(bool still_dirty, Clock::time_point now) {
    dirty_ = still_dirty;
    failed_ = false;
    conflict_ = false;  // пользователь сохранил сам — конфликт разрешён
    if (!still_dirty)
        deadline_.reset();
    else if (mode_ == Mode::kAfterDelay && !deadline_)
        deadline_ = now + delay_;
}

void AutoSave::on_save_failed() {
    failed_ = true;
    deadline_.reset();
}

void AutoSave::on_disk_conflict() {
    conflict_ = true;
    deadline_.reset();
}

void AutoSave::postpone(Clock::time_point now) {
    if (dirty_ && enabled() && !paused()) deadline_ = now + delay_;
}

}  // namespace b3ed
