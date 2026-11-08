// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/keymap.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <ranges>
#include <utility>

#include "core/utf8.hpp"

namespace b3ed::embedded {
extern const std::string_view default_keybindings;
}  // namespace b3ed::embedded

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

std::string format_keys(const std::vector<KeyChord>& keys) {
    std::string out;
    for (const KeyChord& k : keys) {
        if (!out.empty()) out += ' ';
        out += format_chord(k);
    }
    return out;
}

void Keymap::bind(Binding binding) {
    std::erase_if(bindings_, [&](const Binding& b) { return b.keys == binding.keys; });
    if (!binding.command.empty() && !binding.keys.empty()) bindings_.push_back(std::move(binding));
}

bool Keymap::bind(std::string_view chord, std::string command, json::Object args) {
    const auto parsed = parse_chord(chord);
    if (!parsed) return false;
    bind(Binding{{*parsed}, std::move(command), std::move(args)});
    return true;
}

Status Keymap::load_json(std::string_view text, std::string_view source, const commands::CommandRegistry* registry,
                         std::vector<std::string>& diagnostics) {
    auto parsed = json::parse(text);
    if (!parsed) return Error{0, std::format("{}:{}", source, parsed.error().message)};
    const json::Array* list = parsed->as_array();
    if (!list) return Error{0, std::format("{}: expected an array of key bindings", source)};

    for (std::size_t i = 0; i < list->size(); ++i) {
        const auto where = [&] { return std::format("{}: binding #{}", source, i + 1); };
        const json::Object* entry = (*list)[i].as_object();
        if (!entry) {
            diagnostics.push_back(std::format("{}: expected an object", where()));
            continue;
        }
        const json::Array* keys = entry->find("keys") ? entry->find("keys")->as_array() : nullptr;
        const std::string* command = entry->find("command") ? entry->find("command")->as_string() : nullptr;
        if (!keys || keys->empty()) {
            diagnostics.push_back(std::format(R"({}: "keys" must be a non-empty array)", where()));
            continue;
        }
        if (!command) {
            diagnostics.push_back(std::format(R"({}: "command" must be a string)", where()));
            continue;
        }
        Binding b;
        bool ok = true;
        for (const json::Value& k : *keys) {
            const std::string* s = k.as_string();
            const auto chord = s ? parse_chord(*s) : std::nullopt;
            if (!chord) {
                diagnostics.push_back(std::format("{}: invalid key {}", where(), json::write(k, {.indent = 0})));
                ok = false;
                break;
            }
            b.keys.push_back(*chord);
        }
        if (!ok) continue;
        if (const json::Value* args = entry->find("args")) {
            if (!args->as_object()) {
                diagnostics.push_back(std::format(R"({}: "args" must be an object)", where()));
                continue;
            }
            b.args = *args->as_object();
        }
        for (const auto& [key, value] : *entry) {
            if (key != "keys" && key != "command" && key != "args")
                diagnostics.push_back(std::format(R"({}: unknown field "{}")", where(), key));
        }
        if (registry && !command->empty() && !registry->find(*command)) {
            const std::string hint = registry->suggest(*command);
            diagnostics.push_back(hint.empty()
                                      ? std::format(R"({}: unknown command "{}")", where(), *command)
                                      : std::format(R"({}: unknown command "{}" (did you mean "{}"?))", where(), *command, hint));
            continue;
        }
        b.command = *command;
        bind(std::move(b));  // пустая команда — отключение
    }
    return {};
}

Keymap::Match Keymap::feed(const platform::KeyEvent& ev) {
    // Отпускания и «голые» модификаторы не меняют начатую последовательность.
    if (!ev.down || ev.key == Key::Unknown) return {};
    std::vector<KeyChord> seq = pending_;
    seq.push_back({ev.key, ev.key == Key::Char ? ev.ch : 0, ev.mods});

    const Binding* exact = nullptr;
    bool longer = false;
    for (const Binding& b : bindings_) {
        if (b.keys == seq) exact = &b;
        if (b.keys.size() > seq.size() && std::equal(seq.begin(), seq.end(), b.keys.begin())) longer = true;
    }
    const bool was_pending = !pending_.empty();
    // Есть более длинная последовательность с этим началом — ждём (как в VS Code:
    // одиночная привязка того же сочетания перекрывается аккордом).
    if (longer) {
        pending_ = std::move(seq);
        return {Match::Kind::kPrefix, nullptr, false};
    }
    pending_.clear();
    if (exact) return {Match::Kind::kCommand, exact, false};
    return {Match::Kind::kNone, nullptr, was_pending};
}

std::optional<std::string> Keymap::shortcut_for(std::string_view command) const {
    for (const Binding& b : std::views::reverse(bindings_))
        if (b.command == command && b.args.empty()) return format_keys(b.keys);
    return std::nullopt;
}

std::string_view default_keybindings_text() noexcept { return embedded::default_keybindings; }

Keymap default_keymap(const commands::CommandRegistry* registry, std::vector<std::string>* diagnostics) {
    Keymap k;
    std::vector<std::string> diags;
    if (auto st = k.load_json(default_keybindings_text(), "default_keybindings.json", registry, diags); !st)
        diags.push_back(st.error().message);
    if (diagnostics) *diagnostics = std::move(diags);
    return k;
}

}  // namespace b3ed::ui
