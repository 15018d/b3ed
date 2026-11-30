// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Терминал создаётся лениво, его оболочка и VT живут вне UI-потока. Скрытие не
// останавливает процесс; Close/Restart завершают сессию асинхронно. Оболочка не
// восстанавливается из сессии редактора и не настраивается проектными файлами.
#include "app/editor_app.hpp"
#include "core/utf8.hpp"

namespace b3ed::app {
void EditorApp::terminal_toggle() {
    if (layout_->terminal().visible() && host_->focus() == &layout_->terminal())
        terminal_hide();
    else
        terminal_open();
}
void EditorApp::terminal_open() {
    hide_plugin_panel();
    close_popups();
    if (overlay_open()) close_overlay();
    layout_->set_terminal_visible(true);
    if (!terminal_session_) {
        if (retired_terminals_.size() >= 4) {
            report_problem("Previous terminal sessions are still closing; try again shortly");
            return;
        }
        std::filesystem::path cwd;
        if (project_)
            cwd = project_->root_path();
        else if (const Buffer* buffer = active_buffer(); buffer && buffer->path())
            cwd = buffer->path()->parent_path();
        auto options = platform::default_terminal_options(cwd);
        const auto& value = settings_->get("terminal_shell");
        if (const auto* argv = value.as_array(); argv && !argv->empty()) {
            options.argv.clear();
            for (const auto& arg : *argv) {
                if (!arg.as_string() || !utf8::is_valid(*arg.as_string()) ||
                    arg.as_string()->find('\0') != std::string::npos) {
                    report_problem("terminal_shell must be an array of strings without NUL bytes");
                    return;
                }
                options.argv.push_back(*arg.as_string());
            }
            if (options.argv.front().empty()) {
                report_problem("terminal_shell must name a program");
                return;
            }
        }
        terminal_session_ = std::make_unique<terminal::Session>(
            std::move(options), layout_->terminal().rows(), layout_->terminal().columns(),
            static_cast<std::size_t>(settings_->get_int("terminal_scrollback")),
            [p = platform_] { p->wake(); });
        terminal_session_->set_palette(theme_.terminal);
        layout_->terminal().attach(terminal_session_.get());
    }
    host_->set_focus(&layout_->terminal());
}
void EditorApp::terminal_hide() {
    if (host_->focus() == &layout_->terminal()) host_->set_focus(group_->active());
    layout_->set_terminal_visible(false);
}
void EditorApp::terminal_close() {
    terminal_hide();
    // Оверлей или потеря фокуса окна могли запомнить терминал. После закрытия
    // они должны вернуть фокус редактору, а не скрытой завершённой сессии.
    for (auto** saved : {&focus_before_blur_, &focus_before_menu_, &focus_after_quick_, &focus_before_settings_})
        if (*saved == &layout_->terminal()) *saved = group_->active();
    layout_->terminal().attach(nullptr);
    if (terminal_session_) {
        terminal_session_->close();
        retired_terminals_.push_back(std::move(terminal_session_));
    }
}
void EditorApp::terminal_poll() {
    if (terminal_session_ && terminal_session_->finished() &&
        terminal_session_->snapshot()->state == terminal::State::Exited)
        terminal_close();
    if (layout_->terminal().visible()) layout_->terminal().poll();
    std::erase_if(retired_terminals_, [](const auto& session) { return session->finished(); });
}
void EditorApp::register_terminal_commands() {
    add_command("terminal.toggle", [this] { terminal_toggle(); });
    add_command("terminal.focus", [this] { terminal_open(); });
    add_command("terminal.focus_editor", [this] { host_->set_focus(group_->active()); });
    add_command("terminal.close", [this] { terminal_close(); });
    add_command("terminal.restart", [this] {
        terminal_close();
        terminal_open();
    });
    add_command("terminal.copy", [this] { layout_->terminal().copy(); });
    add_command("terminal.paste", [this] { layout_->terminal().paste(); });
    add_command("terminal.select_all", [this] { layout_->terminal().select_all(); });
    add_command("terminal.clear_history", [this] {
        if (terminal_session_) terminal_session_->clear_history();
    });
    add_command("terminal.scroll_up", [this] { layout_->terminal().scroll(10); });
    add_command("terminal.scroll_down", [this] { layout_->terminal().scroll(-10); });
}
}  // namespace b3ed::app
