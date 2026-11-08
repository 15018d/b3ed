// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/keymap.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <utility>

#include "core/utf8.hpp"

namespace b3ed::ui {
namespace {

using platform::Key;

constexpr std::array<std::pair<std::string_view, Key>, 21> kNamedKeys = {{
    {"enter", Key::Enter},     {"return", Key::Enter},     {"escape", Key::Escape},
    {"esc", Key::Escape},      {"backspace", Key::Backspace}, {"tab", Key::Tab},
    {"delete", Key::Delete},   {"del", Key::Delete},       {"insert", Key::Insert},
    {"left", Key::Left},       {"right", Key::Right},      {"up", Key::Up},
    {"down", Key::Down},       {"home", Key::Home},        {"end", Key::End},
    {"pageup", Key::PageUp},   {"pagedown", Key::PageDown}, {"pgup", Key::PageUp},
    {"pgdn", Key::PageDown},   {"ins", Key::Insert},       {"bksp", Key::Backspace},
}};

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return out;
}

}  // namespace

std::optional<KeyChord> parse_chord(std::string_view text) {
    KeyChord chord;
    const std::string s = lower(text);
    std::size_t pos = 0;
    bool have_key = false;
    while (pos < s.size()) {
        std::size_t plus = s.find('+', pos);
        if (plus == pos) plus = s.find('+', pos + 1);  // сама клавиша '+' ("ctrl++")
        const std::string_view tok = std::string_view(s).substr(pos, plus == std::string::npos ? std::string::npos : plus - pos);
        pos = plus == std::string::npos ? s.size() : plus + 1;
        if (tok.empty() || have_key) return std::nullopt;  // клавиша должна быть последней

        if (tok == "ctrl" || tok == "control") { chord.mods |= platform::kModCtrl; continue; }
        if (tok == "shift") { chord.mods |= platform::kModShift; continue; }
        if (tok == "alt" || tok == "option") { chord.mods |= platform::kModAlt; continue; }
        if (tok == "super" || tok == "cmd" || tok == "win" || tok == "meta") { chord.mods |= platform::kModSuper; continue; }

        have_key = true;
        if (const auto* it = std::ranges::find_if(kNamedKeys, [&](const auto& p) { return p.first == tok; });
            it != kNamedKeys.end()) {
            chord.key = it->second;
        } else if (tok.size() >= 2 && tok[0] == 'f' && std::isdigit(static_cast<unsigned char>(tok[1]))) {
            const int n = std::stoi(std::string(tok.substr(1)));
            if (n < 1 || n > 12) return std::nullopt;
            chord.key = static_cast<Key>(static_cast<int>(Key::F1) + n - 1);
        } else if (tok == "space") {
            chord.key = Key::Char;
            chord.ch = U' ';
        } else {
            const utf8::Decoded d = utf8::decode(tok, 0);
            if (d.len != tok.size()) return std::nullopt;  // ровно один символ
            chord.key = Key::Char;
            chord.ch = d.cp;
        }
    }
    if (!have_key) return std::nullopt;
    return chord;
}

std::string format_chord(const KeyChord& chord) {
    std::string out;
    if (chord.mods & platform::kModCtrl) out += "ctrl+";
    if (chord.mods & platform::kModAlt) out += "alt+";
    if (chord.mods & platform::kModShift) out += "shift+";
    if (chord.mods & platform::kModSuper) out += "super+";
    if (chord.key == Key::Char) {
        if (chord.ch == U' ') {
            out += "space";
        } else {
            utf8::append(out, chord.ch);
        }
        return out;
    }
    if (chord.key >= Key::F1 && chord.key <= Key::F12)
        return out + std::format("f{}", static_cast<int>(chord.key) - static_cast<int>(Key::F1) + 1);
    for (const auto& [name, key] : kNamedKeys)
        if (key == chord.key) return out + std::string(name);
    return out + "unknown";
}

void Keymap::bind(const KeyChord& chord, std::string command) {
    std::erase_if(bindings_, [&](const Binding& b) { return b.chord == chord; });
    bindings_.push_back({chord, std::move(command)});
}

bool Keymap::bind(std::string_view chord, std::string command) {
    const auto parsed = parse_chord(chord);
    if (!parsed) return false;
    bind(*parsed, std::move(command));
    return true;
}

std::optional<std::string_view> Keymap::lookup(const platform::KeyEvent& ev) const {
    if (!ev.down || ev.key == Key::Unknown) return std::nullopt;
    const KeyChord chord{ev.key, ev.key == Key::Char ? ev.ch : 0, ev.mods};
    for (const Binding& b : bindings_)
        if (b.chord == chord) return b.command;
    return std::nullopt;
}

Keymap default_keymap() {
    Keymap k;
    const auto both = [&](std::string_view key, std::string_view move, std::string_view select) {
        k.bind(key, std::string(move));
        k.bind(std::string("shift+").append(key), std::string(select));
    };
    both("left", "editor.cursor_left", "editor.select_left");
    both("right", "editor.cursor_right", "editor.select_right");
    both("up", "editor.cursor_up", "editor.select_up");
    both("down", "editor.cursor_down", "editor.select_down");
    both("ctrl+left", "editor.cursor_word_left", "editor.select_word_left");
    both("ctrl+right", "editor.cursor_word_right", "editor.select_word_right");
    both("home", "editor.cursor_home", "editor.select_home");
    both("end", "editor.cursor_end", "editor.select_end");
    both("pageup", "editor.cursor_page_up", "editor.select_page_up");
    both("pagedown", "editor.cursor_page_down", "editor.select_page_down");
    both("ctrl+home", "editor.cursor_document_start", "editor.select_document_start");
    both("ctrl+end", "editor.cursor_document_end", "editor.select_document_end");
    k.bind("ctrl+up", "editor.scroll_line_up");
    k.bind("ctrl+down", "editor.scroll_line_down");

    k.bind("backspace", "editor.delete_backward");
    k.bind("shift+backspace", "editor.delete_backward");
    k.bind("delete", "editor.delete_forward");
    k.bind("ctrl+backspace", "editor.delete_word_backward");
    k.bind("ctrl+delete", "editor.delete_word_forward");
    k.bind("ctrl+shift+k", "editor.delete_line");
    k.bind("ctrl+shift+d", "editor.duplicate_line");
    k.bind("enter", "editor.newline");
    k.bind("shift+enter", "editor.newline");
    k.bind("tab", "editor.indent");
    k.bind("shift+tab", "editor.outdent");

    k.bind("ctrl+a", "editor.select_all");
    k.bind("ctrl+l", "editor.expand_to_line");
    k.bind("ctrl+shift+l", "editor.split_into_lines");
    k.bind("ctrl+d", "editor.add_next_occurrence");
    k.bind("ctrl+alt+up", "editor.add_cursor_above");
    k.bind("ctrl+alt+down", "editor.add_cursor_below");
    k.bind("escape", "editor.collapse_selections");
    k.bind("alt+z", "editor.toggle_word_wrap");

    k.bind("ctrl+z", "editor.undo");
    k.bind("ctrl+shift+z", "editor.redo");
    k.bind("ctrl+y", "editor.redo");
    k.bind("ctrl+c", "editor.copy");
    k.bind("ctrl+insert", "editor.copy");
    k.bind("ctrl+x", "editor.cut");
    k.bind("shift+delete", "editor.cut");
    k.bind("ctrl+v", "editor.paste");
    k.bind("shift+insert", "editor.paste");

    k.bind("ctrl+s", "app.save");
    k.bind("ctrl+q", "app.quit");
    k.bind("ctrl+=", "app.zoom_in");
    k.bind("ctrl++", "app.zoom_in");
    k.bind("ctrl+-", "app.zoom_out");
    k.bind("ctrl+0", "app.zoom_reset");
    return k;
}

}  // namespace b3ed::ui
