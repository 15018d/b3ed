// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/keymap.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <memory>
#include <unordered_map>
#include <ranges>
#include <utility>

#include "core/fuzzy.hpp"
#include "core/piece_tree.hpp"
#include "core/regex.hpp"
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

bool extends_keys(const std::vector<KeyChord>& prefix, const std::vector<KeyChord>& keys) {
    return keys.size() > prefix.size() && std::equal(prefix.begin(), prefix.end(), keys.begin());
}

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

std::optional<ContextCondition::Op> parse_context_operator(std::string_view name) noexcept {
    using Op = ContextCondition::Op;
    if (name == "equal") return Op::kEqual;
    if (name == "not_equal") return Op::kNotEqual;
    if (name == "regex_match") return Op::kRegexMatch;
    if (name == "not_regex_match") return Op::kNotRegexMatch;
    if (name == "regex_contains") return Op::kRegexContains;
    if (name == "not_regex_contains") return Op::kNotRegexContains;
    return std::nullopt;
}

namespace {

bool is_regex_op(ContextCondition::Op op) noexcept {
    using Op = ContextCondition::Op;
    return op != Op::kEqual && op != Op::kNotEqual;
}

// Скомпилированный шаблон условия (кеш: условия проверяются на каждое нажатие).
const Regex* context_regex(const std::string& pattern, bool full_match) {
    thread_local std::unordered_map<std::string, std::unique_ptr<Regex>> cache;
    const std::string key = (full_match ? "F" : "C") + pattern;
    if (const auto it = cache.find(key); it != cache.end()) return it->second.get();
    // regex_match — вся строка: \A(?:...)\z; regex_contains — любое вхождение.
    auto rx = Regex::compile(full_match ? "\\A(?:" + pattern + ")\\z" : pattern);
    auto& slot = cache[key];
    if (rx) slot = std::make_unique<Regex>(std::move(*rx));
    return slot.get();
}

}  // namespace

bool test_condition(const ContextCondition& c, const json::Value& actual) {
    using Op = ContextCondition::Op;
    if (!is_regex_op(c.op)) {
        bool eq = actual == c.operand;
        if (!eq && actual.is_number() && c.operand.is_number()) eq = actual.as_number() == c.operand.as_number();
        return c.op == Op::kEqual ? eq : !eq;
    }
    const std::string* text = actual.as_string();
    const std::string* pattern = c.operand.as_string();
    if (!text || !pattern) return false;
    const bool full = c.op == Op::kRegexMatch || c.op == Op::kNotRegexMatch;
    const Regex* rx = context_regex(*pattern, full);
    if (!rx) return false;
    const PieceTree subject(*text);
    const auto found = regex_find_next(subject, *rx, 0);
    const bool match = found && found->has_value();
    return (c.op == Op::kRegexMatch || c.op == Op::kRegexContains) ? match : !match;
}

std::optional<bool> ContextChain::evaluate(const ContextCondition& c) const {
    for (const ContextProvider* p : providers_)
        if (auto r = p->evaluate(c)) return r;
    return std::nullopt;
}

std::vector<std::string> ContextChain::keys() const {
    std::vector<std::string> all;
    for (const ContextProvider* p : providers_) {
        auto k = p->keys();
        all.insert(all.end(), k.begin(), k.end());
    }
    return all;
}

void Keymap::bind(Binding binding) {
    index_dirty_ = true;
    // Безусловное отключение снимает и контекстные варианты стандартной привязки.
    std::erase_if(bindings_, [&](const Binding& b) {
        return b.keys == binding.keys &&
               ((binding.command.empty() && binding.context.empty()) || b.context == binding.context);
    });
    if (!binding.command.empty() && !binding.keys.empty()) bindings_.push_back(std::move(binding));
}

void Keymap::ensure_index() const {
    if (!index_dirty_) return;
    by_first_.clear();
    by_command_.clear();
    for (std::size_t i = 0; i < bindings_.size(); ++i) {
        const auto& binding = bindings_[i];
        by_first_[binding.keys.front()].push_back(i);
        by_command_[binding.command].push_back(i);
    }
    index_dirty_ = false;
}

bool Keymap::bind(std::string_view chord, std::string command, json::Object args) {
    const auto parsed = parse_chord(chord);
    if (!parsed) return false;
    bind(Binding{{*parsed}, std::move(command), std::move(args)});
    return true;
}

// "context": [ {key, operator, operand, match_all}, ... ]. false — запись отвергнута.
bool parse_context(const json::Value& value, const std::string& where, const std::vector<std::string>& known_keys,
                   bool check_keys, std::vector<ContextCondition>& out, std::vector<std::string>& diagnostics) {
    const json::Array* list = value.as_array();
    if (!list) {
        diagnostics.push_back(std::format(R"({}: "context" must be an array)", where));
        return false;
    }
    for (const json::Value& item : *list) {
        const json::Object* o = item.as_object();
        const json::Value* key = o ? o->find("key") : nullptr;
        if (!key || !key->as_string()) {
            diagnostics.push_back(std::format(R"({}: each context entry needs a "key" string)", where));
            return false;
        }
        ContextCondition c;
        c.key = *key->as_string();
        if (check_keys && std::ranges::find(known_keys, c.key) == known_keys.end()) {
            const std::string hint = closest_match(c.key, known_keys);
            diagnostics.push_back(hint.empty() ? std::format(R"({}: unknown context key "{}")", where, c.key)
                                               : std::format(R"({}: unknown context key "{}" (did you mean "{}"?))", where, c.key, hint));
            return false;
        }
        if (const json::Value* op = o->find("operator")) {
            const std::string* name = op->as_string();
            const auto parsed = name ? parse_context_operator(*name) : std::nullopt;
            if (!parsed) {
                diagnostics.push_back(std::format("{}: unknown context operator {}", where, json::write(*op, {.indent = 0})));
                return false;
            }
            c.op = *parsed;
        }
        if (const json::Value* operand = o->find("operand")) c.operand = *operand;
        if (const json::Value* all = o->find("match_all")) {
            if (!all->as_bool()) {
                diagnostics.push_back(std::format(R"({}: "match_all" must be a boolean)", where));
                return false;
            }
            c.match_all = *all->as_bool();
        }
        if (is_regex_op(c.op)) {
            // Шаблон проверяется сразу: ошибка — предупреждение при загрузке, а не
            // тихое «никогда не срабатывает» при нажатии.
            const std::string* pattern = c.operand.as_string();
            if (!pattern) {
                diagnostics.push_back(std::format(R"({}: regex operator needs a string "operand")", where));
                return false;
            }
            if (auto rx = Regex::compile(*pattern); !rx) {
                diagnostics.push_back(std::format("{}: invalid regex in context: {}", where, rx.error().message));
                return false;
            }
        }
        for (const auto& [k, v] : *o)
            if (k != "key" && k != "operator" && k != "operand" && k != "match_all")
                diagnostics.push_back(std::format(R"({}: unknown context field "{}")", where, k));
        out.push_back(std::move(c));
    }
    return true;
}

Status Keymap::load_json(std::string_view text, std::string_view source, const commands::CommandRegistry* registry,
                         std::vector<std::string>& diagnostics, const ContextProvider* contexts) {
    const std::vector<std::string> known_keys = contexts ? contexts->keys() : std::vector<std::string>{};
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
        if (const json::Value* ctx = entry->find("context")) {
            if (!parse_context(*ctx, where(), known_keys, contexts != nullptr, b.context, diagnostics)) continue;
        }
        for (const auto& [key, value] : *entry) {
            if (key != "keys" && key != "command" && key != "args" && key != "context")
                diagnostics.push_back(std::format(R"({}: unknown field "{}")", where(), key));
        }
        if (registry && !command->empty() && !registry->find(*command) && !commands::dynamic_command(*command)) {
            const std::string hint = registry->suggest(*command);
            diagnostics.push_back(hint.empty()
                                      ? std::format(R"({}: unknown command "{}")", where(), *command)
                                      : std::format(R"({}: unknown command "{}" (did you mean "{}"?))", where(), *command, hint));
            continue;
        }
        b.command = *command;
        bind(std::move(b));  // пустая команда — отключение
    }
    ensure_index();
    return {};
}

Keymap::Match Keymap::feed(const platform::KeyEvent& ev, const ContextProvider* contexts) {
    // Отпускания и «голые» модификаторы не меняют начатую последовательность.
    if (!ev.down || ev.key == Key::Unknown) return {};
    ensure_index();
    const bool was_pending = !pending_.empty();
    // Буфер сохраняет ёмкость: обычное нажатие не выделяет память заново.
    pending_.push_back({ev.key, ev.key == Key::Char ? ev.ch : 0, ev.mods});
    const Binding* exact = nullptr;
    bool longer = false;
    if (const auto found = by_first_.find(pending_.front()); found != by_first_.end()) {
        for (const auto index : found->second) {
            const Binding& binding = bindings_[index];
            const bool is_exact = binding.keys == pending_;
            const bool is_longer = extends_keys(pending_, binding.keys);
            if ((!is_exact && !is_longer) || !conditions_hold(binding.context, contexts)) continue;
            if (is_exact) exact = &binding;  // последняя подходящая побеждает
            if (is_longer) longer = true;
        }
    }
    // Активное продолжение перекрывает одиночную привязку того же префикса.
    if (longer) return {Match::Kind::kPrefix, nullptr, false};
    pending_.clear();
    if (exact) return {Match::Kind::kCommand, exact, false};
    return {Match::Kind::kNone, nullptr, was_pending};
}

std::optional<std::string> Keymap::shortcut_for(std::string_view command, const json::Object& args,
                                                const ContextProvider* contexts) const {
    ensure_index();
    const auto commands = by_command_.find(command);
    if (commands == by_command_.end()) return std::nullopt;
    for (const auto index : std::views::reverse(commands->second)) {
        const Binding& binding = bindings_[index];
        if (binding.args != args || !conditions_hold(binding.context, contexts)) continue;
        bool shadowed = false;
        const auto candidates = by_first_.find(binding.keys.front());
        if (candidates != by_first_.end()) {
            for (const auto other_index : candidates->second) {
                const Binding& other = bindings_[other_index];
                const bool later_exact = other_index > index && other.keys == binding.keys;
                if ((later_exact || extends_keys(binding.keys, other.keys)) &&
                    conditions_hold(other.context, contexts)) {
                    shadowed = true;
                    break;
                }
            }
        }
        if (!shadowed) return format_keys(binding.keys);
    }
    return std::nullopt;
}

bool conditions_hold(const std::vector<ContextCondition>& conditions, const ContextProvider* contexts) {
    if (conditions.empty()) return true;
    if (!contexts) return false;
    return std::ranges::all_of(conditions, [&](const ContextCondition& c) { return contexts->evaluate(c).value_or(false); });
}

std::string_view default_keybindings_text() noexcept { return embedded::default_keybindings; }

std::string display_keys(std::string_view keys) {
    static constexpr std::pair<std::string_view, std::string_view> kSpecial[] = {
        {"pageup", "PgUp"}, {"pagedown", "PgDn"}, {"escape", "Esc"}, {"backspace", "Backspace"},
        {"delete", "Del"},  {"insert", "Ins"},     {"super", "Super"}, {"up", "↑"},
        {"down", "↓"},      {"left", "←"},         {"right", "→"},
    };
    std::string out;
    std::size_t start = 0;
    while (start <= keys.size()) {
        // Токен — до '+' или ' ' (но сам '+' как клавиша в начале токена — часть токена).
        std::size_t end = start;
        if (end < keys.size() && keys[end] == '+') ++end;
        while (end < keys.size() && keys[end] != '+' && keys[end] != ' ') ++end;
        const std::string_view token = keys.substr(start, end - start);
        const auto* const special = std::ranges::find(kSpecial, token, &std::pair<std::string_view, std::string_view>::first);
        if (special != std::end(kSpecial)) {
            out += special->second;
        } else if (!token.empty()) {
            out += static_cast<char>(std::toupper(static_cast<unsigned char>(token[0])));
            out += token.substr(1);
        }
        if (end >= keys.size()) break;
        out += keys[end];
        start = end + 1;
    }
    return out;
}

Keymap default_keymap(const commands::CommandRegistry* registry, std::vector<std::string>* diagnostics,
                      const ContextProvider* contexts) {
    Keymap k;
    std::vector<std::string> diags;
    if (auto st = k.load_json(default_keybindings_text(), "default_keybindings.json", registry, diags, contexts); !st)
        diags.push_back(st.error().message);
    if (diagnostics) *diagnostics = std::move(diags);
    return k;
}

}  // namespace b3ed::ui
