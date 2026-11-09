// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/completion.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <limits>
#include <map>
#include <utility>

#include "core/selection.hpp"
#include "core/utf8.hpp"

namespace b3ed::lsp {
namespace {

std::string_view kind_label(std::int64_t kind) {
    switch (kind) {
        case 2:
        case 3:
        case 4:
            return "fn";
        case 5:
        case 10:
            return "fld";
        case 6:
            return "var";
        case 7:
        case 22:
            return "cls";
        case 8:
            return "ifc";
        case 9:
            return "mod";
        case 11:
        case 12:
            return "val";
        case 13:
        case 20:
            return "enm";
        case 14:
            return "kw";
        case 15:
            return "snp";
        case 17:
        case 19:
            return "file";
        case 21:
            return "con";
        case 25:
            return "typ";
        default:
            return "";
    }
}

std::string string_of(const json::Value* v) {
    const std::string* s = v ? v->as_string() : nullptr;
    return s ? *s : std::string();
}

// Разбор сниппета: рекурсивно (заполнители вкладываются), позиции табуляции — в stops.
class SnippetParser {
public:
    explicit SnippetParser(std::string_view s) : s_(s) {}

    void parse(std::string& out, char stop) {
        if (depth_ >= 64) {
            i_ = s_.size();  // ограничение для повреждённых/враждебных сниппетов
            return;
        }
        ++depth_;
        while (i_ < s_.size()) {
            const char c = s_[i_];
            if (c == stop) break;
            if (c == '\\' && i_ + 1 < s_.size() &&
                std::string_view("$}\\,|").find(s_[i_ + 1]) != std::string_view::npos) {
                out.push_back(s_[i_ + 1]);
                i_ += 2;
                continue;
            }
            if (c == '$') {
                ++i_;
                dollar(out);
                continue;
            }
            out.push_back(c);
            ++i_;
        }
        --depth_;
    }

    std::map<int, std::pair<std::size_t, std::size_t>> stops;

private:
    int number() {
        int n = 0;
        while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') {
            const int digit = s_[i_++] - '0';
            n = n > (std::numeric_limits<int>::max() - digit) / 10 ? std::numeric_limits<int>::max()
                                                                   : (n * 10) + digit;
        }
        return n;
    }
    void record(int n, std::size_t start, std::size_t end) {
        if (!stops.contains(n)) stops[n] = {start, end};
    }
    void dollar(std::string& out) {
        if (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') {  // $1
            const int n = number();
            const auto existing = stops.find(n);
            if (existing != stops.end()) {
                const auto [start, end] = existing->second;
                const std::string value = out.substr(start, end - start);
                out += value;
            } else {
                record(n, out.size(), out.size());
            }
            return;
        }
        if (i_ < s_.size() && s_[i_] == '{') {
            ++i_;
            if (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') {
                const int n = number();
                const std::size_t start = out.size();
                if (i_ < s_.size() && s_[i_] == ':') {  // ${1:заполнитель}
                    ++i_;
                    parse(out, '}');
                } else if (i_ < s_.size() && s_[i_] == '|') {  // ${1|a,b|} — первый вариант
                    ++i_;
                    std::string choice;
                    while (i_ < s_.size() && s_[i_] != ',' && s_[i_] != '|') {
                        if (s_[i_] == '\\' && i_ + 1 < s_.size()) ++i_;
                        choice.push_back(s_[i_++]);
                    }
                    while (i_ < s_.size() && s_[i_] != '}') ++i_;
                    out += choice;
                }
                record(n, start, out.size());
                if (i_ < s_.size() && s_[i_] == '}') ++i_;
                return;
            }
            // ${VAR:по умолчанию} — переменные не знаем: значение по умолчанию.
            while (i_ < s_.size() && s_[i_] != ':' && s_[i_] != '}') ++i_;
            if (i_ < s_.size() && s_[i_] == ':') {
                ++i_;
                parse(out, '}');
            }
            if (i_ < s_.size() && s_[i_] == '}') ++i_;
            return;
        }
        // $VAR — без значения; одинокий '$' — как есть.
        const std::size_t start = i_;
        while (i_ < s_.size() &&
               (std::isalnum(static_cast<unsigned char>(s_[i_])) || s_[i_] == '_'))
            ++i_;
        if (i_ == start) out.push_back('$');
    }

    std::string_view s_;
    std::size_t i_ = 0;
    std::size_t depth_ = 0;
};

}  // namespace

bool is_word_byte(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return u >= 0x80 || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') ||
           (u >= '0' && u <= '9') || u == '_' || u == '$';
}

Snippet expand_snippet(std::string_view snippet) {
    SnippetParser p(snippet);
    Snippet out;
    p.parse(out.text, '\0');
    // Первая позиция: $1 (наименьшая > 0), иначе $0.
    for (const auto& [n, range] : p.stops) {
        if (n > 0) {
            out.placeholder = range;
            return out;
        }
    }
    if (const auto it = p.stops.find(0); it != p.stops.end() && it->second.first < out.text.size())
        out.placeholder = it->second;
    return out;
}

CompletionList parse_completion(const json::Value& result, const TextSnapshot& text, Encoding enc) {
    CompletionList list;
    const json::Array* items = result.as_array();
    if (!items) {
        const json::Value* inner = result.find("items");
        items = inner ? inner->as_array() : nullptr;
        const json::Value* inc = result.find("isIncomplete");
        list.incomplete = inc && inc->as_bool().value_or(false);
    }
    if (!items) return list;
    list.items.reserve(items->size());
    for (const json::Value& v : *items) {
        CompletionItem item;
        item.label = string_of(v.find("label"));
        if (item.label.empty()) continue;
        item.detail = string_of(v.find("detail"));
        if (const json::Value* k = v.find("kind")) {
            if (const auto kind = k->as_integer()) item.kind = std::string(kind_label(*kind));
        }
        item.filter = string_of(v.find("filterText"));
        if (item.filter.empty()) item.filter = item.label;
        item.sort = string_of(v.find("sortText"));
        if (item.sort.empty()) item.sort = item.label;
        std::string insert = item.label;
        if (const json::Value* edit = v.find("textEdit")) {
            const json::Value* value = edit->find("newText");
            if (!value || !value->as_string()) continue;
            insert = *value->as_string();
            const json::Value* range = edit->find("range");
            if (!range)
                range =
                    edit->find("insert");  // InsertReplaceEdit: вставка, как в VS Code по умолчанию
            if (!range) continue;
            if (range) {
                if (const auto r = from_range(text, *range, enc)) {
                    item.edit_start = r->start;
                    item.edit_end = r->end;
                } else {
                    continue;  // повреждённая правка не должна заменять произвольное слово
                }
            }
        } else if (const json::Value* value = v.find("insertText"); value && value->as_string()) {
            insert = *value->as_string();
        }
        const json::Value* format = v.find("insertTextFormat");
        if (format && format->as_integer() == 2) {
            Snippet sn = expand_snippet(insert);
            item.insert = std::move(sn.text);
            item.placeholder = sn.placeholder;
        } else {
            item.insert = std::move(insert);
        }
        if (const json::Value* extra = v.find("additionalTextEdits"); extra && extra->as_array()) {
            for (const json::Value& e : *extra->as_array()) {
                const json::Value* range = e.find("range");
                const auto r = range ? from_range(text, *range, enc) : std::nullopt;
                const json::Value* value = e.find("newText");
                if (r && value && value->as_string())
                    item.additional.push_back({r->start, r->end, *value->as_string()});
            }
        }
        list.items.push_back(std::move(item));
    }
    return list;
}

void rebase_completion(CompletionList& list, std::span<const TextChange> changes) {
    for (CompletionItem& item : list.items) {
        if (item.edit_start) item.edit_start = map_offset(*item.edit_start, changes, Bias::Before);
        if (item.edit_end) item.edit_end = map_offset(*item.edit_end, changes, Bias::After);
        for (CompletionItem::Edit& edit : item.additional) {
            edit.start = map_offset(edit.start, changes, Bias::After);
            edit.end = map_offset(edit.end, changes, Bias::After);
        }
    }
}

SignatureHelp parse_signature_help(const json::Value& result) {
    SignatureHelp help;
    const json::Value* signatures = result.find("signatures");
    const json::Array* list = signatures ? signatures->as_array() : nullptr;
    if (!list || list->empty()) return help;
    const auto index_of = [](const json::Value* v, std::size_t limit) {
        const auto n = v ? v->as_integer() : std::nullopt;
        return n && *n >= 0 && std::cmp_less(*n, limit) ? static_cast<std::size_t>(*n)
                                                        : std::size_t{0};
    };
    const json::Value& signature = (*list)[index_of(result.find("activeSignature"), list->size())];
    const std::string label = string_of(signature.find("label"));
    if (label.empty()) return help;
    help.text = label;
    if (const json::Value* docs = signature.find("documentation")) {
        const std::string text = plain_text(*docs);
        if (!text.empty()) help.text += "\n" + text;
    }
    const json::Value* parameters = signature.find("parameters");
    const json::Array* params = parameters ? parameters->as_array() : nullptr;
    if (!params || params->empty()) return help;
    const json::Value* active = signature.find("activeParameter");
    if (!active) active = result.find("activeParameter");
    // Неверный индекс не должен выделять первый параметр по ошибке.
    if (const auto n = active ? active->as_integer() : std::nullopt;
        n && (*n < 0 || static_cast<std::uint64_t>(*n) >= params->size()))
        return help;
    const json::Value* param = (*params)[index_of(active, params->size())].find("label");
    if (const std::string* text = param ? param->as_string() : nullptr) {
        const std::size_t start = label.find(*text);
        if (start != std::string::npos && !text->empty())
            help.parameter = {start, start + text->size()};
    } else if (const json::Array* offsets = param ? param->as_array() : nullptr;
               offsets && offsets->size() == 2) {
        const auto start = (*offsets)[0].as_integer();
        const auto end = (*offsets)[1].as_integer();
        if (!start || !end || *start < 0 || *end <= *start) return help;
        const auto at = [&](std::int64_t column) -> std::optional<std::size_t> {
            std::size_t units = 0;
            std::size_t byte = 0;
            const auto target = static_cast<std::uint64_t>(column);
            while (byte < label.size() && units < target) {
                const auto decoded = utf8::decode(label, byte);
                units += decoded.cp > 0xFFFF ? 2 : 1;
                byte += decoded.len;
            }
            if (units != target) return std::nullopt;
            return byte;
        };
        const auto a = at(*start);
        const auto b = at(*end);
        if (a && b && *b > *a) help.parameter = {*a, *b};
    }
    return help;
}

std::vector<RankedItem> rank_completion(const std::vector<CompletionItem>& items,
                                        std::string_view prefix) {
    struct Scored {
        RankedItem item;
        int score;
    };
    std::vector<Scored> scored;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const CompletionItem& it = items[i];
        if (prefix.empty()) {
            scored.push_back({{i, {}}, 0});
            continue;
        }
        if (!fuzzy_may_match(prefix, it.filter)) continue;
        const auto m = fuzzy_match(prefix, it.filter);
        if (!m) continue;
        // Подсветка — по label (filterText может отличаться).
        FuzzyMatch shown =
            it.filter == it.label ? *m : fuzzy_match(prefix, it.label).value_or(FuzzyMatch{});
        int score = m->score;
        if (it.filter.starts_with(prefix)) score += 1000;  // точное начало (с регистром) — первым
        scored.push_back({{i, std::move(shown)}, score});
    }
    std::ranges::stable_sort(scored, [&](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        return items[a.item.index].sort < items[b.item.index].sort;
    });
    std::vector<RankedItem> out;
    out.reserve(scored.size());
    for (Scored& s : scored) out.push_back(std::move(s.item));
    return out;
}

}  // namespace b3ed::lsp
